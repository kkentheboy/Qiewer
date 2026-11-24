// BatchConversionCallbacks is deliberately a stateless bridge.  The dialog
// owns its request/cancellation state; this adapter owns only one callback's
// COM/WIC lifetime and the identity-bound output transaction.
    static fasticc::BatchConversionCallbacks MakeBatchConversionCallbacks() {
        struct BatchComContext final {
            HRESULT com = E_FAIL;
            HRESULT factoryHr = E_FAIL;
            IWICImagingFactory* factory = nullptr;

            BatchComContext() noexcept {
                com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (FAILED(com) && com != RPC_E_CHANGED_MODE) return;
                factoryHr = CoCreateInstance(
                    CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(&factory));
            }

            ~BatchComContext() noexcept {
                SafeRelease(factory);
                ClearWorkerColorContextCache();
                if (SUCCEEDED(com)) CoUninitialize();
            }

            bool Ready() const noexcept {
                return (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) &&
                    SUCCEEDED(factoryHr) && factory != nullptr;
            }
        };

        struct BatchComLease final {
            static BatchComContext*& TlsContext() noexcept {
                static thread_local BatchComContext* value = nullptr;
                return value;
            }
            std::unique_ptr<BatchComContext> localOwned;
            BatchComContext* active = nullptr;

            BatchComLease() {
                if (BatchComContext* current = TlsContext()) {
                    active = current;
                } else {
                    localOwned = std::make_unique<BatchComContext>();
                    active = localOwned.get();
                }
            }

            BatchComContext& Get() noexcept { return *active; }
        };

        struct BatchComThreadScope final {
            BatchComContext context;
            BatchComContext* previous = nullptr;
            BatchComThreadScope() : previous(BatchComLease::TlsContext()) {
                BatchComLease::TlsContext() = &context;
            }
            ~BatchComThreadScope() noexcept {
                BatchComLease::TlsContext() = previous;
            }
        };

        struct BatchStageGuard final {
            BatchStageGuard() = default;
            BatchStageGuard(const BatchStageGuard&) = delete;
            BatchStageGuard& operator=(const BatchStageGuard&) = delete;

            ~BatchStageGuard() noexcept {
                if (armed) {
                    fasticc::FileCommitTransaction::DeleteOwnedFile(path, identity);
                }
            }

            void Adopt(const FileIdentityRecord& captured) {
                identity = captured;
                armed = identity.valid && identity.hasStableFileId;
            }

            bool Cleanup() noexcept {
                if (!armed) return true;
                armed = false;
                return fasticc::FileCommitTransaction::DeleteOwnedFile(path, identity);
            }

            void Disarm() noexcept { armed = false; }

            std::wstring path;
            FileIdentityRecord identity{};
            bool armed = false;
        };

        const auto formatError = [](HRESULT hr, const wchar_t* prefix) {
            wchar_t code[32]{};
            swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
            return std::wstring(prefix) + code;
        };

        const auto resolveFormat = [](
                fasticc::BatchConversionFormat format,
                GUID& container) noexcept {
            switch (format) {
                case fasticc::BatchConversionFormat::Jpeg:
                    container = GUID_ContainerFormatJpeg;
                    return true;
                case fasticc::BatchConversionFormat::Png:
                    container = GUID_ContainerFormatPng;
                    return true;
                case fasticc::BatchConversionFormat::Bmp:
                    container = GUID_ContainerFormatBmp;
                    return true;
                case fasticc::BatchConversionFormat::Tiff:
                    container = GUID_ContainerFormatTiff;
                    return true;
                default:
                    return false;
            }
        };

        const auto formatInfo = [](fasticc::BatchConversionFormat format) noexcept
            -> const fasticc::BatchConversionFormatInfo* {
            for (const auto& info : fasticc::kBatchConversionFormats) {
                if (info.format == format) return &info;
            }
            return nullptr;
        };

        const auto createThumbnail = [](const DecodedImage& image) noexcept -> HBITMAP {
            const std::uint64_t pixelBytes = static_cast<std::uint64_t>(image.width) *
                static_cast<std::uint64_t>(image.height) * 4ull;
            if (image.width == 0u || image.height == 0u ||
                pixelBytes > image.srgbPixels.size() || image.width > INT_MAX ||
                image.height > INT_MAX) {
                return nullptr;
            }

            BITMAPINFO bitmapInfo{};
            bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bitmapInfo.bmiHeader.biWidth = static_cast<LONG>(image.width);
            bitmapInfo.bmiHeader.biHeight = -static_cast<LONG>(image.height);
            bitmapInfo.bmiHeader.biPlanes = 1;
            bitmapInfo.bmiHeader.biBitCount = 32;
            bitmapInfo.bmiHeader.biCompression = BI_RGB;

            HDC screen = GetDC(nullptr);
            void* pixels = nullptr;
            HBITMAP bitmap = CreateDIBSection(
                screen, &bitmapInfo, DIB_RGB_COLORS, &pixels, nullptr, 0u);
            if (screen) ReleaseDC(nullptr, screen);
            if (!bitmap || !pixels) {
                if (bitmap) DeleteObject(bitmap);
                return nullptr;
            }

            const std::size_t bytes = static_cast<std::size_t>(pixelBytes);
            std::memcpy(pixels, image.srgbPixels.data(), bytes);
            return bitmap;
        };

        fasticc::BatchConversionCallbacks callbacks;
        callbacks.createWorkerThreadContext = []() -> std::shared_ptr<void> {
            return std::make_shared<BatchComThreadScope>();
        };
        callbacks.inspect = [formatError, createThumbnail](
                const std::wstring& path,
                const fasticc::BatchConversionCancellationProbe& shouldCancel) {
            try {
                return [&]() {
                    fasticc::BatchConversionPreview preview;
                    if (path.empty()) {
                        preview.error = L"输入路径为空。";
                        return preview;
                    }
                    if (shouldCancel && shouldCancel()) {
                        preview.error = L"已取消。";
                        return preview;
                    }

                    BatchComLease comLease;
                    BatchComContext& com = comLease.Get();
                    if (!com.Ready()) {
                        preview.error = FAILED(com.com)
                            ? formatError(com.com, L"初始化图像组件失败：")
                            : formatError(com.factoryHr, L"创建图像组件失败：");
                        return preview;
                    }

                    const FileIdentityRecord before = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::DecodeBefore);
                    if (!before.valid) {
                        preview.error = L"无法确认源文件身份。";
                        return preview;
                    }

                    std::shared_ptr<DecodedImage> image;
                    const HRESULT hr = DecodeImageFile(
                        com.factory, path, L"", image, 64u, false, true, shouldCancel);
                    if (shouldCancel && shouldCancel()) {
                        preview.error = L"已取消。";
                        return preview;
                    }
                    if (FAILED(hr) || !image || image->width == 0u || image->height == 0u ||
                        image->srgbPixels.empty()) {
                        preview.error = FAILED(hr)
                            ? formatError(hr, L"读取预览失败：")
                            : L"读取预览失败。";
                        return preview;
                    }

                    const FileIdentityRecord after = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::DecodeAfter);
                    if (!SameFileIdentity(before, after)) {
                        preview.error = L"源文件在读取期间发生变化。";
                        return preview;
                    }

                    preview.width = image->sourceWidth ? image->sourceWidth : image->width;
                    preview.height = image->sourceHeight ? image->sourceHeight : image->height;
                    preview.bytes = after.fileSize;
                    // Fast JPEG has a codec minimum scale (typically 1/8), so
                    // a 64px request can still return a much larger bitmap.
                    // Retain only an actual small thumbnail for every row.
                    UINT thumbnailWidth = image->width;
                    UINT thumbnailHeight = image->height;
                    fasticc::ComputeScaledDimensions(image->width, image->height,
                        64u, thumbnailWidth, thumbnailHeight);
                    if (thumbnailWidth != image->width || thumbnailHeight != image->height) {
                        image = ResizeForCustomCompression(com.factory, *image,
                            thumbnailWidth, thumbnailHeight, shouldCancel);
                        if (!image) {
                            preview.error = L"缩放缩略图失败。";
                            return preview;
                        }
                    }
                    preview.thumbnail = createThumbnail(*image);
                    if (!preview.thumbnail) preview.error = L"无法创建缩略图。";
                    if (preview.thumbnail && fasticc::VerboseDiagnosticsEnabled()) {
                        BITMAP retained{};
                        if (GetObjectW(preview.thumbnail, sizeof(retained), &retained)) {
                            fasticc::AppendDiagnosticLogVerbose(L"BATCH_THUMBNAIL",
                                L"retained=" + std::to_wstring(retained.bmWidth) + L"x" +
                                std::to_wstring(retained.bmHeight));
                        }
                    }
                    return preview;
                }();
            } catch (const std::bad_alloc&) {
                fasticc::BatchConversionPreview preview;
                preview.error = L"创建预览时内存不足。";
                return preview;
            } catch (...) {
                fasticc::BatchConversionPreview preview;
                preview.error = L"读取预览时发生未知错误。";
                return preview;
            }
        };

        callbacks.convert = [formatError, resolveFormat, formatInfo](
                const std::wstring& sourcePath,
                const fasticc::BatchConversionOptions& options,
                const fasticc::BatchConversionCancellationProbe& shouldCancel) {
            try {
                return [&]() {
                    fasticc::BatchConversionResult result;
                    auto cancelled = [&]() noexcept {
                        return shouldCancel && shouldCancel();
                    };
                    const bool autoExport =
                        options.intent == fasticc::ImageOutputIntent::AutoExportImage;
                    const bool psdSource = IsPsdExtension(sourcePath);
                    const bool aiSource = IsAiExtension(sourcePath);
                    const bool rawSource = IsRawExtension(sourcePath);
                    if (sourcePath.empty()) {
                        result.error = L"输入路径为空。";
                        return result;
                    }
                    if (autoExport && !IsAutoExportImageExtension(sourcePath)) {
                        result.error = L"导出图片仅支持 PSD / PSB、AI 及 RAW 文件。";
                        return result;
                    }
                    if (cancelled()) {
                        result.cancelled = true;
                        result.error = L"已取消。";
                        return result;
                    }

                    GUID requestedContainer{};
                    const fasticc::BatchConversionFormatInfo* requestedFormat =
                        formatInfo(options.format);
                    if (!requestedFormat || !resolveFormat(options.format, requestedContainer)) {
                        result.error = L"目标格式不受支持。";
                        return result;
                    }

                    BatchComLease comLease;
                    BatchComContext& com = comLease.Get();
                    if (!com.Ready()) {
                        result.error = FAILED(com.com)
                            ? formatError(com.com, L"初始化图像组件失败：")
                            : formatError(com.factoryHr, L"创建图像组件失败：");
                        return result;
                    }

                    const FileIdentityRecord sourceIdentity = QueryFileIdentity(
                        sourcePath, fasticc::FileIdentityQuerySite::DecodeBefore);
                    if (!sourceIdentity.valid) {
                        result.error = L"无法确认源文件身份，未生成目标文件。";
                        return result;
                    }
                    result.sourceBytes = sourceIdentity.fileSize;

                    const std::filesystem::path sourceFs(sourcePath);
                    const std::filesystem::path sourceDirectory = sourceFs.parent_path().empty()
                        ? std::filesystem::path(L".") : sourceFs.parent_path();
                    std::filesystem::path outputDirectory = sourceDirectory;
                    if (!autoExport && !options.outputDirectory.empty()) {
                        outputDirectory = std::filesystem::path(fasticc::FullPath(options.outputDirectory));
                    }
                    const DWORD directoryAttributes = GetFileAttributesW(outputDirectory.c_str());
                    if (directoryAttributes == INVALID_FILE_ATTRIBUTES ||
                        (directoryAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
                        result.error = L"目标文件夹不存在或不可访问。";
                        return result;
                    }

                    std::wstring stem = sourceFs.stem().wstring();
                    if (stem.empty()) stem = L"converted";

                    struct PreparedOutputUnit {
                        std::shared_ptr<DecodedImage> source;
                        std::unique_ptr<BatchNativeColorInput> nativeSource;
                        std::wstring metadataSource;
                        unsigned int densityDpi = 0u;
                        std::wstring pageSuffix;
                    };

                    const auto annotatePartialCommit = [&]() {
                        if (!result.outputPaths.empty()) {
                            result.error += L"（前 " + std::to_wstring(result.outputPaths.size()) +
                                L" 页已导出并保留）";
                        }
                    };

                    const auto processUnit = [&](PreparedOutputUnit unit) -> bool {
                        if (cancelled()) {
                            result.cancelled = true;
                            result.error = L"已取消。";
                            annotatePartialCommit();
                            return false;
                        }
                        std::shared_ptr<DecodedImage> source = std::move(unit.source);
                        std::unique_ptr<BatchNativeColorInput> nativeSource = std::move(unit.nativeSource);
                        if (!nativeSource && (!source || source->width == 0u || source->height == 0u ||
                                source->srgbPixels.empty())) {
                            result.error = L"未能准备可输出的有效图像。";
                            annotatePartialCommit();
                            return false;
                        }
                        if (result.sourceWidth == 0u || result.sourceHeight == 0u) {
                            result.sourceWidth = nativeSource ? nativeSource->width : source->width;
                            result.sourceHeight = nativeSource ? nativeSource->height : source->height;
                        }

                        // Policy decision: AutoExportImage picks PNG iff the full output has meaningful alpha,
                        // otherwise JPG (quality 95) at full source dimensions; ManualConvert uses user options.
                        GUID container = requestedContainer;
                        const fasticc::BatchConversionFormatInfo* selectedFormat = requestedFormat;
                        if (autoExport) {
                            const bool hasAlpha = nativeSource
                                ? nativeSource->meaningfulAlpha
                                : (source && HasMeaningfulAlpha(*source));
                            const auto automaticFormat = hasAlpha
                                ? fasticc::BatchConversionFormat::Png
                                : fasticc::BatchConversionFormat::Jpeg;
                            selectedFormat = formatInfo(automaticFormat);
                            if (!selectedFormat || !resolveFormat(automaticFormat, container)) {
                                result.error = L"目标格式不受支持。";
                                annotatePartialCommit();
                                return false;
                            }
                        }
                        if (nativeSource && !BatchNativeFormatSupportedByTarget(
                                container, nativeSource->model, nativeSource->meaningfulAlpha)) {
                            // Format cannot express source color model directly (e.g. CMYK -> PNG);
                            // use the color-managed normalized-sRGB buffer instead.
                            nativeSource.reset();
                            if (!source && psdSource) {
                                BatchNativeColorInput unused{};
                                const HRESULT fallbackDecodeHr = DecodePsdComposite(
                                    com.factory, sourcePath, L"", source, 0u, false, shouldCancel,
                                    0u, 0u, false, &unused, false);
                                if (cancelled() || fallbackDecodeHr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                                    result.cancelled = true;
                                    result.error = L"已取消。";
                                    annotatePartialCommit();
                                    return false;
                                }
                            }
                            if (!source || source->width == 0u || source->height == 0u ||
                                source->srgbPixels.empty()) {
                                result.error = L"色彩管理转换到目标色彩空间失败，未生成输出文件。";
                                annotatePartialCommit();
                                return false;
                            }
                        }
                        const wchar_t* extension = selectedFormat->extension;

                        const UINT sourceWidth = nativeSource ? nativeSource->width : source->width;
                        const UINT sourceHeight = nativeSource ? nativeSource->height : source->height;
                        UINT targetWidth = sourceWidth;
                        UINT targetHeight = sourceHeight;
                        fasticc::ComputeScaledDimensions(
                            sourceWidth, sourceHeight, autoExport ? 0u : options.maxLongEdge,
                            targetWidth, targetHeight);
                        const auto computeEffectiveDpi = [&](UINT outputWidth) noexcept -> unsigned int {
                            if (unit.densityDpi == 0u || sourceWidth == 0u || outputWidth == sourceWidth) {
                                return unit.densityDpi;
                            }
                            const double scaled = static_cast<double>(unit.densityDpi) *
                                static_cast<double>(outputWidth) / static_cast<double>(sourceWidth);
                            return static_cast<unsigned int>((std::max)(1L, std::lround(scaled)));
                        };

                        std::shared_ptr<DecodedImage> working = source;
                        if (nativeSource && (targetWidth != sourceWidth || targetHeight != sourceHeight)) {
                            BatchNativeColorInput resized{};
                            const HRESULT resizeHr = ResizeBatchNativeColorInput(
                                *nativeSource, targetWidth, targetHeight, shouldCancel, resized);
                            if (resizeHr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || cancelled()) {
                                result.cancelled = true;
                                result.error = L"已取消。";
                                annotatePartialCommit();
                                return false;
                            }
                            if (FAILED(resizeHr)) {
                                result.error = formatError(resizeHr, L"缩放源图像失败：");
                                annotatePartialCommit();
                                return false;
                            }
                            *nativeSource = std::move(resized);
                        } else if (!nativeSource && (targetWidth != sourceWidth || targetHeight != sourceHeight)) {
                            working = ResizeForCustomCompression(
                                com.factory, *source, targetWidth, targetHeight, shouldCancel);
                        }
                        if (!nativeSource && (!working || working->width == 0u || working->height == 0u ||
                                working->srgbPixels.empty())) {
                            result.cancelled = cancelled();
                            result.error = result.cancelled ? L"已取消。" : L"缩放源图像失败。";
                            annotatePartialCommit();
                            return false;
                        }
                        if (cancelled()) {
                            result.cancelled = true;
                            result.error = L"已取消。";
                            annotatePartialCommit();
                            return false;
                        }

                        const std::wstring unitStem = stem + unit.pageSuffix;
                        const std::wstring directName = unitStem + extension;
                        const std::wstring directPath = (outputDirectory / directName).wstring();
                        const bool sameAsSource = SamePath(directPath, sourcePath);
                        const std::wstring baseName = sameAsSource ? unitStem + L"_converted" : unitStem;
                        const auto makeDestination = [outputDirectory, baseName, extension](
                                unsigned int ordinal) {
                            const std::wstring suffix = ordinal == 0u
                                ? std::wstring{}
                                : L"_" + std::to_wstring(ordinal + 1u);
                            return (outputDirectory / (baseName + suffix + extension)).wstring();
                        };

                        constexpr unsigned int kMaximumNameAttempts = 10000u;
                        bool publishedUnit = false;
                        for (unsigned int attempt = 0u; attempt < kMaximumNameAttempts; ++attempt) {
                            if (cancelled()) {
                                result.cancelled = true;
                                result.error = L"已取消。";
                                annotatePartialCommit();
                                return false;
                            }

                            const std::wstring destination = makeDestination(attempt);
                            const DWORD destinationAttributes = GetFileAttributesW(destination.c_str());
                            if (destinationAttributes != INVALID_FILE_ATTRIBUTES) continue;
                            const DWORD destinationProbeError = GetLastError();
                            if (destinationProbeError != ERROR_FILE_NOT_FOUND &&
                                destinationProbeError != ERROR_PATH_NOT_FOUND) {
                                result.error = L"无法检查目标文件是否已存在。";
                                annotatePartialCommit();
                                return false;
                            }

                            const FileIdentityRecord beforeEncode = QueryFileIdentity(
                                sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary);
                            if (!SameFileIdentity(sourceIdentity, beforeEncode)) {
                                result.error = L"源文件在提交前发生变化，未生成目标文件。";
                                annotatePartialCommit();
                                return false;
                            }

                            BatchStageGuard stageGuard;
                            const std::wstring& stage = stageGuard.path;
                            const std::uint64_t maximumBytes = autoExport ? 0u : options.maxOutputBytes;
                            const int maximumQuality = std::clamp(options.quality, 1, 100);
                            const bool jpeg = IsEqualGUID(container, GUID_ContainerFormatJpeg);
                            const auto discardCandidate = [&] {
                                if (stageGuard.Cleanup()) return true;
                                result.error += L" 暂存文件仍保留：" + stage;
                                return false;
                            };
                            const auto beginCandidate = [&] {
                                if (!discardCandidate()) return false;
                                stageGuard.path = BuildSiblingTemporaryPath(destination, L".batch");
                                return true;
                            };
                            const auto encodeCandidate = [&](int quality) {
                                if (cancelled()) {
                                    result.cancelled = true;
                                    result.error = L"已取消。";
                                    discardCandidate();
                                    return false;
                                }
                                if (!beginCandidate()) return false;
                                FileIdentityRecord encoded{};
                                const DecodedImage emptyNormalizedImage{};
                                const DecodedImage& encodeImage = working ? *working : emptyNormalizedImage;
                                const UINT currentWidth = nativeSource ? nativeSource->width : encodeImage.width;
                                const unsigned int candidateDpi = computeEffectiveDpi(currentWidth);
                                HRESULT encodeHr = EncodeImageToFile(
                                    stage, container, encodeImage, quality, unit.metadataSource, com.factory,
                                    false, candidateDpi, &encoded, nativeSource.get());
                                stageGuard.Adopt(encoded);
                                if (encodeHr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT && nativeSource) {
                                    const UINT fallbackWidth = nativeSource->width;
                                    const UINT fallbackHeight = nativeSource->height;
                                    if (!beginCandidate()) return false;
                                    nativeSource.reset();
                                    HRESULT fallbackHr = E_FAIL;
                                    if (!source && psdSource) {
                                        fallbackHr = DecodePsdComposite(
                                            com.factory, sourcePath, L"", source, 0u, false, shouldCancel,
                                            0u, 0u, false, nullptr, false);
                                    } else if (!source && !aiSource && !rawSource) {
                                        fallbackHr = DecodeImageFile(com.factory, sourcePath, L"", source,
                                            0u, false, false, shouldCancel);
                                    } else if (source) {
                                        fallbackHr = S_OK;
                                    }
                                    if (FAILED(fallbackHr) || !source || source->width == 0u ||
                                        source->height == 0u || source->srgbPixels.empty()) {
                                        result.error = FAILED(fallbackHr)
                                            ? formatError(fallbackHr, L"读取源文件失败：")
                                            : L"读取源文件失败。";
                                        return false;
                                    }
                                    working = source;
                                    if (working->width != fallbackWidth || working->height != fallbackHeight) {
                                        working = ResizeForCustomCompression(com.factory, *working,
                                            fallbackWidth, fallbackHeight, shouldCancel);
                                    }
                                    if (!working || working->srgbPixels.empty()) {
                                        result.error = cancelled() ? L"已取消。" : L"缩放源图像失败。";
                                        result.cancelled = cancelled();
                                        return false;
                                    }
                                    encodeHr = EncodeImageToFile(stage, container, *working, quality,
                                        unit.metadataSource, com.factory, false,
                                        computeEffectiveDpi(working->width), &encoded);
                                    stageGuard.Adopt(encoded);
                                }
                                if (FAILED(encodeHr)) {
                                    result.error = formatError(encodeHr, L"编码目标文件失败：");
                                    discardCandidate();
                                    return false;
                                }
                                if (!encoded.valid || !encoded.hasStableFileId || encoded.fileSize == 0u) {
                                    result.error = L"无法确认有效的编码暂存文件。";
                                    if (!stageGuard.armed) result.error += L" 暂存路径已保留：" + stage;
                                    else discardCandidate();
                                    return false;
                                }
                                return true;
                            };
                            const auto fits = [&] {
                                return maximumBytes == 0u || stageGuard.identity.fileSize <= maximumBytes;
                            };

                            // In-memory JPEG binary search when enforcing a max output byte limit on
                            // normalized sRGB buffers: avoids creating/flushing/deleting ~7 temp files
                            // per image, writing to disk and verifying exactly once with the winning buffer.
                            const auto tryInMemoryJpegSearch = [&](bool& handled) -> bool {
                                handled = false;
                                if (!jpeg || nativeSource || maximumBytes == 0u || !working ||
                                    working->srgbPixels.empty() || !fasticc::FastJpegDecoderAvailable()) {
                                    return true;
                                }
                                // Matte premultiplied alpha onto white once if needed, matching EncodeImageToFile.
                                DecodedImage matteCopy;
                                const DecodedImage* encodeInput = working.get();
                                if (HasMeaningfulAlpha(*working)) {
                                    matteCopy = *working;
                                    for (std::size_t off = 0u; off + 3u < matteCopy.srgbPixels.size(); off += 4u) {
                                        const UINT a = matteCopy.srgbPixels[off + 3u];
                                        if (a == 255u) continue;
                                        const UINT bg = 255u - a;
                                        for (std::size_t c = 0u; c < 3u; ++c) {
                                            matteCopy.srgbPixels[off + c] = static_cast<BYTE>(
                                                (std::min)(255u, static_cast<UINT>(matteCopy.srgbPixels[off + c]) + bg));
                                        }
                                        matteCopy.srgbPixels[off + 3u] = 255u;
                                    }
                                    encodeInput = &matteCopy;
                                }
                                fasticc::FastJpegEncodeOptions memOpts{};
                                memOpts.progressive = false;
                                memOpts.optimizeHuffman = true;
                                memOpts.chroma444 = false;
                                memOpts.densityDpi = computeEffectiveDpi(encodeInput->width);
                                memOpts.metadataSource = working->ignoredBrokenIcc
                                    ? std::wstring{} : unit.metadataSource;

                                std::vector<BYTE> trialBytes;
                                std::vector<BYTE> bestBytes;
                                std::wstring memErr;

                                memOpts.quality = maximumQuality;
                                if (!fasticc::EncodeJpegFastMemory(*encodeInput, memOpts, trialBytes, shouldCancel, &memErr)) {
                                    if (cancelled()) {
                                        result.cancelled = true;
                                        result.error = L"已取消。";
                                        handled = true;
                                        return false;
                                    }
                                    return true; // Fall back to existing WIC disk encoder.
                                }
                                handled = true;
                                if (trialBytes.size() <= maximumBytes) {
                                    bestBytes = std::move(trialBytes);
                                } else {
                                    int low = 1;
                                    int high = maximumQuality - 1;
                                    while (low <= high) {
                                        if (cancelled()) {
                                            result.cancelled = true;
                                            result.error = L"已取消。";
                                            return false;
                                        }
                                        const int mid = low + (high - low) / 2;
                                        memOpts.quality = mid;
                                        if (!fasticc::EncodeJpegFastMemory(*encodeInput, memOpts, trialBytes, shouldCancel, &memErr)) {
                                            if (cancelled()) {
                                                result.cancelled = true;
                                                result.error = L"已取消。";
                                                return false;
                                            }
                                            handled = false;
                                            return true;
                                        }
                                        if (trialBytes.size() <= maximumBytes) {
                                            bestBytes = std::move(trialBytes);
                                            low = mid + 1;
                                        } else {
                                            high = mid - 1;
                                        }
                                    }
                                }
                                if (bestBytes.empty()) {
                                    // Current dimensions could not fit even at quality 1; caller will downscale.
                                    return true;
                                }
                                if (!beginCandidate()) return false;
                                FileIdentityRecord encoded{};
                                if (!fasticc::WriteJpegBytesToCreatedFile(stage, bestBytes, &encoded, &memErr)) {
                                    result.error = memErr.empty() ? L"写入目标 JPEG 暂存文件失败。" : memErr;
                                    discardCandidate();
                                    return false;
                                }
                                stageGuard.Adopt(encoded);
                                if (!encoded.valid || !encoded.hasStableFileId || encoded.fileSize == 0u) {
                                    result.error = L"无法确认有效的编码暂存文件。";
                                    if (!stageGuard.armed) result.error += L" 暂存路径已保留：" + stage;
                                    else discardCandidate();
                                    return false;
                                }
                                return true;
                            };

                            constexpr int kMaxShrinkSteps = 16;
                            for (int step = 0; ; ++step) {
                                bool usedInMemory = false;
                                if (!tryInMemoryJpegSearch(usedInMemory)) {
                                    annotatePartialCommit();
                                    return false;
                                }
                                if (usedInMemory) {
                                    if (stageGuard.armed && fits()) break;
                                } else {
                                    if (!encodeCandidate(maximumQuality)) {
                                        annotatePartialCommit();
                                        return false;
                                    }
                                    if (fits()) break;

                                    if (jpeg) {
                                        int low = 1;
                                        int high = maximumQuality - 1;
                                        int bestQuality = 0;
                                        int trialQuality = maximumQuality;
                                        while (low <= high) {
                                            trialQuality = low + (high - low) / 2;
                                            if (!encodeCandidate(trialQuality)) {
                                                annotatePartialCommit();
                                                return false;
                                            }
                                            if (fits()) {
                                                bestQuality = trialQuality;
                                                low = trialQuality + 1;
                                            } else {
                                                high = trialQuality - 1;
                                            }
                                        }
                                        if (bestQuality != 0) {
                                            if (bestQuality != trialQuality && !encodeCandidate(bestQuality)) {
                                                annotatePartialCommit();
                                                return false;
                                            }
                                            if (fits()) break;
                                        }
                                    }
                                }

                                if (step == kMaxShrinkSteps || cancelled()) break;
                                const UINT currentWidth = nativeSource ? nativeSource->width : working->width;
                                const UINT currentHeight = nativeSource ? nativeSource->height : working->height;
                                const UINT nextWidth = static_cast<UINT>(currentWidth * 0.85);
                                const UINT nextHeight = static_cast<UINT>(currentHeight * 0.85);
                                if (nextWidth < 16u || nextHeight < 16u) break;
                                if (nativeSource) {
                                    BatchNativeColorInput resized{};
                                    const HRESULT resizeHr = ResizeBatchNativeColorInput(
                                        *nativeSource, nextWidth, nextHeight, shouldCancel, resized);
                                    if (resizeHr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) break;
                                    if (FAILED(resizeHr)) break;
                                    *nativeSource = std::move(resized);
                                } else {
                                    auto resized = ResizeForCustomCompression(
                                        com.factory, *working, nextWidth, nextHeight, shouldCancel);
                                    if (!resized || resized->srgbPixels.empty()) break;
                                    working = std::move(resized);
                                }
                            }
                            if (cancelled() || !fits()) {
                                result.cancelled = cancelled();
                                result.error = result.cancelled ? L"已取消。" : L"文件未能满足体积上限要求。";
                                discardCandidate();
                                annotatePartialCommit();
                                return false;
                            }
                            const FileIdentityRecord& stagedIdentity = stageGuard.identity;

                            const UINT outputWidth = nativeSource ? nativeSource->width : working->width;
                            const UINT outputHeight = nativeSource ? nativeSource->height : working->height;
                            const bool requireAlpha = !IsEqualGUID(container, GUID_ContainerFormatJpeg) &&
                                (nativeSource ? nativeSource->meaningfulAlpha : HasMeaningfulAlpha(*working));
                            if (!VerifyEncodedImageFile(
                                    stage, outputWidth, outputHeight, requireAlpha,
                                    &container, com.factory, false, shouldCancel, nativeSource.get(), true)) {
                                const bool wasCancelled = cancelled();
                                const bool cleaned = stageGuard.Cleanup();
                                result.cancelled = wasCancelled;
                                result.error = wasCancelled
                                    ? L"已取消。"
                                    : L"目标文件编码或色彩/ICC校验失败，原文件未修改。";
                                if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                                annotatePartialCommit();
                                return false;
                            }
                            if (cancelled()) {
                                const bool cleaned = stageGuard.Cleanup();
                                result.cancelled = true;
                                result.error = L"已取消。";
                                if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                                annotatePartialCommit();
                                return false;
                            }

                            const FileIdentityRecord beforePublish = QueryFileIdentity(
                                sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary);
                            if (!SameFileIdentity(sourceIdentity, beforePublish)) {
                                const bool cleaned = stageGuard.Cleanup();
                                result.error = L"源文件在提交前发生变化，未生成目标文件。";
                                if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                                annotatePartialCommit();
                                return false;
                            }
                            if (cancelled()) {
                                const bool cleaned = stageGuard.Cleanup();
                                result.cancelled = true;
                                result.error = L"已取消。";
                                if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                                annotatePartialCommit();
                                return false;
                            }

                            const fasticc::FileCommitPublishResult publication =
                                fasticc::FileCommitTransaction::PublishNew(
                                    stage, destination, &stagedIdentity);
                            if (publication.committed) {
                                stageGuard.Disarm();
                                const std::wstring committedPath = publication.committedPath.empty()
                                    ? destination : publication.committedPath;
                                std::uint64_t unitBytes = publication.committedIdentity.fileSize;
                                if (unitBytes == 0u) {
                                    const FileIdentityRecord committed = QueryFileIdentity(
                                        committedPath, fasticc::FileIdentityQuerySite::WriteBoundary);
                                    unitBytes = committed.fileSize;
                                }
                                if (result.outputPaths.empty()) {
                                    result.outputPath = committedPath;
                                    result.width = outputWidth;
                                    result.height = outputHeight;
                                }
                                result.outputPaths.push_back(committedPath);
                                result.bytes += unitBytes;
                                SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, committedPath.c_str(), nullptr);
                                publishedUnit = true;
                                break;
                            }
                            if (publication.publicationUnknown) {
                                stageGuard.Disarm();
                                if (result.outputPaths.empty()) {
                                    result.outputPath = publication.committedPath;
                                    result.width = outputWidth;
                                    result.height = outputHeight;
                                }
                                result.error = publication.error.empty()
                                    ? L"目标文件已发布但身份无法确认，请人工核对：" + publication.committedPath
                                    : publication.error + L"（" + publication.committedPath + L"）";
                                annotatePartialCommit();
                                return false;
                            }
                            if (!publication.recoveryPath.empty()) {
                                stageGuard.Disarm();
                                if (result.outputPaths.empty()) {
                                    result.outputPath = publication.committedPath;
                                }
                                result.error = publication.error.empty()
                                    ? L"目标提交需要恢复核对，暂存/恢复路径已保留：" + publication.recoveryPath
                                    : publication.error + L" 恢复路径已保留：" + publication.recoveryPath;
                                annotatePartialCommit();
                                return false;
                            }
                            if (publication.retainedStagedIdentity.valid &&
                                publication.retainedStagedIdentity.hasStableFileId) {
                                stageGuard.Adopt(publication.retainedStagedIdentity);
                            }
                            const bool cleaned = publication.stagedPath.empty()
                                ? true : stageGuard.Cleanup();
                            if (publication.stagedPath.empty()) stageGuard.Disarm();
                            if (!cleaned) {
                                result.error = L"目标提交失败，暂存文件仍保留：" +
                                    (publication.stagedPath.empty() ? stage : publication.stagedPath);
                                annotatePartialCommit();
                                return false;
                            }
                            const bool nameConflict =
                                publication.errorCode == ERROR_FILE_EXISTS ||
                                publication.errorCode == ERROR_ALREADY_EXISTS;
                            if (nameConflict) continue;
                            result.error = publication.error.empty()
                                ? L"无法发布目标文件，原文件未修改。" : publication.error;
                            annotatePartialCommit();
                            return false;
                        }
                        if (!publishedUnit) {
                            result.error = L"目标文件名冲突过多，未覆盖任何已有文件。";
                            annotatePartialCommit();
                            return false;
                        }
                        return true;
                    };

                    if (psdSource) {
                        PreparedOutputUnit unit;
                        BatchNativeColorInput nativePsd{};
                        const HRESULT hr = DecodePsdComposite(
                            com.factory, sourcePath, L"", unit.source, 0u, false, shouldCancel,
                            0u, 0u, false, &nativePsd, autoExport);
                        if (cancelled() || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                            result.cancelled = true;
                            result.error = L"已取消。";
                            return result;
                        }
                        const bool hasNative = nativePsd.model != BatchNativeColorModel::Unsupported &&
                            nativePsd.width > 0u && nativePsd.height > 0u && !nativePsd.pixels.empty();
                        const bool hasSrgb = unit.source && unit.source->width > 0u &&
                            unit.source->height > 0u && !unit.source->srgbPixels.empty();
                        if (FAILED(hr) || (!hasNative && !hasSrgb)) {
                            result.error = hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT
                                ? L"无法导出此 PSD / PSB 的像素格式。合成图导出支持 8 位和 16 位的灰度、RGB 或 CMYK。"
                                : (FAILED(hr) ? formatError(hr, L"读取源文件失败：") : L"读取源文件失败。");
                            return result;
                        }
                        if (unit.source && (unit.source->firstFrameOnly || unit.source->displayProxy ||
                            (unit.source->sourceWidth && unit.source->width != unit.source->sourceWidth) ||
                            (unit.source->sourceHeight && unit.source->height != unit.source->sourceHeight))) {
                            result.error = L"无法解码完整 PSD / PSB 合成图，未导出缩略图。";
                            return result;
                        }
                        const FileIdentityRecord decodedIdentity = QueryFileIdentity(
                            sourcePath, fasticc::FileIdentityQuerySite::DecodeAfter);
                        if (!SameFileIdentity(sourceIdentity, decodedIdentity)) {
                            result.error = L"源文件在读取期间发生变化，未生成目标文件。";
                            return result;
                        }
                        if (hasNative) {
                            unit.nativeSource = std::make_unique<BatchNativeColorInput>(std::move(nativePsd));
                        }
                        // PSD/PSB files never go back through WIC CreateDecoderFromFilename
                        // for metadata copying (respects isolated composite decoder boundary).
                        if (!processUnit(std::move(unit))) return result;
                    } else if (aiSource) {
                        std::wstring aiError;
                        bool verifiedSourcePostDecode = false;
                        const HRESULT hr = ForEachAiArtboardForImageOutput(
                            sourcePath, shouldCancel,
                            [&](std::uint32_t pageIndex, std::uint32_t pageCount,
                                std::shared_ptr<DecodedImage>&& pageImage, unsigned int pageDpi) -> HRESULT {
                                if (!verifiedSourcePostDecode) {
                                    const FileIdentityRecord decodedIdentity = QueryFileIdentity(
                                        sourcePath, fasticc::FileIdentityQuerySite::DecodeAfter);
                                    if (!SameFileIdentity(sourceIdentity, decodedIdentity)) {
                                        aiError = L"源文件在读取期间发生变化，未生成目标文件。";
                                        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                                    }
                                    verifiedSourcePostDecode = true;
                                }
                                PreparedOutputUnit unit;
                                unit.source = std::move(pageImage);
                                unit.densityDpi = pageDpi;
                                if (pageCount > 1u) {
                                    unit.pageSuffix = L"_page_" + std::to_wstring(pageIndex + 1u);
                                }
                                if (!processUnit(std::move(unit))) {
                                    return result.cancelled
                                        ? HRESULT_FROM_WIN32(ERROR_CANCELLED)
                                        : E_FAIL;
                                }
                                return S_OK;
                            },
                            aiError);
                        if (cancelled() || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                            result.cancelled = true;
                            if (result.error.empty()) {
                                result.error = L"已取消。";
                                annotatePartialCommit();
                            }
                            return result;
                        }
                        if (FAILED(hr)) {
                            if (result.error.empty()) {
                                result.error = !aiError.empty() ? aiError
                                    : formatError(hr, L"读取 AI 文件失败：");
                                annotatePartialCommit();
                            }
                            return result;
                        }
                    } else if (rawSource) {
                        PreparedOutputUnit unit;
                        std::wstring rawError;
                        const HRESULT hr = DecodeRawFullForImageOutput(
                            com.factory, sourcePath, 60000, shouldCancel, unit.source, rawError);
                        if (cancelled() || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                            result.cancelled = true;
                            result.error = L"已取消。";
                            return result;
                        }
                        if (FAILED(hr) || !unit.source || unit.source->width == 0u ||
                            unit.source->height == 0u || unit.source->srgbPixels.empty()) {
                            result.error = !rawError.empty() ? rawError
                                : (FAILED(hr) ? formatError(hr, L"读取 RAW 文件失败：") : L"读取 RAW 文件失败。");
                            return result;
                        }
                        const FileIdentityRecord decodedIdentity = QueryFileIdentity(
                            sourcePath, fasticc::FileIdentityQuerySite::DecodeAfter);
                        if (!SameFileIdentity(sourceIdentity, decodedIdentity)) {
                            result.error = L"源文件在读取期间发生变化，未生成目标文件。";
                            return result;
                        }
                        // RAW sources stay isolated to raw_worker; never invoke in-process WIC
                        // CreateDecoderFromFilename on RAW camera containers.
                        if (!processUnit(std::move(unit))) return result;
                    } else {
                        PreparedOutputUnit unit;
                        HRESULT hr = S_FALSE;
                        BatchNativeColorInput native{};
                        const HRESULT nativeHr = DecodeBatchNativeColorInput(
                            com.factory, sourcePath, shouldCancel, native);
                        if (nativeHr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || cancelled()) {
                            result.cancelled = true;
                            result.error = L"已取消。";
                            return result;
                        }
                        if (nativeHr == S_OK &&
                            BatchNativeFormatSupportedByTarget(requestedContainer, native.model,
                                native.meaningfulAlpha)) {
                            unit.nativeSource = std::make_unique<BatchNativeColorInput>(std::move(native));
                            hr = S_OK;
                        }
                        if (!unit.nativeSource) {
                            hr = DecodeImageFile(com.factory, sourcePath, L"", unit.source, 0u, false, false, shouldCancel);
                        }
                        if (cancelled() || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                            result.cancelled = true;
                            result.error = L"已取消。";
                            return result;
                        }
                        if (!unit.nativeSource) {
                            if (FAILED(hr) || !unit.source || unit.source->width == 0u ||
                                unit.source->height == 0u || unit.source->srgbPixels.empty()) {
                                result.error = FAILED(hr)
                                    ? formatError(hr, L"读取源文件失败：")
                                    : L"读取源文件失败。";
                                return result;
                            }
                            if (unit.source->IsAnimated() || unit.source->animationSource) {
                                result.error = L"动画图像暂不支持批量静态转换。";
                                return result;
                            }
                        }
                        const FileIdentityRecord decodedIdentity = QueryFileIdentity(
                            sourcePath, fasticc::FileIdentityQuerySite::DecodeAfter);
                        if (!SameFileIdentity(sourceIdentity, decodedIdentity)) {
                            result.error = L"源文件在读取期间发生变化，未生成目标文件。";
                            return result;
                        }
                        unit.metadataSource = sourcePath;
                        if (!processUnit(std::move(unit))) return result;
                    }

                    result.success = !result.outputPaths.empty();
                    return result;
                }();
            } catch (const std::bad_alloc&) {
                fasticc::BatchConversionResult result;
                result.error = L"转换时内存不足，原文件未修改。";
                return result;
            } catch (...) {
                fasticc::BatchConversionResult result;
                result.error = L"转换时发生未知错误，原文件未修改。";
                return result;
            }
        };
        return callbacks;
    }
