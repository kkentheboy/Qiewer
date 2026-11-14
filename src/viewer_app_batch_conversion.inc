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

        // Verify the prepared object while it is still the identity captured by
        // EncodeImageToFile.  VerifySavedImageFile is an instance method because
        // its factory defaults to ViewerApp::wicFactory_; this equivalent keeps
        // the callback self-contained and passes the callback's worker factory
        // explicitly, without borrowing ViewerApp state.
        const auto verifyOutput = [](
                const std::wstring& path,
                UINT expectedWidth,
                UINT expectedHeight,
                bool requireMeaningfulAlpha,
                const GUID& expectedContainer,
                IWICImagingFactory* factory,
                const fasticc::BatchConversionCancellationProbe& shouldCancel) noexcept {
            if (!factory || path.empty() ||
                (shouldCancel && shouldCancel())) return false;

            IWICBitmapDecoder* decoder = nullptr;
            IWICBitmapFrameDecode* frame = nullptr;
            IWICFormatConverter* converter = nullptr;
            HRESULT hr = factory->CreateDecoderFromFilename(
                path.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnLoad, &decoder);
            GUID actualContainer{};
            UINT frameCount = 0u;
            UINT width = 0u;
            UINT height = 0u;
            if (SUCCEEDED(hr) && decoder)
                hr = decoder->GetContainerFormat(&actualContainer);
            if (SUCCEEDED(hr) && !IsEqualGUID(actualContainer, expectedContainer)) hr = E_FAIL;
            if (SUCCEEDED(hr)) hr = decoder->GetFrameCount(&frameCount);
            if (SUCCEEDED(hr) && frameCount == 0u) hr = WINCODEC_ERR_BADIMAGE;
            if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);
            if (SUCCEEDED(hr) && frame) hr = frame->GetSize(&width, &height);
            if (SUCCEEDED(hr) && (width != expectedWidth || height != expectedHeight)) hr = E_FAIL;

            bool foundAlpha = false;
            if (SUCCEEDED(hr) && requireMeaningfulAlpha) {
                if (width == 0u || height == 0u ||
                    width > static_cast<UINT>(std::numeric_limits<INT>::max()) ||
                    height > static_cast<UINT>(std::numeric_limits<INT>::max()) ||
                    width > UINT_MAX / 4u) {
                    hr = E_FAIL;
                } else {
                    hr = factory->CreateFormatConverter(&converter);
                    if (SUCCEEDED(hr) && converter) {
                        hr = converter->Initialize(
                            frame, GUID_WICPixelFormat32bppPBGRA,
                            WICBitmapDitherTypeNone, nullptr, 0.0,
                            WICBitmapPaletteTypeCustom);
                    }
                    std::vector<BYTE> row;
                    if (SUCCEEDED(hr)) {
                        try {
                            row.resize(static_cast<std::size_t>(width) * 4u);
                        } catch (...) {
                            hr = E_OUTOFMEMORY;
                        }
                    }
                    for (UINT y = 0u; SUCCEEDED(hr) && !foundAlpha && y < height; ++y) {
                        if (shouldCancel && shouldCancel()) {
                            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                            break;
                        }
                        WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), 1};
                        hr = converter->CopyPixels(
                            &rect, width * 4u, width * 4u, row.data());
                        if (FAILED(hr)) break;
                        for (UINT x = 0u; x < width; ++x) {
                            if (row[static_cast<std::size_t>(x) * 4u + 3u] < 255u) {
                                foundAlpha = true;
                                break;
                            }
                        }
                    }
                    if (SUCCEEDED(hr) && !foundAlpha) hr = E_FAIL;
                }
            }

            SafeRelease(converter);
            SafeRelease(frame);
            SafeRelease(decoder);
            return SUCCEEDED(hr) && width > 0u && height > 0u;
        };

        fasticc::BatchConversionCallbacks callbacks;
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

                    BatchComContext com;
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

        callbacks.convert = [formatError, resolveFormat, formatInfo, verifyOutput](
                const std::wstring& sourcePath,
                const fasticc::BatchConversionOptions& options,
                const fasticc::BatchConversionCancellationProbe& shouldCancel) {
            try {
                return [&]() {
                    fasticc::BatchConversionResult result;
                    auto cancelled = [&]() noexcept {
                        return shouldCancel && shouldCancel();
                    };
            if (sourcePath.empty()) {
                result.error = L"输入路径为空。";
                return result;
            }
            if (options.psdAutoExport && !IsPsdExtension(sourcePath)) {
                result.error = L"导出图片仅支持 PSD / PSB 文件。";
                return result;
            }
            if (cancelled()) {
                result.cancelled = true;
                result.error = L"已取消。";
                return result;
            }

            GUID container{};
            const fasticc::BatchConversionFormatInfo* selectedFormat =
                formatInfo(options.format);
            if (!selectedFormat || !resolveFormat(options.format, container)) {
                result.error = L"目标格式不受支持。";
                return result;
            }

            BatchComContext com;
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

            std::shared_ptr<DecodedImage> source;
            std::unique_ptr<BatchNativeColorInput> nativeSource;
            HRESULT hr = S_FALSE;
            if (!options.psdAutoExport) {
                BatchNativeColorInput native{};
                const HRESULT nativeHr = DecodeBatchNativeColorInput(
                    com.factory, sourcePath, shouldCancel, native);
                if (nativeHr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || cancelled()) {
                    result.cancelled = true;
                    result.error = L"已取消。";
                    return result;
                }
                if (nativeHr == S_OK &&
                    BatchNativeFormatSupportedByTarget(container, native.model,
                        native.meaningfulAlpha)) {
                    nativeSource = std::make_unique<BatchNativeColorInput>(std::move(native));
                    hr = S_OK;
                }
            }
            if (!nativeSource) {
                hr = options.psdAutoExport
                    ? DecodePsdComposite(com.factory, sourcePath, L"", source, 0u, false, shouldCancel)
                    : DecodeImageFile(com.factory, sourcePath, L"", source, 0u, false, false, shouldCancel);
            }
            if (cancelled() || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                result.cancelled = true;
                result.error = L"已取消。";
                return result;
            }
            if (!nativeSource) {
                if (FAILED(hr) || !source || source->width == 0u || source->height == 0u ||
                    source->srgbPixels.empty()) {
                    if (options.psdAutoExport && hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT) {
                        result.error = L"无法导出此 PSD / PSB 的像素格式。合成图导出支持 8 位和 16 位的灰度、RGB 或 CMYK。";
                        return result;
                    }
                    result.error = FAILED(hr)
                        ? formatError(hr, L"读取源文件失败：")
                        : L"读取源文件失败。";
                    return result;
                }
                if (source->IsAnimated() || source->animationSource) {
                    result.error = L"动画图像暂不支持批量静态转换。";
                    return result;
                }
            }

            // PSD composites and unsupported target/color combinations use the
            // established normalized-sRGB path. Compatible raster inputs retain
            // their source samples and ICC only through the native color seam.
            if (options.psdAutoExport) {
                if (source->firstFrameOnly ||
                    (source->sourceWidth && source->width != source->sourceWidth) ||
                    (source->sourceHeight && source->height != source->sourceHeight)) {
                    result.error = L"无法解码完整 PSD / PSB 合成图，未导出缩略图。";
                    return result;
                }
                const auto automaticFormat = HasMeaningfulAlpha(*source)
                    ? fasticc::BatchConversionFormat::Png : fasticc::BatchConversionFormat::Jpeg;
                selectedFormat = formatInfo(automaticFormat);
                resolveFormat(automaticFormat, container);
            }
            const wchar_t* extension = selectedFormat->extension;

            const FileIdentityRecord decodedIdentity = QueryFileIdentity(
                sourcePath, fasticc::FileIdentityQuerySite::DecodeAfter);
            if (!SameFileIdentity(sourceIdentity, decodedIdentity)) {
                result.error = L"源文件在读取期间发生变化，未生成目标文件。";
                return result;
            }

            const UINT sourceWidth = nativeSource ? nativeSource->width : source->width;
            const UINT sourceHeight = nativeSource ? nativeSource->height : source->height;
            UINT targetWidth = sourceWidth;
            UINT targetHeight = sourceHeight;
            fasticc::ComputeScaledDimensions(
                sourceWidth, sourceHeight, options.psdAutoExport ? 0u : options.maxLongEdge,
                targetWidth, targetHeight);
            std::shared_ptr<DecodedImage> working = source;
            if (nativeSource && (targetWidth != sourceWidth || targetHeight != sourceHeight)) {
                BatchNativeColorInput resized{};
                const HRESULT resizeHr = ResizeBatchNativeColorInput(
                    *nativeSource, targetWidth, targetHeight, shouldCancel, resized);
                if (resizeHr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || cancelled()) {
                    result.cancelled = true;
                    result.error = L"已取消。";
                    return result;
                }
                if (FAILED(resizeHr)) {
                    result.error = formatError(resizeHr, L"缩放源图像失败：");
                    return result;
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
                    return result;
            }
            if (cancelled()) {
                result.cancelled = true;
                result.error = L"已取消。";
                return result;
            }

            const std::filesystem::path sourceFs(sourcePath);
            const std::filesystem::path sourceDirectory = sourceFs.parent_path().empty()
                ? std::filesystem::path(L".") : sourceFs.parent_path();
            std::filesystem::path outputDirectory = sourceDirectory;
            if (!options.outputDirectory.empty()) {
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
            const std::wstring directName = stem + extension;
            const std::wstring directPath =
                (outputDirectory / directName).wstring();
            const bool sameAsSource = SamePath(directPath, sourcePath);
            const std::wstring baseName = sameAsSource ? stem + L"_converted" : stem;
            const auto makeDestination = [outputDirectory, baseName, extension](
                    unsigned int ordinal) {
                const std::wstring suffix = ordinal == 0u
                    ? std::wstring{}
                    : L"_" + std::to_wstring(ordinal + 1u);
                return (outputDirectory / (baseName + suffix + extension)).wstring();
            };
            // A candidate is encoded only after the no-overwrite name check.  A
            // final-name race is handled by trying the next numbered name; an
            // ambiguous rename is terminal and is never retried or deleted.
            constexpr unsigned int kMaximumNameAttempts = 10000u;
            for (unsigned int attempt = 0u; attempt < kMaximumNameAttempts; ++attempt) {
                if (cancelled()) {
                    result.cancelled = true;
                    result.error = L"已取消。";
                    return result;
                }

                const std::wstring destination = makeDestination(attempt);
                const DWORD destinationAttributes = GetFileAttributesW(destination.c_str());
                if (destinationAttributes != INVALID_FILE_ATTRIBUTES) continue;
                const DWORD destinationProbeError = GetLastError();
                if (destinationProbeError != ERROR_FILE_NOT_FOUND &&
                    destinationProbeError != ERROR_PATH_NOT_FOUND) {
                    result.error = L"无法检查目标文件是否已存在。";
                    return result;
                }

                const FileIdentityRecord beforeEncode = QueryFileIdentity(
                    sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary);
                if (!SameFileIdentity(sourceIdentity, beforeEncode)) {
                    result.error = L"源文件在提交前发生变化，未生成目标文件。";
                    return result;
                }

                BatchStageGuard stageGuard;
                const std::wstring& stage = stageGuard.path;
                const std::uint64_t maximumBytes = options.psdAutoExport ? 0u
                    : options.maxOutputBytes;
                const int maximumQuality = std::clamp(options.quality, 1, 100);
                const bool jpeg = IsEqualGUID(container, GUID_ContainerFormatJpeg);
                const auto discardCandidate = [&] {
                    if (stageGuard.Cleanup()) return true;
                    result.error += L" 暂存文件仍保留：" + stage;
                    return false;
                };
                const auto beginCandidate = [&] {
                    if (!discardCandidate()) return false;
                    // Windows can defer removal while another handle is open.
                    // Give each retry an independent, exclusively created stage.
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
                    // The encoder exclusively creates its stage. Retire the previous
                    // candidate through its creator identity before each retry.
                    if (!beginCandidate()) return false;
                    FileIdentityRecord encoded{};
                    const DecodedImage emptyNormalizedImage{};
                    const DecodedImage& encodeImage = working ? *working : emptyNormalizedImage;
                    HRESULT encodeHr = EncodeImageToFile(
                        stage, container, encodeImage, quality, sourcePath, com.factory,
                        false, 0u, &encoded, nativeSource.get());
                    stageGuard.Adopt(encoded);
                    if (encodeHr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT && nativeSource) {
                        // A WIC encoder may advertise the source model but still
                        // negotiate an incompatible frame pixel format. Retain
                        // the established normalized-sRGB fallback in that case.
                        const UINT fallbackWidth = nativeSource->width;
                        const UINT fallbackHeight = nativeSource->height;
                        if (!beginCandidate()) return false;
                        nativeSource.reset();
                        if (!source) {
                            hr = DecodeImageFile(com.factory, sourcePath, L"", source,
                                0u, false, false, shouldCancel);
                        }
                        if (FAILED(hr) || !source || source->width == 0u || source->height == 0u ||
                            source->srgbPixels.empty()) {
                            result.error = FAILED(hr)
                                ? formatError(hr, L"读取源文件失败：")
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
                            sourcePath, com.factory, false, 0u, &encoded);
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

                constexpr int kMaxShrinkSteps = 16;
                for (int step = 0; ; ++step) {
                    if (!encodeCandidate(maximumQuality)) return result;
                    if (fits()) break;

                    if (jpeg) {
                        int low = 1;
                        int high = maximumQuality - 1;
                        int bestQuality = 0;
                        int trialQuality = maximumQuality;
                        while (low <= high) {
                            trialQuality = low + (high - low) / 2;
                            if (!encodeCandidate(trialQuality)) return result;
                            if (fits()) {
                                bestQuality = trialQuality;
                                low = trialQuality + 1;
                            } else {
                                high = trialQuality - 1;
                            }
                        }
                        if (bestQuality != 0) {
                            if (bestQuality != trialQuality && !encodeCandidate(bestQuality)) return result;
                            if (fits()) break;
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
                    return result;
                }
                const FileIdentityRecord& stagedIdentity = stageGuard.identity;

                const UINT outputWidth = nativeSource ? nativeSource->width : working->width;
                const UINT outputHeight = nativeSource ? nativeSource->height : working->height;
                const bool requireAlpha = !IsEqualGUID(container, GUID_ContainerFormatJpeg) &&
                    (nativeSource ? nativeSource->meaningfulAlpha : HasMeaningfulAlpha(*working));
                if (!verifyOutput(
                        stage, outputWidth, outputHeight, requireAlpha,
                        container, com.factory, shouldCancel)) {
                    const bool wasCancelled = cancelled();
                    const bool cleaned = stageGuard.Cleanup();
                    result.cancelled = wasCancelled;
                    result.error = wasCancelled
                        ? L"已取消。"
                        : L"目标文件编码校验失败，原文件未修改。";
                    if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                    return result;
                }
                if (nativeSource && !VerifyBatchNativeColorOutput(
                        stage, *nativeSource, com.factory, shouldCancel)) {
                    const bool wasCancelled = cancelled();
                    const bool cleaned = stageGuard.Cleanup();
                    result.cancelled = wasCancelled;
                    result.error = wasCancelled ? L"已取消。" : L"目标文件未保留源颜色空间或 ICC，原文件未修改。";
                    if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                    return result;
                }
                if (cancelled()) {
                    const bool cleaned = stageGuard.Cleanup();
                    result.cancelled = true;
                    result.error = L"已取消。";
                    if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                    return result;
                }

                const FileIdentityRecord beforePublish = QueryFileIdentity(
                    sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary);
                if (!SameFileIdentity(sourceIdentity, beforePublish)) {
                    const bool cleaned = stageGuard.Cleanup();
                    result.error = L"源文件在提交前发生变化，未生成目标文件。";
                    if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                    return result;
                }
                if (cancelled()) {
                    const bool cleaned = stageGuard.Cleanup();
                    result.cancelled = true;
                    result.error = L"已取消。";
                    if (!cleaned) result.error += L" 暂存文件仍保留：" + stage;
                    return result;
                }

                const fasticc::FileCommitPublishResult publication =
                    fasticc::FileCommitTransaction::PublishNew(
                        stage, destination, &stagedIdentity);
                if (publication.committed) {
                    stageGuard.Disarm();
                    result.success = true;
                    result.outputPath = publication.committedPath.empty()
                        ? destination : publication.committedPath;
                    result.width = outputWidth;
                    result.height = outputHeight;
                    result.bytes = publication.committedIdentity.fileSize;
                    if (result.bytes == 0u) {
                        const FileIdentityRecord committed = QueryFileIdentity(
                            result.outputPath, fasticc::FileIdentityQuerySite::WriteBoundary);
                        result.bytes = committed.fileSize;
                    }
                    return result;
                }
                if (publication.publicationUnknown) {
                    // The rename may already have occupied the destination.  Do
                    // not retry and do not delete either the destination or an
                    // unknown stage; surface the exact path for inspection.
                    stageGuard.Disarm();
                    result.outputPath = publication.committedPath;
                    result.width = outputWidth;
                    result.height = outputHeight;
                    result.error = publication.error.empty()
                        ? L"目标文件已发布但身份无法确认，请人工核对：" + publication.committedPath
                        : publication.error;
                    return result;
                }

                if (!publication.recoveryPath.empty()) {
                    // A transaction that reports a recovery obligation owns
                    // the uncertainty.  Do not let the local stage guard
                    // delete a path that may now be named by that record.
                    stageGuard.Disarm();
                    result.outputPath = publication.committedPath;
                    result.error = publication.error.empty()
                        ? L"目标提交需要恢复核对，暂存/恢复路径已保留：" + publication.recoveryPath
                        : publication.error + L" 恢复路径已保留：" + publication.recoveryPath;
                    return result;
                }

                if (!publication.retainedStagedIdentity.valid ||
                    !publication.retainedStagedIdentity.hasStableFileId) {
                    // PublishNew clears stagedPath when it completed its own
                    // identity-bound cleanup.  Otherwise the guard remains
                    // the only cleanup authority for the original stage.
                } else {
                    stageGuard.Adopt(publication.retainedStagedIdentity);
                }
                const bool cleaned = publication.stagedPath.empty()
                    ? true : stageGuard.Cleanup();
                if (publication.stagedPath.empty()) stageGuard.Disarm();
                if (!cleaned) {
                    result.error = L"目标提交失败，暂存文件仍保留：" +
                        (publication.stagedPath.empty() ? stage : publication.stagedPath);
                    return result;
                }
                const bool nameConflict =
                    publication.errorCode == ERROR_FILE_EXISTS ||
                    publication.errorCode == ERROR_ALREADY_EXISTS;
                if (nameConflict) continue;
                result.error = publication.error.empty()
                    ? L"无法发布目标文件，原文件未修改。" : publication.error;
                return result;
            }

                    result.error = L"目标文件名冲突过多，未覆盖任何已有文件。";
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
