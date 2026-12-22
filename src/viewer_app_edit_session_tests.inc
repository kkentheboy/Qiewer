// Controlled production edit-session checks.  This file is included inside
// ViewerApp so the checks call the same quick-edit/render/workspace handlers as
// normal input, without creating a second test owner or fake edit pipeline.
    int RunControlledJpegCropEncodingTests(bool downloaded = false) {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_) return -1;
        wchar_t rootText[32768]{};
        const auto length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        const auto source = CurrentSourcePath();
        if (!length || length >= std::size(rootText) ||
            std::filesystem::path(source).parent_path().lexically_normal() !=
                std::filesystem::path(rootText).lexically_normal()) return -1;
        int failures = 0;
        const auto check = [&](bool value, const wchar_t* name) {
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(L"JPEG_CROP_ENCODING_TEST",
                std::wstring(value ? L"PASS " : L"FAIL ") + name);
        };
        const auto before = QueryFileIdentity(source);
        const auto readBytes = [](const std::wstring& path) {
            std::ifstream stream(path, std::ios::binary);
            return std::vector<char>(std::istreambuf_iterator<char>(stream), {});
        };
        const auto zone = downloaded ? readBytes(source + L":Zone.Identifier") : std::vector<char>{};
        const auto originalBytes = downloaded ? readBytes(source) : std::vector<char>{};
        if (downloaded) check(!zone.empty(), L"downloaded user JPEG fixture retains its original provenance stream");
        std::shared_ptr<DecodedImage> native;
        const HRESULT nativeHr = DecodePath(wicFactory_, source, L"", native, 0u, false, false);
        check(SUCCEEDED(nativeHr) && native && (downloaded ? native->width > 1u && native->height > 1u :
                native->width == 4128u && native->height == 6192u),
            L"user camera JPEG decodes at oriented full native resolution");
        if (!native) return failures + 1;
        fasticc::EditRecipe recipe;
        fasticc::EditOperation operation;
        operation.kind = fasticc::EditOperationKind::Crop;
        operation.left = 0.1f; operation.top = 0.1f;
        operation.right = 0.9f; operation.bottom = 0.9f;
        recipe.Append(operation);
        const auto cropped = fasticc::ApplyEditRecipe(*native, recipe);
        check(cropped && cropped->width < native->width && cropped->height < native->height,
            L"real JPEG pixels replay the production crop recipe");
        if (cropped) {
            for (bool metadata : {false, true}) {
                const auto stage = (std::filesystem::path(rootText) /
                    (metadata ? L"crop-with-metadata.tmp" : L"crop-without-metadata.tmp")).wstring();
                FileIdentityRecord owned{};
                const HRESULT hr = EncodeImageToFile(stage, GUID_ContainerFormatJpeg, *cropped,
                    95, metadata ? source : std::wstring{}, wicFactory_, false, 0u, &owned);
                fasticc::AppendDiagnosticLog(L"JPEG_CROP_ENCODING_TEST",
                    L"encode metadata=" + std::to_wstring(metadata ? 1 : 0) + L" hr=" +
                    std::to_wstring(static_cast<std::uint32_t>(hr)));
                check(SUCCEEDED(hr) && owned.valid &&
                    VerifySavedImageFile(stage, cropped->width, cropped->height, false,
                        &GUID_ContainerFormatJpeg, wicFactory_),
                    metadata ? L"cropped camera JPEG encodes and redecodes with source metadata" :
                        L"cropped camera JPEG encodes and redecodes without metadata");
            }
        }
        check(SameFileIdentity(before, QueryFileIdentity(source)),
            L"encoding tests leave the project source copy unchanged");
        if (cropped) {
            FileIdentityRecord afterBackup{};
            const auto backup = CreateUndoBackup(source, &afterBackup, &before);
            check(!backup.empty() && OwnedCheckpointIdentity(backup).valid,
                L"actual camera crop retains the protected undo checkpoint before publication");
            if (downloaded) check(!backup.empty() && readBytes(backup + L":Zone.Identifier") == zone,
                L"checkpoint retains exact downloaded source provenance bytes");
            std::wstring saveError;
            FileIdentityRecord committed{};
            const bool saved = !backup.empty() && SaveImageOverPath(*cropped, source, false,
                &saveError, wicFactory_, nullptr, {}, &afterBackup, {}, &committed);
            check(saved && committed.valid && VerifySavedImageFile(source, cropped->width, cropped->height,
                false, &GUID_ContainerFormatJpeg, wicFactory_),
                L"camera crop publishes through actual source replacement and redecodes");
            if (!saved) fasticc::AppendDiagnosticLog(L"JPEG_CROP_ENCODING_TEST", L"save error=" + saveError);
            if (downloaded) check(saved && readBytes(source + L":Zone.Identifier") == zone,
                L"actual cropped replacement retains exact downloaded source provenance bytes");
            if (!backup.empty()) {
                const auto restored = (std::filesystem::path(rootText) / L"restored-original.jpg").wstring();
                const auto restoredResult = fasticc::FileCommitTransaction::RestoreCheckpointNew(
                    backup, restored, OwnedCheckpointIdentity(backup));
                std::shared_ptr<DecodedImage> restoredImage;
                // The checkpoint preserves the original EXIF 8 + 6192x4128
                // encoded raster, rather than baking its orientation like the
                // edited save. Verify the restored visual geometry by decode.
                const HRESULT restoreDecodeHr = restoredResult.committed
                    ? DecodePath(wicFactory_, restored, L"", restoredImage, 0u, false, false) : E_FAIL;
                check(restoredResult.committed && SUCCEEDED(restoreDecodeHr) && restoredImage &&
                    restoredImage->width == native->width && restoredImage->height == native->height &&
                    QueryFileIdentity(restored).fileSize == before.fileSize,
                    L"retained camera checkpoint restores original native geometry and byte count without overwrite");
                if (downloaded) check(restoredResult.committed && readBytes(restored) == originalBytes &&
                    readBytes(restored + L":Zone.Identifier") == zone,
                    L"restored download retains original JPEG and provenance byte for byte");
            }
        }
        fasticc::AppendDiagnosticLog(L"JPEG_CROP_ENCODING_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledRecoveryNoticeTests(unsigned phase) {
        if (!ControlledGuiValidationMode()) return -1;
        if (phase == 100u) return folderBrowse_.FolderScanPending() ? 1 : 0;
        if (phase > 7u || CurrentSourcePath().empty()) return -1;
        wchar_t rootText[32768]{};
        const auto length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) return -1;
        const auto root = std::filesystem::path(rootText).lexically_normal();
        if (std::filesystem::path(CurrentSourcePath()).parent_path().lexically_normal() != root) return -1;
        const auto journal = root / L"notice-regression.journal";
        const auto interruptedSource = root / L"interrupted-original.bin";
        const auto interruptedRecovery = root / L"interrupted.recovery";
        const auto interruptedPrepared = root / L"interrupted.prepared";
        const auto interruptedJournal = root / L"interrupted.journal";
        int failures = 0;
        const auto check = [&](bool condition, const wchar_t* label) {
            if (!condition) ++failures;
            fasticc::AppendDiagnosticLog(L"RECOVERY_NOTICE_TEST",
                std::wstring(condition ? L"PASS " : L"FAIL ") + label);
        };
        if (phase == 0u) {
            check(!std::filesystem::exists(root / L"Undo"), L"optional Undo directory has never been created");
            check(discoveredRecoveryRecords_.empty() &&
                toastText_.find(L"发现恢复") == std::wstring::npos,
                L"actual startup scan produces no recovery record or false toast");
            ToggleViewportThumbnailBrowserAtCursor(false);
            NavigateThumbnailBrowserToFolder(root.wstring());
            check(folderBrowse_.FolderScanPending(),
                L"large folder opens through the actual thumbnail directory scan");
        } else if (phase == 1u) {
            check(!folderBrowse_.FolderScanPending() && ViewportThumbnailBrowserActive() &&
                discoveredRecoveryRecords_.empty() && toastText_.find(L"发现恢复") == std::wstring::npos,
                L"large thumbnail folder produces no false recovery notification");
            // Old checkpoints and malformed records remain inspectable without
            // turning an ordinary folder open into a recovery warning.
            const auto sourceIdentity = QueryFileIdentity(CurrentSourcePath());
            const auto checkpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
                CurrentSourcePath(), (root / L"Undo").wstring(), &sourceIdentity);
            check(checkpoint.Succeeded(), L"ordinary old checkpoint is retained for on-demand review");
            const std::wstring text = L"unknown recovery artifact retained for inspection\r\n";
            std::ofstream stream(journal, std::ios::binary);
            stream.write(reinterpret_cast<const char*>(text.data()),
                static_cast<std::streamsize>(text.size() * sizeof(wchar_t)));
            stream.close();
            check(!stream.fail() && QueryFileIdentity(journal.wstring()).valid,
                L"controlled malformed journal exists inside the test-owned folder");
            QueueThumbnailDirectoryScan(root.wstring(), false, true);
            check(folderBrowse_.FolderScanPending(), L"actual discovery dispatches the existing folder scan");
        } else {
            const auto found = std::find_if(discoveredRecoveryRecords_.begin(), discoveredRecoveryRecords_.end(),
                [&](const auto& record) { return SamePath(record.journalPath, journal.wstring()); });
            check(!folderBrowse_.FolderScanPending() && found != discoveredRecoveryRecords_.end(),
                L"actual refresh retains a malformed journal for recovery review");
            check(QueryFileIdentity(journal.wstring()).valid && QueryFileIdentity(CurrentSourcePath()).valid,
                L"source and recovery evidence remain preserved");
            check(std::any_of(discoveredRecoveryRecords_.begin(), discoveredRecoveryRecords_.end(),
                    [](const auto& record) { return record.hasMapping; }),
                L"ordinary checkpoint stays in the recovery-menu projection");
            const auto mapped = std::find_if(discoveredRecoveryRecords_.begin(), discoveredRecoveryRecords_.end(),
                [](const auto& record) { return record.hasMapping; });
            if (mapped != discoveredRecoveryRecords_.end()) {
                check(HasVerifiedExplicitRecovery(*mapped) && !IsActionableInterruptedRecovery(*mapped),
                    L"a verified ordinary checkpoint keeps explicit recovery without a proactive notice");
                auto incomplete = *mapped;
                incomplete.mappingIdentity.hasStableFileId = false;
                check(!HasVerifiedExplicitRecovery(incomplete), L"unverified mapping never offers a recovery confirmation");
            }
            if (phase == 5u) {
                const auto interrupted = std::find_if(discoveredRecoveryRecords_.begin(),
                    discoveredRecoveryRecords_.end(), [&](const auto& record) {
                        return SamePath(record.journalPath, interruptedJournal.wstring());
                    });
                check(interrupted != discoveredRecoveryRecords_.end() &&
                    IsActionableInterruptedRecovery(*interrupted) &&
                    toastText_.find(interruptedSource.filename().wstring()) != std::wstring::npos &&
                    toastText_.find(L"原位置缺失") != std::wstring::npos,
                    L"verified interrupted transaction names the missing file and recovery action");
                if (interrupted != discoveredRecoveryRecords_.end()) {
                    auto newer = *interrupted;
                    newer.originalPath = (root / L"newly-interrupted.bin").wstring();
                    const std::vector<fasticc::FileCommitRecoveryRecord> previous{*interrupted};
                    const std::vector<fasticc::FileCommitRecoveryRecord> mixed{*interrupted, newer};
                    const auto* selected = FindNewRecoveryNoticeRecord(previous, mixed);
                    check(selected && selected->originalPath == newer.originalPath,
                        L"a new record is named even when an old actionable record comes first");
                    newer.recoveryIdentity.hasStableFileId = false;
                    check(!IsActionableInterruptedRecovery(newer), L"incomplete identity never offers recovery");
                    newer = *interrupted;
                    newer.state = fasticc::FileCommitRecoveryState::Prepared;
                    check(!IsActionableInterruptedRecovery(newer), L"unconfirmed prepared state never offers recovery");
                }
            } else {
                check(toastText_.find(L"发现恢复") == std::wstring::npos &&
                    toastText_.find(L"未完成文件操作") == std::wstring::npos,
                    L"old, diagnostic, unchanged or occupied records never raise a generic open warning");
            }
            if (phase == 3u) {
                std::ofstream stream(journal, std::ios::binary | std::ios::app);
                stream.put('x'); stream.close();
                check(!stream.fail(), L"test-owned recovery evidence changes for the next scan");
            }
            if (phase == 4u) {
                const auto writeBytes = [](const auto& path, const char* bytes) {
                    std::ofstream stream(path, std::ios::binary);
                    stream << bytes;
                    stream.close();
                    return !stream.fail();
                };
                check(writeBytes(interruptedSource, "original bytes") &&
                    writeBytes(interruptedPrepared, "prepared bytes"),
                    L"interrupted transaction owns independent source and prepared fixtures");
                const auto originalIdentity = QueryFileIdentity(interruptedSource.wstring());
                const auto preparedIdentity = QueryFileIdentity(interruptedPrepared.wstring());
                check(MoveFileExW(interruptedSource.c_str(), interruptedRecovery.c_str(),
                    MOVEFILE_WRITE_THROUGH) != FALSE, L"interrupted fixture displaces only its owned source");
                std::wstring text = L"QIEWER_REPLACE_V2\r\nversion=2\r\nstage=original_moved\r\nsource=" +
                    interruptedSource.wstring() + L"\r\nrecovery=" + interruptedRecovery.wstring() +
                    L"\r\nprepared=" + interruptedPrepared.wstring() + L"\r\n";
                const auto appendIdentity = [&](const wchar_t* name, const auto& identity) {
                    const std::wstring prefix(name);
                    text += prefix + L"_valid=1\r\n" + prefix + L"_stable=1\r\n" +
                        prefix + L"_volume=" + std::to_wstring(identity.volumeSerialNumber) + L"\r\n" +
                        prefix + L"_fileid=" + std::to_wstring(identity.fileIndex) + L"\r\n" +
                        prefix + L"_size=" + std::to_wstring(identity.fileSize) + L"\r\n" +
                        prefix + L"_lastwrite_high=" + std::to_wstring(identity.lastWrite.dwHighDateTime) + L"\r\n" +
                        prefix + L"_lastwrite_low=" + std::to_wstring(identity.lastWrite.dwLowDateTime) + L"\r\n";
                };
                appendIdentity(L"original", originalIdentity);
                appendIdentity(L"prepared", preparedIdentity);
                std::ofstream stream(interruptedJournal, std::ios::binary);
                stream.write(reinterpret_cast<const char*>(text.data()),
                    static_cast<std::streamsize>(text.size() * sizeof(wchar_t)));
                stream.close();
                check(!stream.fail(), L"recognized interrupted journal reaches real background discovery");
                const auto beforeCommit = fileCommitActivityRevision_.load(std::memory_order_acquire);
                std::uint64_t duringCommit = beforeCommit;
                {
                    FileCommitActivity activity(activeFileCommitCount_, fileCommitActivityRevision_,
                        shuttingDown_, fileCommitAdmissionMutex_);
                    duringCommit = fileCommitActivityRevision_.load(std::memory_order_acquire);
                    check(activity.Allowed() && !CanApplyRecoveryScan(true, beforeCommit),
                        L"active publication rejects a recovery snapshot");
                    toastText_.clear();
                    QueueThumbnailDirectoryScan(root.wstring(), false, true);
                    const auto deadline = GetTickCount64() + 5000u;
                    while (folderBrowse_.FolderScanPending() && GetTickCount64() < deadline) {
                        MSG message{};
                        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                            TranslateMessage(&message); DispatchMessageW(&message);
                        }
                        Sleep(5u);
                    }
                    check(!folderBrowse_.FolderScanPending() &&
                        toastText_.find(L"未完成文件操作") == std::wstring::npos &&
                        std::none_of(discoveredRecoveryRecords_.begin(), discoveredRecoveryRecords_.end(),
                            IsActionableInterruptedRecovery),
                        L"actual scan overlapping a live publication does not report or consume its journal");
                }
                check(duringCommit != beforeCommit && !CanApplyRecoveryScan(true, beforeCommit),
                    L"a completed publication also rejects an older queued recovery snapshot");
            } else if (phase == 6u) {
                std::ofstream stream(interruptedSource, std::ios::binary);
                stream << "new external occupant";
                stream.close();
                check(!stream.fail(), L"occupied original fixture is preserved for the next scan");
            } else if (phase == 7u) {
                check(QueryFileIdentity(interruptedSource.wstring()).valid &&
                    QueryFileIdentity(interruptedRecovery.wstring()).valid &&
                    std::none_of(discoveredRecoveryRecords_.begin(), discoveredRecoveryRecords_.end(),
                        IsActionableInterruptedRecovery),
                    L"occupied target keeps recovery evidence without offering an automatic recovery warning");
            }
            if (phase < 7u) {
                toastText_.clear();
                QueueThumbnailDirectoryScan(root.wstring(), false, true);
                check(folderBrowse_.FolderScanPending(), L"repeat discovery uses the actual folder scan");
            }
        }
        fasticc::AppendDiagnosticLog(L"RECOVERY_NOTICE_TEST", L"PHASE " + std::to_wstring(phase) +
            (failures ? L" FAIL" : L" PASS") + L" failures=" + std::to_wstring(failures));
        if (phase == 7u) fasticc::AppendDiagnosticLog(L"RECOVERY_NOTICE_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledRawPreviewExtractionTests() {
        if (!ControlledGuiValidationMode()) return -1;
        wchar_t rootText[32768]{};
        const auto length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) return -1;
        const auto root = std::filesystem::path(rootText);
        int failures = 0;
        int checks = 0;
        const auto check = [&](bool condition, const wchar_t* message) {
            ++checks;
            if (!condition) ++failures;
            fasticc::AppendDiagnosticLog(L"RAW_EXTRACTION_TEST",
                std::wstring(condition ? L"PASS " : L"FAIL ") + message);
        };
        std::vector<BYTE> realPreview;
        UINT edge = 0u, orientation = 0u;
        check(fasticc::ExtractEmbeddedRawPreview((root / L"alias.ARW").wstring(), 720u,
            realPreview, {}, &edge, &orientation) && !realPreview.empty() && edge >= 720u,
            L"real Sony embedded preview retains sufficient quality");
        std::vector<BYTE> cancelledPreview{1u};
        UINT cancelledEdge = 123u, cancelledOrientation = 123u;
        check(!fasticc::ExtractEmbeddedRawPreview((root / L"alias.ARW").wstring(), 720u,
            cancelledPreview, [] { return true; }, &cancelledEdge, &cancelledOrientation) &&
            cancelledPreview.empty() && cancelledEdge == 0u && cancelledOrientation == 0u,
            L"early cancellation clears output and metadata");
        std::vector<BYTE> copyCancelled;
        cancelledEdge = 123u; cancelledOrientation = 123u;
        check(!fasticc::ExtractEmbeddedRawPreview((root / L"alias.ARW").wstring(), 720u,
            copyCancelled, [&] { return !copyCancelled.empty(); }, &cancelledEdge, &cancelledOrientation) &&
            copyCancelled.empty() && cancelledEdge == 0u && cancelledOrientation == 0u,
            L"copy-stage cancellation clears the allocated real preview and metadata");

        // A TIFF-owned long JPEG entropy segment reproduces the previously
        // uninterruptible structured-candidate traversal. No real source is changed.
        std::vector<BYTE> jpeg{0xff,0xd8,0xff,0xc0,0,17,8,1,0xe0,2,0x80,3,
            1,0x11,0,2,0x11,0,3,0x11,0,0xff,0xda,0,12,3,1,0,2,0x11,3,0x11,0,0x3f,0};
        jpeg.insert(jpeg.end(), 4u * 1024u * 1024u, 0xa5);
        jpeg.push_back(0xff); jpeg.push_back(0xd9);
        std::vector<BYTE> container(64u, 0u);
        const auto put16 = [&](std::size_t at, unsigned value) {
            container[at] = static_cast<BYTE>(value);
            container[at + 1u] = static_cast<BYTE>(value >> 8u);
        };
        const auto put32 = [&](std::size_t at, std::uint32_t value) {
            for (unsigned i = 0; i < 4u; ++i) container[at + i] = static_cast<BYTE>(value >> (8u * i));
        };
        container[0] = 'I'; container[1] = 'I'; put16(2u, 42u); put32(4u, 8u); put16(8u, 3u);
        put16(10u, 0x0112u); put16(12u, 3u); put32(14u, 1u); put16(18u, 1u);
        put16(22u, 0x0201u); put16(24u, 4u); put32(26u, 1u); put32(30u, 64u);
        put16(34u, 0x0202u); put16(36u, 4u); put32(38u, 1u);
        put32(42u, static_cast<std::uint32_t>(jpeg.size()));
        container.insert(container.end(), jpeg.begin(), jpeg.end());
        const auto fixture = root / L"cancel-candidate.ARW";
        {
            std::ofstream stream(fixture, std::ios::binary);
            stream.write(reinterpret_cast<const char*>(container.data()),
                static_cast<std::streamsize>(container.size()));
            check(stream.good(), L"project-local structured cancellation fixture written");
        }
        unsigned cancellationChecks = 0u;
        std::vector<BYTE> candidate;
        check(!fasticc::ExtractEmbeddedRawPreview(fixture.wstring(), 640u, candidate,
            [&] { return ++cancellationChecks >= 20u; }) && candidate.empty() && cancellationChecks >= 20u,
            L"cancellation reaches structured JPEG entropy traversal before completion");
        std::vector<BYTE> retry;
        UINT retryEdge = 0u, retryOrientation = 0u;
        check(fasticc::ExtractEmbeddedRawPreview((root / L"alias.ARW").wstring(), 720u,
            retry, {}, &retryEdge, &retryOrientation) && retry == realPreview &&
            retryEdge == edge && retryOrientation == orientation,
            L"real preview bytes and orientation remain unchanged after cancellation");
        IWICImagingFactory* thumbnailFactory = nullptr;
        const auto factoryHr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&thumbnailFactory));
        std::shared_ptr<DecodedImage> thumbnail;
        const auto thumbHr = SUCCEEDED(factoryHr) ? DecodeEmbeddedThumbnailForFastBrowse(
            thumbnailFactory, (root / L"alias.jpg").wstring(), 720u, thumbnail) : factoryHr;
        check(SUCCEEDED(thumbHr) && thumbnail &&
            ((thumbnail->width == 160u && thumbnail->height == 106u) ||
             (thumbnail->width == 106u && thumbnail->height == 160u)) &&
            thumbnail->sourceWidth != 0u && thumbnail->sourceHeight != 0u &&
            thumbnail->srgbPixels.size() == static_cast<std::size_t>(thumbnail->width) * thumbnail->height * 4u,
            L"real Sony WIC EXIF path crops the seven-pixel bars without losing source dimensions");
        if (thumbnail) fasticc::AppendDiagnosticLog(L"RAW_EXTRACTION_TEST",
            L"thumbnail=" + std::to_wstring(thumbnail->width) + L"x" + std::to_wstring(thumbnail->height) +
            L" source=" + std::to_wstring(thumbnail->sourceWidth) + L"x" + std::to_wstring(thumbnail->sourceHeight));

        // Exercise the Explorer-cache repair seam with the real JPEG's WIC
        // thumbnail, without asking Shell for a cache entry or touching the
        // source file. CreateOrientedSourceFromSource gives this test the same
        // already-oriented thumbnail pixels that the Shell cache path consumes.
        const auto aliasJpeg = (root / L"alias.jpg").wstring();
        const auto aliasIdentityBeforeCacheRepair = QueryFileIdentity(aliasJpeg);
        IWICBitmapDecoder* cacheDecoder = nullptr;
        IWICBitmapFrameDecode* cacheFrame = nullptr;
        IWICBitmapSource* cacheThumbnail = nullptr;
        IWICBitmapSource* cacheOriented = nullptr;
        IWICBitmapSource* cacheConverter = nullptr;
        UINT cacheWidth = 0u;
        UINT cacheHeight = 0u;
        std::vector<BYTE> cachePixels;
        HRESULT cacheHr = factoryHr;
        if (SUCCEEDED(cacheHr) && thumbnailFactory) {
            cacheHr = thumbnailFactory->CreateDecoderFromFilename(
                aliasJpeg.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnDemand, &cacheDecoder);
        }
        if (SUCCEEDED(cacheHr) && cacheDecoder) cacheHr = cacheDecoder->GetFrame(0u, &cacheFrame);
        if (SUCCEEDED(cacheHr) && cacheFrame) cacheHr = cacheFrame->GetThumbnail(&cacheThumbnail);
        if ((FAILED(cacheHr) || !cacheThumbnail) && cacheDecoder) {
            SafeRelease(cacheThumbnail);
            cacheHr = cacheDecoder->GetThumbnail(&cacheThumbnail);
        }
        if (SUCCEEDED(cacheHr) && cacheThumbnail && cacheFrame) {
            cacheHr = CreateOrientedSourceFromSource(
                thumbnailFactory, cacheFrame, cacheThumbnail, &cacheOriented);
        }
        if (SUCCEEDED(cacheHr) && cacheOriented) cacheHr = cacheOriented->GetSize(&cacheWidth, &cacheHeight);
        if (SUCCEEDED(cacheHr) && cacheOriented) {
            cacheHr = CreatePbgraConverter(thumbnailFactory, cacheOriented, &cacheConverter);
        }
        if (SUCCEEDED(cacheHr) && cacheConverter && cacheWidth > 0u && cacheHeight > 0u) {
            cacheHr = CopyPixelsToVector(
                cacheConverter, cacheWidth, cacheHeight, cachePixels);
        }
        const bool cacheSourceReady = SUCCEEDED(cacheHr) && cacheWidth > 0u && cacheHeight > 0u &&
            cachePixels.size() == static_cast<std::size_t>(cacheWidth) * cacheHeight * 4u;
        const auto cacheOriginalPixels = cachePixels;
        const UINT cacheOriginalWidth = cacheWidth;
        const UINT cacheOriginalHeight = cacheHeight;
        UINT cacheSourceWidth = 0u;
        UINT cacheSourceHeight = 0u;
        bool cacheSourceGeometryVerified = false;
        const bool cacheCrop = cacheSourceReady && TryRepairExplorerCachedJpegPreviewPixels(
            thumbnailFactory, aliasJpeg, cachePixels, cacheWidth, cacheHeight,
            &cacheSourceWidth, &cacheSourceHeight, &cacheSourceGeometryVerified);
        const bool cacheShape = (cacheWidth == 160u && cacheHeight == 106u) ||
            (cacheWidth == 106u && cacheHeight == 160u);
        const bool cacheNativeShape = (cacheOriginalWidth == 160u && cacheOriginalHeight == 120u) ||
            (cacheOriginalWidth == 120u && cacheOriginalHeight == 160u);
        check(cacheSourceReady && cacheNativeShape && cacheCrop && cacheShape &&
            cacheSourceGeometryVerified && cacheSourceWidth > 0u && cacheSourceHeight > 0u &&
            cachePixels.size() == static_cast<std::size_t>(cacheWidth) * cacheHeight * 4u,
            L"real WIC oriented thumbnail repairs the Explorer-cache payload to 160x106 or 106x160");

        const auto repairedPixels = cachePixels;
        const UINT repairedWidth = cacheWidth;
        const UINT repairedHeight = cacheHeight;
        UINT secondSourceWidth = 0u;
        UINT secondSourceHeight = 0u;
        bool secondSourceGeometryVerified = false;
        const bool secondCacheCrop = cacheSourceReady && TryRepairExplorerCachedJpegPreviewPixels(
            thumbnailFactory, aliasJpeg, cachePixels, cacheWidth, cacheHeight,
            &secondSourceWidth, &secondSourceHeight, &secondSourceGeometryVerified);
        check(cacheSourceReady && !secondCacheCrop && cacheWidth == repairedWidth &&
            cacheHeight == repairedHeight && cachePixels == repairedPixels &&
            secondSourceGeometryVerified && secondSourceWidth == cacheSourceWidth &&
            secondSourceHeight == cacheSourceHeight,
            L"second cache repair retains the already source-ratio-matched payload");

        std::vector<BYTE> unknownSourcePixels = cacheOriginalPixels;
        UINT unknownSourceWidth = cacheOriginalWidth;
        UINT unknownSourceHeight = cacheOriginalHeight;
        UINT unknownVerifiedWidth = 0u;
        UINT unknownVerifiedHeight = 0u;
        bool unknownGeometryVerified = false;
        const bool unknownSourceCrop = cacheSourceReady && TryRepairExplorerCachedJpegPreviewPixels(
            thumbnailFactory, L"", unknownSourcePixels, unknownSourceWidth, unknownSourceHeight,
            &unknownVerifiedWidth, &unknownVerifiedHeight, &unknownGeometryVerified);
        check(cacheSourceReady && !unknownSourceCrop && unknownSourceWidth == cacheOriginalWidth &&
            unknownSourceHeight == cacheOriginalHeight && unknownSourcePixels == cacheOriginalPixels &&
            unknownVerifiedWidth == 0u && unknownVerifiedHeight == 0u && !unknownGeometryVerified,
            L"unknown source metadata retains the original cache payload");

        std::vector<BYTE> darkPixels(cacheOriginalPixels.size(), 0u);
        for (std::size_t pixel = 3u; pixel < darkPixels.size(); pixel += 4u) darkPixels[pixel] = 255u;
        const auto darkOriginalPixels = darkPixels;
        UINT darkWidth = cacheOriginalWidth;
        UINT darkHeight = cacheOriginalHeight;
        UINT darkSourceWidth = 0u;
        UINT darkSourceHeight = 0u;
        bool darkGeometryVerified = false;
        const bool darkCrop = cacheSourceReady && TryRepairExplorerCachedJpegPreviewPixels(
            thumbnailFactory, aliasJpeg, darkPixels, darkWidth, darkHeight,
            &darkSourceWidth, &darkSourceHeight, &darkGeometryVerified);
        check(cacheSourceReady && !darkCrop && darkWidth == cacheOriginalWidth &&
            darkHeight == cacheOriginalHeight && darkPixels == darkOriginalPixels,
            L"pure-dark cache payload retains its original geometry and pixels");

        std::vector<BYTE> cancelledCachePixels = cacheOriginalPixels;
        UINT cancelledCacheWidth = cacheOriginalWidth;
        UINT cancelledCacheHeight = cacheOriginalHeight;
        UINT cancelledSourceWidth = 0u;
        UINT cancelledSourceHeight = 0u;
        bool cancelledGeometryVerified = false;
        const bool cancelledCacheCrop = cacheSourceReady && TryRepairExplorerCachedJpegPreviewPixels(
            thumbnailFactory, aliasJpeg, cancelledCachePixels, cancelledCacheWidth,
            cancelledCacheHeight, &cancelledSourceWidth, &cancelledSourceHeight,
            &cancelledGeometryVerified, [] { return true; });
        check(cacheSourceReady && !cancelledCacheCrop && cancelledCacheWidth == cacheOriginalWidth &&
            cancelledCacheHeight == cacheOriginalHeight && cancelledCachePixels == cacheOriginalPixels,
            L"cache repair cancellation preserves the original payload");

        const auto aliasIdentityAfterCacheRepair = QueryFileIdentity(aliasJpeg);
        check(aliasIdentityBeforeCacheRepair.valid && aliasIdentityAfterCacheRepair.valid &&
            SameFileIdentity(aliasIdentityBeforeCacheRepair, aliasIdentityAfterCacheRepair),
            L"cache repair leaves the real JPEG source identity unchanged");
        fasticc::AppendDiagnosticLog(L"RAW_EXTRACTION_TEST",
            L"cache=" + std::to_wstring(cacheWidth) + L"x" + std::to_wstring(cacheHeight) +
            L" crop=" + std::to_wstring(cacheCrop ? 1 : 0));
        SafeRelease(cacheConverter);
        SafeRelease(cacheOriented);
        SafeRelease(cacheThumbnail);
        SafeRelease(cacheFrame);
        SafeRelease(cacheDecoder);
        SafeRelease(thumbnailFactory);
        fasticc::AppendDiagnosticLog(L"RAW_EXTRACTION_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures) + L" checks=" + std::to_wstring(checks));
        return failures;
    }

    int RunControlledPairedDeleteSafetyTests() {
        if (!ControlledGuiValidationMode()) return -1;
        wchar_t rootText[32768]{};
        const auto length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) return -1;
        const auto root = std::filesystem::path(rootText);
        const auto display = (root / L"alias.jpg").wstring();
        const auto raw = (root / L"alias.ARW").wstring();
        if (!QueryFileIdentity(display).valid || !QueryFileIdentity(raw).valid) return -1;
        struct DialogCapture {
            DialogCapture() { gControlledFileSafetyDialogCapture = true; }
            ~DialogCapture() { gControlledFileSafetyDialogCapture = false; }
        } capture;
        struct ChangedDeleteConsentCapture {
            bool previous = gControlledFileSafetyChangedDeleteConsent;
            ~ChangedDeleteConsentCapture() {
                gControlledFileSafetyChangedDeleteConsent = previous;
            }
        } changedDeleteConsentCapture;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"RAW_PAIR_SAFETY_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto full = fasticc::ScanImageFolder(display, true, fasticc::BrowseSortMode::NameAscending);
        photoAssets_ = full.assets;
        std::vector<std::pair<std::wstring, FileIdentityRecord>> capturedMembers;
        const auto paths = PhotoAssetPaths(display, &capturedMembers);
        check(paths.size() == 2u && capturedMembers.size() == 2u && capturedMembers[1].second.valid,
            L"actual full scan unique real JPG RAW pair carries captured member identities");
        const auto fast = fasticc::ScanImageFolderNavigationList(display, true, fasticc::BrowseSortMode::NameAscending);
        photoAssets_ = fast.assets;
        check(PhotoAssetPaths(display).empty(), L"provisional pair cannot authorize delete without full member identity");
        photoAssets_ = full.assets;
        for (auto& asset : photoAssets_) if (asset.displayPath == display) asset.casePolicy = fasticc::PathCasePolicy::Unknown;
        check(PhotoAssetPaths(display).empty(), L"unknown or changed snapshot policy refuses paired delete");
        photoAssets_ = full.assets;
        const auto originalDisplay = QueryFileIdentity(display);
        const auto originalRaw = QueryFileIdentity(raw);
        auto rejectedExpectedIdentity = originalDisplay;
        if (rejectedExpectedIdentity.valid) {
            rejectedExpectedIdentity.fileSize = rejectedExpectedIdentity.fileSize ==
                (std::numeric_limits<std::uint64_t>::max)()
                ? 0u : rejectedExpectedIdentity.fileSize + 1u;
        }
        const auto deleteGenerationBefore = deletePhotoGeneration_.load(std::memory_order_acquire);
        const auto deletedUndoCountBefore = deletedAssetUndoStack_.size();
        const auto recipePendingBefore = recipeSave_.PendingCount();
        struct DeleteStateSnapshot {
            bool sessionActive = false;
            std::vector<fasticc::DocumentSession::HistoryItem> sessionHistory;
            std::size_t sessionHistoryIndex = 0u;
            std::uint64_t sessionRevision = 0u;
            std::uint64_t sessionSavedRevision = 0u;
            std::uint64_t sessionNode = 0u;
            std::uint64_t sessionStateVersion = 0u;
            bool sessionDirty = false;
            WorkspaceMode workspaceMode = WorkspaceMode::Normal;
            bool editWorkspaceActive = false;
            fasticc::EditTool editTool = fasticc::EditTool::None;
            bool dirty = false;
            bool autoSave = false;
            bool chromaMode = false;
            bool chromaPending = false;
            bool chromaBusy = false;
            bool chromaSessionChanged = false;
            bool ocrBusy = false;
            bool ocrVisible = false;
            bool ocrSplitWorkspace = false;
            std::size_t undoCount = 0u;
            std::size_t redoCount = 0u;
            std::size_t deletedUndoCount = 0u;
            std::size_t backupCount = 0u;
            unsigned int recipePendingCount = 0u;
            std::size_t recipeFailedCount = 0u;
            bool recipeDrainPending = false;
            bool editSaveBusy = false;
            bool editCommitBusy = false;
            unsigned int activeFileCommitCount = 0u;
            std::uint64_t deleteGeneration = 0u;
            std::uint64_t deletedUndoGeneration = 0u;
            bool deleteBusy = false;
            bool deletedUndoBusy = false;
            std::size_t currentIndex = 0u;
            std::wstring currentSource;
            std::wstring displayedSourcePath;
            FileIdentityRecord displayedSourceIdentity{};
            FileIdentityRecord displayIdentity{};
            FileIdentityRecord rawIdentity{};
        };
        const auto countUndoBackups = [&]() {
            std::size_t count = 0u;
            for (const auto& snapshot : undoStack_) if (!snapshot.backupPath.empty()) ++count;
            for (const auto& snapshot : redoStack_) if (!snapshot.backupPath.empty()) ++count;
            for (const auto& record : deletedAssetUndoStack_) {
                for (const auto& file : record.files) if (!file.second.empty()) ++count;
            }
            return count;
        };
        const auto captureDeleteState = [&]() {
            DeleteStateSnapshot snapshot;
            const auto& session = editWorkspaceRuntime_.Session();
            snapshot.sessionActive = session.Active();
            snapshot.sessionHistory = session.History();
            snapshot.sessionHistoryIndex = session.CurrentHistoryIndex();
            snapshot.sessionRevision = session.Revision();
            snapshot.sessionSavedRevision = session.SavedRevision();
            snapshot.sessionNode = session.CurrentHistoryNodeId();
            snapshot.sessionStateVersion = session.CurrentHistoryStateVersion();
            snapshot.sessionDirty = session.HasUnsavedChanges();
            snapshot.workspaceMode = workspaceMode_;
            snapshot.editWorkspaceActive = editWorkspaceRuntime_.Active();
            snapshot.editTool = editActiveTool_;
            snapshot.dirty = dirty_;
            snapshot.autoSave = settings_.autoSaveEdits;
            snapshot.chromaMode = IsChromaMode();
            snapshot.chromaPending = HasPendingChromaAction();
            snapshot.chromaBusy = chromaBusy_;
            snapshot.chromaSessionChanged = chromaSessionChanged_;
            snapshot.ocrBusy = ocrBusy_;
            snapshot.ocrVisible = ocrOverlay_.IsVisible();
            snapshot.ocrSplitWorkspace = ocrOverlay_.UsesSplitWorkspace();
            snapshot.undoCount = undoStack_.size();
            snapshot.redoCount = redoStack_.size();
            snapshot.deletedUndoCount = deletedAssetUndoStack_.size();
            snapshot.backupCount = countUndoBackups();
            snapshot.recipePendingCount = recipeSave_.PendingCount();
            snapshot.recipeFailedCount = recipeSave_.FailedSaveCount();
            snapshot.recipeDrainPending = recipeSave_.HasDrainPostAction();
            snapshot.editSaveBusy = editWorkspaceRuntime_.SaveBusy();
            snapshot.editCommitBusy = editCommitCoordinator_.Active();
            snapshot.activeFileCommitCount = activeFileCommitCount_.load(std::memory_order_acquire);
            snapshot.deleteGeneration = deletePhotoGeneration_.load(std::memory_order_acquire);
            snapshot.deletedUndoGeneration = deletedAssetUndoGeneration_.load(std::memory_order_acquire);
            snapshot.deleteBusy = deletePhotoBusy_;
            snapshot.deletedUndoBusy = deletedAssetUndoBusy_;
            snapshot.currentIndex = currentIndex_;
            snapshot.currentSource = CurrentSourcePath();
            snapshot.displayedSourcePath = displayedSourceIdentityPath_;
            snapshot.displayedSourceIdentity = displayedSourceIdentity_;
            snapshot.displayIdentity = QueryFileIdentity(display);
            snapshot.rawIdentity = QueryFileIdentity(raw);
            return snapshot;
        };
        const auto sameHistory = [](const auto& left, const auto& right) {
            if (left.size() != right.size()) return false;
            for (std::size_t index = 0u; index < left.size(); ++index) {
                if (left[index].label != right[index].label ||
                    left[index].revision != right[index].revision ||
                    left[index].historyNodeId != right[index].historyNodeId) return false;
            }
            return true;
        };
        const auto sameIdentity = [](const FileIdentityRecord& left,
                                     const FileIdentityRecord& right) {
            return (!left.valid && !right.valid) || SameFileIdentity(left, right);
        };
        const auto sameDeleteState = [&](const DeleteStateSnapshot& before,
                                         const DeleteStateSnapshot& after) {
            return before.sessionActive == after.sessionActive &&
                sameHistory(before.sessionHistory, after.sessionHistory) &&
                before.sessionHistoryIndex == after.sessionHistoryIndex &&
                before.sessionRevision == after.sessionRevision &&
                before.sessionSavedRevision == after.sessionSavedRevision &&
                before.sessionNode == after.sessionNode &&
                before.sessionStateVersion == after.sessionStateVersion &&
                before.sessionDirty == after.sessionDirty &&
                before.workspaceMode == after.workspaceMode &&
                before.editWorkspaceActive == after.editWorkspaceActive &&
                before.editTool == after.editTool && before.dirty == after.dirty &&
                before.autoSave == after.autoSave && before.chromaMode == after.chromaMode &&
                before.chromaPending == after.chromaPending && before.chromaBusy == after.chromaBusy &&
                before.chromaSessionChanged == after.chromaSessionChanged &&
                before.ocrBusy == after.ocrBusy && before.ocrVisible == after.ocrVisible &&
                before.ocrSplitWorkspace == after.ocrSplitWorkspace &&
                before.undoCount == after.undoCount && before.redoCount == after.redoCount &&
                before.deletedUndoCount == after.deletedUndoCount &&
                before.backupCount == after.backupCount &&
                before.recipePendingCount == after.recipePendingCount &&
                before.recipeFailedCount == after.recipeFailedCount &&
                before.recipeDrainPending == after.recipeDrainPending &&
                before.editSaveBusy == after.editSaveBusy &&
                before.editCommitBusy == after.editCommitBusy &&
                before.activeFileCommitCount == after.activeFileCommitCount &&
                before.deleteGeneration == after.deleteGeneration &&
                before.deletedUndoGeneration == after.deletedUndoGeneration &&
                before.deleteBusy == after.deleteBusy &&
                before.deletedUndoBusy == after.deletedUndoBusy &&
                before.currentIndex == after.currentIndex &&
                before.currentSource == after.currentSource &&
                before.displayedSourcePath == after.displayedSourcePath &&
                sameIdentity(before.displayedSourceIdentity, after.displayedSourceIdentity) &&
                sameIdentity(before.displayIdentity, after.displayIdentity) &&
                sameIdentity(before.rawIdentity, after.rawIdentity);
        };
        const auto savedAutoSave = settings_.autoSaveEdits;
        const auto savedWorkspaceMode = workspaceMode_;
        const auto savedChromaSample = chromaSample_;
        const auto savedChromaPendingPreview = chromaPendingPreview_;
        const bool savedChromaBusy = chromaBusy_;
        const bool savedChromaSessionChanged = chromaSessionChanged_;
        const bool savedChromaSessionUsesDocument = chromaSessionUsesDocument_;
        const bool savedOcrBusy = ocrBusy_;
        const bool savedDirty = dirty_;
        const auto savedPendingThumbnailDeletePresentation = pendingThumbnailDeletePresentation_;
        for (int entry = 0; entry < 3; ++entry) {
            for (int dirtyState = 0; dirtyState < 2; ++dirtyState) {
                for (int autoSaveState = 0; autoSaveState < 2; ++autoSaveState) {
                    for (int modalState = 0; modalState < 4; ++modalState) {
                        const bool chromaPending = (modalState & 1) != 0;
                        const bool ocrActive = (modalState & 2) != 0;
                        photoAssets_ = full.assets;
                        settings_.autoSaveEdits = autoSaveState != 0;
                        dirty_ = dirtyState != 0;
                        workspaceMode_ = chromaPending ? WorkspaceMode::Chroma : WorkspaceMode::Normal;
                        chromaSample_ = chromaPending ? fasticc::ChromaKeySample{32u, 64u, 96u, true} :
                            fasticc::ChromaKeySample{};
                        chromaPendingPreview_ = chromaPending ? currentImage_ : nullptr;
                        chromaBusy_ = false;
                        chromaSessionChanged_ = chromaPending;
                        chromaSessionUsesDocument_ = false;
                        ocrBusy_ = ocrActive;
                        pendingThumbnailDeletePresentation_.reset();
                        const auto before = captureDeleteState();
                        const bool admitted = DeletePhotoAsset(display, false, entry == 2 ? 0 : -1,
                            CompareRole::Original, entry == 1, &rejectedExpectedIdentity);
                        const auto after = captureDeleteState();
                        const bool sourceIdentitiesUnchanged =
                            sameIdentity(originalDisplay, QueryFileIdentity(display)) &&
                            sameIdentity(originalRaw, QueryFileIdentity(raw)) &&
                            sameIdentity(before.displayIdentity, after.displayIdentity) &&
                            sameIdentity(before.rawIdentity, after.rawIdentity);
                        const bool unchanged = !admitted && sameDeleteState(before, after) &&
                            sourceIdentitiesUnchanged && !deletePhotoBusy_ &&
                            deletePhotoGeneration_.load(std::memory_order_acquire) == deleteGenerationBefore &&
                            deletedAssetUndoStack_.size() == deletedUndoCountBefore &&
                            recipeSave_.PendingCount() == recipePendingBefore;
                        const std::wstring label =
                            std::wstring(entry == 0 ? L"ordinary" : entry == 1 ? L"thumbnail" : L"Compare") +
                            L" delete rejects dirty=" + std::to_wstring(dirtyState) +
                            L" autoSave=" + std::to_wstring(autoSaveState) +
                            L" chromaPending=" + std::to_wstring(chromaPending ? 1 : 0) +
                            L" ocrActive=" + std::to_wstring(ocrActive ? 1 : 0) +
                            L" with explicit expected identity mismatch before any side effect";
                        if (!unchanged) ++failures;
                        fasticc::AppendDiagnosticLog(L"RAW_PAIR_SAFETY_TEST",
                            std::wstring(unchanged ? L"PASS " : L"FAIL ") + label);
                        settings_.autoSaveEdits = savedAutoSave;
                        dirty_ = savedDirty;
                        workspaceMode_ = savedWorkspaceMode;
                        chromaSample_ = savedChromaSample;
                        chromaPendingPreview_ = savedChromaPendingPreview;
                        chromaBusy_ = savedChromaBusy;
                        chromaSessionChanged_ = savedChromaSessionChanged;
                        chromaSessionUsesDocument_ = savedChromaSessionUsesDocument;
                        ocrBusy_ = savedOcrBusy;
                        pendingThumbnailDeletePresentation_ = savedPendingThumbnailDeletePresentation;
                    }
                }
            }
        }
        settings_.autoSaveEdits = savedAutoSave;
        dirty_ = savedDirty;
        workspaceMode_ = savedWorkspaceMode;
        chromaSample_ = savedChromaSample;
        chromaPendingPreview_ = savedChromaPendingPreview;
        chromaBusy_ = savedChromaBusy;
        chromaSessionChanged_ = savedChromaSessionChanged;
        chromaSessionUsesDocument_ = savedChromaSessionUsesDocument;
        ocrBusy_ = savedOcrBusy;
        pendingThumbnailDeletePresentation_ = savedPendingThumbnailDeletePresentation;
        photoAssets_ = full.assets;
        // A rename of this test-owned RAW invalidates the old scan. Neither
        // path selection nor the already captured preparation request may adopt
        // the new occupant at the old path.
        const auto movedRaw = (root / L"alias-original.ARW").wstring();
        const auto ownedRaw = QueryFileIdentity(raw);
        check(fasticc::FileCommitTransaction::PublishNew(raw, movedRaw, &ownedRaw).committed,
            L"self-owned RAW moved for snapshot replacement test");
        HANDLE foreign = CreateFileW(raw.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        const char bytes[] = "foreign RAW snapshot occupant";
        DWORD written = 0u;
        const bool created = foreign != INVALID_HANDLE_VALUE &&
            WriteFile(foreign, bytes, sizeof(bytes), &written, nullptr) && written == sizeof(bytes);
        if (foreign != INVALID_HANDLE_VALUE) CloseHandle(foreign);
        photoAssets_ = full.assets;
        check(created && PhotoAssetPaths(display).empty(), L"actual RAW replacement invalidates paired path snapshot");
        // The changed-version warning is a local authorization step. Exercise
        // both dialog outcomes without admitting DeletePhotoAsset, starting a
        // worker, or invoking the Shell adapter.
        if (created) {
            const auto displayedBeforeChangedCheck = displayedSourceIdentity_;
            std::vector<std::pair<std::wstring, FileIdentityRecord>> changedMembers;
            const auto changedPaths = PhotoAssetPaths(display, &changedMembers, true);
            check(changedPaths.size() == 2u && changedMembers.size() == 2u,
                L"manual changed-version path selection keeps the JPG/RAW pair for review");
            const auto unchangedMembers = changedMembers;
            bool sourceChangeConfirmed = false;
            gControlledFileSafetyChangedDeleteConsent = false;
            const auto sameIdentityForCheck = [](const FileIdentityRecord& left,
                                                 const FileIdentityRecord& right) {
                return (!left.valid && !right.valid) || SameFileIdentity(left, right);
            };
            const bool cancelledChangedDelete = ConfirmDeleteSourceVersions(
                display, -1, CompareRole::Original, changedMembers, sourceChangeConfirmed);
            const auto sameMembers = [](const auto& left, const auto& right) {
                if (left.size() != right.size()) return false;
                for (std::size_t index = 0u; index < left.size(); ++index) {
                    if (left[index].first != right[index].first ||
                        (!left[index].second.valid && right[index].second.valid) ||
                        (left[index].second.valid &&
                         !SameFileIdentity(left[index].second, right[index].second))) return false;
                }
                return true;
            };
            check(!cancelledChangedDelete && !sourceChangeConfirmed &&
                sameMembers(changedMembers, unchangedMembers) &&
                sameIdentityForCheck(displayedBeforeChangedCheck, displayedSourceIdentity_),
                L"changed RAW version warning cancel leaves local members and displayed identity unchanged");

            changedMembers = unchangedMembers;
            sourceChangeConfirmed = false;
            gControlledFileSafetyChangedDeleteConsent = true;
            const bool acceptedChangedDelete = ConfirmDeleteSourceVersions(
                display, -1, CompareRole::Original, changedMembers, sourceChangeConfirmed);
            const auto changedRaw = std::find_if(changedMembers.begin(), changedMembers.end(),
                [&](const auto& item) { return SamePath(item.first, raw); });
            check(acceptedChangedDelete && sourceChangeConfirmed &&
                changedRaw != changedMembers.end() && changedRaw->second.valid &&
                SameFileIdentity(changedRaw->second, QueryFileIdentity(raw)) &&
                sameIdentityForCheck(displayedBeforeChangedCheck, displayedSourceIdentity_),
                L"changed RAW version warning confirmation refreshes only local delete members");
            gControlledFileSafetyChangedDeleteConsent = false;
        }
        DeletedAssetUndoRecord preparation;
        check(!PrepareDeletedAssetUndoRecord(paths, display, false, preparation, &originalDisplay,
                nullptr, {}, &capturedMembers) && QueryFileIdentity(raw).fileSize == sizeof(bytes) &&
                QueryFileIdentity(movedRaw).valid,
            L"actual queued member preparation rejects RAW swap after path selection");
        InvalidateCachedPaths({raw});
        check(PhotoAssetPaths(display).empty(), L"watcher invalidation cannot reuse stale paired delete identity");
        fasticc::AppendDiagnosticLog(L"RAW_PAIR_SAFETY_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledEditorDetectionTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !displayedSourceIdentity_.valid) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"EDITOR_DETECTION_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto savedSettings = settings_;
        controlledEditorDetectionPostFailure_.store(false, std::memory_order_release);
        controlledEditorDetectionWorkerFailure_.store(false, std::memory_order_release);
        controlledEditorDetection_ = true;
        controlledInputCapture_ = true;
        wchar_t executable[32768]{};
        GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
        const auto detected = fasticc::DetectedEditors{executable, executable, executable};
        const auto begin = [&]() {
            settings_.staticImageEditorExecutable.clear();
            settings_.psdEditorExecutable.clear();
            settings_.rawEditorExecutable.clear();
            settings_.aiEditorExecutable.clear();
            settings_.editorAutoDetectionCompleted = false;
            editorAutoDetectionStarted_ = false;
            controlledInputActions_.clear();
            controlledEditorLaunchedExecutable_.clear();
            RequestExternalEditorLaunch(CurrentSourcePath());
            return editorDetectionActiveRequestId_.load(std::memory_order_acquire);
        };
        const std::uint64_t modalRequest = begin();
        settingsDialogOpen_ = true;
        auto* result = new EditorDetectionAsyncResult();
        result->requestId = modalRequest;
        result->detected = detected;
        HandleEditorsDetected(result);
        check(!pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(), L"modal defers original launch");
        const std::uint64_t staleTerminal = modalRequest == 1u ? 2u : modalRequest - 1u;
        HandleEditorDetectionTerminal(staleTerminal);
        check(deferredEditorDetection_.has_value() &&
            editorDetectionActiveRequestId_.load(std::memory_order_acquire) == modalRequest &&
            editorAutoDetectionStarted_ && editorDetectionFeedbackActive_ &&
            !pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(),
            L"old terminal preserves deferred current detection");
        settingsDialogOpen_ = false;
        ApplyDeferredEditorDetection();
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.size() == 1u &&
            controlledEditorLaunchedExecutable_ == executable, L"settings close consumes exact intent once");
        ApplyDeferredEditorDetection();
        check(controlledInputActions_.size() == 1u, L"deferred replay cannot launch twice");
        const std::uint64_t retainedModalRequest = begin();
        settingsDialogOpen_ = true;
        auto retainedModalResult = std::make_unique<EditorDetectionAsyncResult>();
        retainedModalResult->requestId = retainedModalRequest;
        retainedModalResult->detected = detected;
        const auto retainedModalPublication = editorDetectionMailbox_.PublishRetained(
            std::move(retainedModalResult), [](std::uintptr_t) { return false; });
        check(!retainedModalPublication.posted && retainedModalPublication.id != 0u,
            L"successful detector payload is retained when its first post fails");
        SendMessageW(hwnd_, kMessageEditorsDetectedTerminal,
            static_cast<WPARAM>(retainedModalRequest),
            static_cast<LPARAM>(retainedModalPublication.id));
        check(deferredEditorDetection_.has_value() &&
            editorDetectionActiveRequestId_.load(std::memory_order_acquire) == retainedModalRequest &&
            editorAutoDetectionStarted_ && editorDetectionFeedbackActive_ &&
            !pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(),
            L"nonzero terminal notification cannot retire retained deferred success");
        settingsDialogOpen_ = false;
        ApplyDeferredEditorDetection();
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.size() == 1u,
            L"retained deferred success still launches once");
        const std::uint64_t staleRequest = begin();
        auto* staleResult = new EditorDetectionAsyncResult();
        staleResult->requestId = staleRequest == 1u ? 2u : staleRequest - 1u;
        staleResult->detected = detected;
        HandleEditorsDetected(staleResult);
        check(editorAutoDetectionStarted_ && editorDetectionFeedbackActive_ &&
            !pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(),
            L"stale completion preserves newer detection intent");
        imageLoad_.AdvanceGeneration();
        imageLoad_.AdvanceGeneration();
        auto* staleCurrentResult = new EditorDetectionAsyncResult();
        staleCurrentResult->requestId = staleRequest;
        staleCurrentResult->detected = detected;
        HandleEditorsDetected(staleCurrentResult);
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(), L"ABA load generation retires old intent");
        const std::uint64_t contentRequest = begin();
        InvalidateSourceReplacementCommitAuthority(L"controlled-editor-content-change");
        auto* contentResult = new EditorDetectionAsyncResult();
        contentResult->requestId = contentRequest;
        contentResult->detected = detected;
        HandleEditorsDetected(contentResult);
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(), L"same-path content edit retires intent");
        const std::uint64_t failedPostRequest = begin();
        auto failedPost = std::make_unique<EditorDetectionAsyncResult>();
        failedPost->requestId = failedPostRequest;
        failedPost->failed = true;
        const auto publication = editorDetectionMailbox_.PublishRetained(
            std::move(failedPost), [](std::uintptr_t) { return false; });
        check(!publication.posted && publication.id != 0u, L"failed post retains exact detector completion");
        DrainEditorDetectionCompletions(false);
        check(!editorAutoDetectionStarted_ && !editorDetectionFeedbackActive_ &&
            pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty() &&
            !settings_.editorAutoDetectionCompleted,
            L"failed post retires launch intent without settings or process");
        controlledEditorDetectionPostFailure_.store(true, std::memory_order_release);
        controlledEditorDetectionWorkerFailure_.store(true, std::memory_order_release);
        const std::uint64_t workerFailureRequest = begin();
        bool retainedWorkerFailure = false;
        const ULONGLONG workerFailureDeadline = GetTickCount64() + 5000u;
        while (!retainedWorkerFailure && GetTickCount64() < workerFailureDeadline) {
            retainedWorkerFailure = editorDetectionMailbox_.PendingCount() != 0u ||
                editorDetectionTerminalFallbackRequest_.load(std::memory_order_acquire) == workerFailureRequest;
            if (!retainedWorkerFailure) Sleep(5u);
        }
        check(retainedWorkerFailure, L"real detector worker retains injected failed-post completion");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        ReapAuxiliaryThreads();
        check(editorDetectionActiveRequestId_.load(std::memory_order_acquire) == 0u &&
            !editorAutoDetectionStarted_ && !editorDetectionFeedbackActive_ &&
            editorDetectionMailbox_.PendingCount() == 0u && pendingExternalEditRequestPath_.empty() &&
            controlledInputActions_.empty() && !settings_.editorAutoDetectionCompleted,
            L"real worker failed-post retires busy, intent and settings without launch");
        controlledEditorDetectionPostFailure_.store(false, std::memory_order_release);
        controlledEditorDetectionWorkerFailure_.store(false, std::memory_order_release);
        const std::uint64_t selectedEditorRequest = begin();
        settings_.staticImageEditorExecutable = executable;
        auto* selectedEditorResult = new EditorDetectionAsyncResult();
        selectedEditorResult->requestId = selectedEditorRequest;
        HandleEditorsDetected(selectedEditorResult);
        check(controlledInputActions_.size() == 1u && settings_.staticImageEditorExecutable == executable,
            L"user-selected executable survives failed detection");
        auto* duplicateResult = new EditorDetectionAsyncResult();
        duplicateResult->requestId = selectedEditorRequest;
        duplicateResult->detected = detected;
        HandleEditorsDetected(duplicateResult);
        check(editorDetectionActiveRequestId_.load(std::memory_order_acquire) == 0u &&
            settings_.psdEditorExecutable.empty() && settings_.rawEditorExecutable.empty() &&
            settings_.aiEditorExecutable.empty() && controlledInputActions_.size() == 1u,
            L"duplicate completion cannot write settings or relaunch");
        DrainEditorDetectionCompletions(true);
        check(editorDetectionActiveRequestId_.load(std::memory_order_acquire) == 0u &&
            editorDetectionMailbox_.PendingCount() == 0u && !editorDetectionFeedbackActive_ &&
            pendingExternalEditRequestPath_.empty(), L"closing drain retires detector state once");
        settings_ = savedSettings;
        controlledEditorDetectionPostFailure_.store(false, std::memory_order_release);
        controlledEditorDetectionWorkerFailure_.store(false, std::memory_order_release);
        controlledEditorDetection_ = false;
        controlledInputCapture_ = false;
        controlledInputActions_.clear();
        fasticc::AppendDiagnosticLog(L"EDITOR_DETECTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledLongCommitShutdownTest() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_) return -1;
        wchar_t rootText[32768]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) return -1;
        const auto root = std::filesystem::path(rootText);
        const auto original = (root / L"slow-original.png").wstring();
        const auto stage = (root / L"slow-stage.png").wstring();
        std::wstring error;
        FileIdentityRecord originalIdentity{}, stagedIdentity{};
        if (!SaveImageToChosenPath(*currentImage_, original, GUID_ContainerFormatPng, {}, &error,
                wicFactory_, nullptr, {}, nullptr, -1, false, 0u, {}, &originalIdentity) ||
            FAILED(EncodeImageToFile(stage, GUID_ContainerFormatPng, *currentImage_, 95, {},
                wicFactory_, false, 0u, &stagedIdentity))) return -1;
        auxiliaryThreads_.emplace_back([this, original, stage, originalIdentity, stagedIdentity] {
            std::wstring failure;
            FileIdentityRecord committed{};
            const bool ok = ReplaceOriginalFile(original, stage, false, &failure,
                &originalIdentity, &committed, &stagedIdentity);
            fasticc::AppendDiagnosticLog(L"FILE_SAFETY_SHUTDOWN", L"COMPLETE committed=" +
                std::to_wstring(ok ? 1 : 0) + L" identity=" + std::to_wstring(committed.fileIndex) +
                L" active=" + std::to_wstring(activeFileCommitCount_.load()) + L" error=" + failure);
        });
        fasticc::AppendDiagnosticLog(L"FILE_SAFETY_SHUTDOWN", L"START production ReplaceOriginalFile worker");
        return 0;
    }

    int RunControlledPostActionIdentityTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_ ||
            CurrentSourcePath().empty() || editWorkspaceRuntime_.Session().Active()) return -1;
        struct DialogCapture {
            bool previous = gControlledFileSafetyDialogCapture;
            DialogCapture() { gControlledFileSafetyDialogCapture = true; }
            ~DialogCapture() { gControlledFileSafetyDialogCapture = previous; }
        } capture;
        const auto source = CurrentSourcePath();
        wchar_t rootText[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText, static_cast<DWORD>(std::size(rootText)));
        if (std::filesystem::path(source).parent_path().lexically_normal() !=
            std::filesystem::path(rootText).lexically_normal()) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"POST_ACTION_IDENTITY_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto companion = (std::filesystem::path(rootText) / L"post-companion.png").wstring();
        const auto output = (std::filesystem::path(rootText) / L"post-copy.png").wstring();
        FileIdentityRecord copyIdentity{};
        check(SaveImageToChosenPath(*currentImage_, companion, GUID_ContainerFormatPng, {}) &&
            SaveImageToChosenPath(*currentImage_, output, GUID_ContainerFormatPng, {},
                nullptr, nullptr, nullptr, {}, nullptr, -1, false, 0u, {}, &copyIdentity),
            L"real source companion and copy fixtures publish through production encoder");
        const auto initialSource = QueryFileIdentity(source);
        const auto initialCompanion = QueryFileIdentity(companion);
        auto action = MakePostCommitAction(fasticc::EditCommitPostActionKind::DeleteSource, source);
        action.deleteSourceMembers = {{source, initialSource}, {companion, initialCompanion}};
        fasticc::SourceRevisionToken token{source, initialSource, 17u, 19u};
        unsigned int callbacks = 0u;
        std::vector<std::pair<std::wstring, FileIdentityRecord>> observed;
        const std::function<void(const std::vector<std::pair<std::wstring, FileIdentityRecord>>&)>
            simulate = [&](const auto& members) { ++callbacks; observed = members; };
        const auto run = [&](const auto& requested, const auto& sourceToken,
                             const std::wstring& committedPath, const FileIdentityRecord* identity) {
            const auto authority = postCommitActionAuthority_.Begin();
            pendingThumbnailDeletePresentation_ = ThumbnailDeletePresentation{
                source, std::filesystem::path(source).parent_path().wstring(), {}, 0u, authority};
            ExecutePostCommitActionIfCurrent(requested, authority, sourceToken,
                sourceToken.submissionGeneration, sourceToken.sessionRevision, source, committedPath, identity, simulate);
        };
        run(action, token, output, &copyIdentity);
        check(callbacks == 1u && observed.size() == 2u && SamePath(observed.front().first, source) &&
            SameFileIdentity(observed.front().second, initialSource) &&
            SameFileIdentity(observed.back().second, initialCompanion) && !pendingThumbnailDeletePresentation_,
            L"production copy continuation sends captured source pair to explicit local simulation, never output");
        FileIdentityRecord committedSource{};
        check(SaveImageOverPath(*currentImage_, source, false, nullptr, nullptr, nullptr, {},
                &initialSource, {}, &committedSource), L"trusted in-place transaction returns committed primary identity");
        run(action, token, source, &committedSource);
        check(callbacks == 2u && observed.size() == 2u &&
            SameFileIdentity(observed.front().second, committedSource) &&
            SameFileIdentity(observed.back().second, initialCompanion),
            L"production in-place continuation transfers only trusted primary identity and retains companion version");
        run(action, token, output, &copyIdentity);
        check(callbacks == 2u && !pendingThumbnailDeletePresentation_,
            L"copy continuation refuses replaced source and retires exact presentation");
        auto malformed = action;
        malformed.deleteSourceMembers.clear();
        run(malformed, token, source, &committedSource);
        check(callbacks == 2u && !pendingThumbnailDeletePresentation_, L"empty captured source set refuses simulation");
        auto staleView = action;
        ++staleView.sourceViewGeneration;
        run(staleView, token, source, &committedSource);
        check(callbacks == 2u && !postCommitActionAuthority_.Active(), L"stale view generation cannot execute continuation");
        FileIdentityRecord changedCompanion{};
        check(SaveImageOverPath(*currentImage_, companion, false, nullptr, nullptr, nullptr, {},
                &initialCompanion, {}, &changedCompanion), L"owned companion replacement fixture");
        run(action, token, source, &committedSource);
        check(callbacks == 2u && !pendingThumbnailDeletePresentation_, L"changed companion refuses entire captured set");
        const auto oldAuthority = postCommitActionAuthority_.Begin();
        const auto newAuthority = postCommitActionAuthority_.Begin();
        pendingThumbnailDeletePresentation_ = ThumbnailDeletePresentation{source, {}, {}, 0u, newAuthority};
        ExecutePostCommitActionIfCurrent(action, oldAuthority, token, 19u, 17u, source, source, &committedSource, simulate);
        check(callbacks == 2u && postCommitActionAuthority_.Matches(newAuthority) &&
            pendingThumbnailDeletePresentation_ && pendingThumbnailDeletePresentation_->authority == newAuthority,
            L"old completion preserves newer request and presentation authority");
        RetirePostCommitActionAuthority(newAuthority);

        fasticc::EditRecipe liveRecipe;
        liveRecipe.revision = 2319u;
        editWorkspaceRuntime_.ReplaceRecipe(liveRecipe);
        dirty_ = true;
        const auto submission = recipeSave_.BeginSubmission(source, liveRecipe.revision);
        auto result = std::make_unique<RecipeSaveAsyncResult>();
        result->sourcePath = source;
        result->sourceFileIdentity = committedSource;
        result->sourceToken = {source, committedSource, liveRecipe.revision, submission.generation};
        result->generation = submission.generation;
        result->recipeRevision = liveRecipe.revision;
        result->latestGenerationToken = submission.token;
        result->recipeSource = currentImage_;
        result->undoPreview = currentImage_;
        result->rendered = currentImage_;
        result->overwriteRequested = true;
        result->saveSettings = settings_;
        result->notifyUser = false;
        action = MakePostCommitAction(fasticc::EditCommitPostActionKind::DeleteSource, source);
        action.deleteSourceMembers = {{source, committedSource}, {companion, changedCompanion}};
        const auto authority = postCommitActionAuthority_.Begin();
        check(recipeSave_.EnqueueLatest(std::move(result),
                [](const auto& left, const auto& right) { return SamePath(left, right); }) &&
            recipeSave_.AttachPostActionToLatest(source, liveRecipe.revision, action, authority),
            L"legacy result continuation registers with existing save owner");
        auto rendering = recipeSave_.WaitTakeNext();
        std::wstring inPlaceOutput;
        const bool saved = rendering && SaveRenderedRecipeResult(*rendering, inPlaceOutput, wicFactory_);
        check(saved && SamePath(inPlaceOutput, source), L"legacy real in-place save reports logical source output");
        if (rendering) {
            rendering->outputPath = inPlaceOutput;
            rendering->diskSaveAttempted = true;
            rendering->diskSaved = saved;
            const auto finalIdentity = rendering->committedIdentity;
            const auto generationBeforeReload = imageLoad_.CurrentGeneration();
            HandleRecipeSaveReadyResult(rendering.release(), true, simulate);
            check(saved && callbacks == 3u && imageLoad_.CurrentGeneration() == generationBeforeReload + 1u &&
                observed.size() == 2u && SameFileIdentity(observed.front().second, finalIdentity) &&
                SameFileIdentity(observed.back().second, changedCompanion) &&
                !postCommitActionAuthority_.Active() && recipeSave_.PendingCount() == 0u,
                L"legacy real completion survives only its own reload and executes exact committed source pair");
        }
        check(fasticc::OperationGate::NativeRecycleAvailable() && QueryFileIdentity(source).valid &&
            QueryFileIdentity(companion).valid && QueryFileIdentity(output).valid,
            L"all local simulations preserve files while production native recycle remains capability-enabled");
        fasticc::AppendDiagnosticLog(L"POST_ACTION_IDENTITY_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledQuickCropCopyAfterRefusalTest() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_ ||
            workspaceMode_ != WorkspaceMode::Normal) return -1;
        const std::wstring sourcePath = CurrentSourcePath();
        const auto sourceImage = currentImage_;
        int failures = 0;
        const auto check = [&](bool value, const wchar_t* name) {
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(L"FILE_SAFETY_TEST", std::wstring(value ? L"PASS " : L"FAIL ") + name);
        };
        const auto takeHeldEditSave = [&](std::unique_ptr<RecipeSaveAsyncResult>& completion) {
            const ULONGLONG deadline = GetTickCount64() + 15000u;
            while (!completion && GetTickCount64() < deadline) {
                if (controlledRestoreSaveResult_) completion = std::move(controlledRestoreSaveResult_);
                else completion = recipeSaveMailbox_.TakeOldest();
                if (!completion) Sleep(5u);
            }
            controlledRestoreCaptureSave_ = false;
            return static_cast<bool>(completion);
        };
        // Exercise the actual Quick Crop -> refused replacement -> explicit
        // Save Copy path against a project-owned JPEG. The existing transaction
        // test hook simulates an owner that cannot be assigned to the stage.
        {
            wchar_t rootText[32768]{};
            const DWORD rootLength = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
                static_cast<DWORD>(std::size(rootText)));
            const bool isolated = rootLength && rootLength < std::size(rootText) &&
                std::filesystem::path(sourcePath).parent_path().lexically_normal() ==
                    std::filesystem::path(rootText).lexically_normal();
            check(isolated, L"Quick Crop owner-refusal test uses the controlled root");
            if (isolated) {
                const auto fixture = (std::filesystem::path(rootText) / L"quick-crop-owner.jpg").wstring();
                std::wstring fixtureError;
                const bool created = SaveImageToChosenPath(*sourceImage, fixture, GUID_ContainerFormatJpeg,
                    {}, &fixtureError, wicFactory_);
                std::shared_ptr<DecodedImage> fixtureImage;
                const bool decoded = created && SUCCEEDED(DecodePath(wicFactory_, fixture, L"", fixtureImage,
                    0u, false, false)) && fixtureImage;
                check(decoded, L"Quick Crop owner-refusal JPEG fixture is encoded and decoded");
                if (decoded) {
                    OpenResolvedPath(fixture, {}, fixtureImage, {fixture});
                    const auto originalIdentity = QueryFileIdentity(fixture);
                    std::vector<BYTE> originalBytes;
                    const bool originalRead = ReadImageFileBytes(fixture, originalBytes);
                    const auto previousWritePrompt = controlledSaveWritePrompt_;
                    const auto previousCopyPrompt = controlledSaveCopyOptionsPrompt_;
                    const bool previousOverwrite = settings_.overwriteOriginal;
                    const bool previousCapture = gControlledFileSafetyDialogCapture;
                    wchar_t previousOwnerFlag[8]{};
                    const DWORD previousOwnerLength = GetEnvironmentVariableW(
                        L"QIEWER_TEST_UNASSIGNABLE_SOURCE_OWNER", previousOwnerFlag,
                        static_cast<DWORD>(std::size(previousOwnerFlag)));
                    settings_.overwriteOriginal = false;
                    gControlledFileSafetyDialogCapture = true;
                    int writePrompts = 0;
                    int copyPrompts = 0;
                    bool copySawHistory = false;
                    std::uint64_t croppedRevision = 0;
                    std::size_t croppedHistory = 0;
                    fasticc::EditSessionState croppedState{};
                    controlledSaveWritePrompt_ = [&](int& pressed, BOOL& remember) {
                        pressed = ++writePrompts == 1 ? kSavePromptOverwrite : kSavePromptCopy;
                        remember = FALSE;
                        return S_OK;
                    };
                    controlledSaveCopyOptionsPrompt_ = [&](const fasticc::SaveCopyDialogInput& input,
                        fasticc::SaveCopyDialogResult& output) {
                        ++copyPrompts;
                        copySawHistory = input.previewBaseName == L"quick-crop-owner_crop" &&
                            editWorkspaceRuntime_.Session().Revision() == croppedRevision &&
                            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == croppedHistory &&
                            PersistentEquivalent(editWorkspaceRuntime_.Session().State(), croppedState);
                        output.accepted = true;
                        output.format = fasticc::SaveFormat::Jpeg;
                        output.colorSpace = fasticc::SaveCopyColorSpace::Rgb;
                        output.customBaseName = L"quick-crop-owner-copy";
                        return true;
                    };
                    EnterQuickCrop();
                    const bool entered = editWorkspaceRuntime_.Active() && QuickCropModeHintVisible() && currentImage_;
                    check(entered, L"owner-refusal test enters actual Quick Crop");
                    if (entered) {
                        const float width = static_cast<float>(currentImage_->width);
                        const float height = static_cast<float>(currentImage_->height);
                        cropRectImage_ = D2D1::RectF(width * 0.1f, height * 0.1f, width * 0.9f, height * 0.9f);
                        cropHasSelection_ = width >= 4.0f && height >= 4.0f;
                        cropRotationDegrees_ = 0.0f;
                        controlledRestoreSaveResult_.reset();
                        controlledRestoreCaptureSave_ = true;
                        const bool inject = SetEnvironmentVariableW(
                            L"QIEWER_TEST_UNASSIGNABLE_SOURCE_OWNER", L"1") != FALSE;
                        check(inject, L"owner-refusal test enables existing transaction fault hook");
                        const bool confirmed = inject && cropHasSelection_ && ConfirmEditorCrop();
                        croppedRevision = editWorkspaceRuntime_.Session().Revision();
                        croppedHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
                        croppedState = editWorkspaceRuntime_.Session().State();
                        std::unique_ptr<RecipeSaveAsyncResult> refused;
                        const bool gotRefusal = confirmed && takeHeldEditSave(refused);
                        SetEnvironmentVariableW(L"QIEWER_TEST_UNASSIGNABLE_SOURCE_OWNER",
                            previousOwnerLength && previousOwnerLength < std::size(previousOwnerFlag)
                                ? previousOwnerFlag : nullptr);
                        check(gotRefusal && refused && !refused->diskSaved && refused->replacementMetadataRejected &&
                            refused->error.find(L"stage-metadata") != std::wstring::npos,
                            L"actual Quick Crop replacement rejects mismatched owner before source move");
                        if (refused) {
                            HandleRecipeSaveReady(refused.release());
                            check(writePrompts == 2 && copyPrompts == 1 && copySawHistory &&
                                FullEditorVisible(), L"refusal offers explicit copy and preserves the live crop history");
                            // A message pumped by the UI handler may already
                            // have settled the follow-up copy.
                            if (editWorkspaceRuntime_.SaveBusy()) {
                                std::unique_ptr<RecipeSaveAsyncResult> copied;
                                controlledRestoreCaptureSave_ = true;
                                if (takeHeldEditSave(copied)) HandleRecipeSaveReady(copied.release());
                            }
                            const auto expectedCopy =
                                (std::filesystem::path(rootText) / L"quick-crop-owner-copy.jpg").wstring();
                            std::shared_ptr<DecodedImage> copyImage;
                            std::vector<BYTE> afterBytes;
                            check(!editWorkspaceRuntime_.SaveBusy() &&
                                SUCCEEDED(DecodePath(wicFactory_, expectedCopy, L"", copyImage, 0u, false, false)) &&
                                copyImage && copyImage->width < fixtureImage->width && copyImage->height < fixtureImage->height &&
                                SameFileIdentity(originalIdentity, QueryFileIdentity(fixture)) && originalRead &&
                                ReadImageFileBytes(fixture, afterBytes) && afterBytes == originalBytes,
                                L"copy publishes a new file and leaves original identity and bytes unchanged");
                            check(editWorkspaceRuntime_.Active() && FullEditorVisible() &&
                                editWorkspaceRuntime_.Session().Revision() == croppedRevision &&
                                editWorkspaceRuntime_.Session().CurrentHistoryIndex() == croppedHistory &&
                                editWorkspaceRuntime_.Session().CanUndo() &&
                                PersistentEquivalent(editWorkspaceRuntime_.Session().State(), croppedState),
                                L"copy completion keeps the crop and Undo history in the editor");
                        }
                    }
                    controlledRestoreCaptureSave_ = false;
                    controlledSaveWritePrompt_ = previousWritePrompt;
                    controlledSaveCopyOptionsPrompt_ = previousCopyPrompt;
                    settings_.overwriteOriginal = previousOverwrite;
                    gControlledFileSafetyDialogCapture = previousCapture;
                    if (editWorkspaceRuntime_.Active() && !editWorkspaceRuntime_.SaveBusy()) LeaveEditWorkspaceNow();
                    OpenResolvedPath(sourcePath, {}, sourceImage);
                }
            }
        }

        return failures;
    }

    int RunControlledFileSafetyTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_ ||
            workspaceMode_ != WorkspaceMode::Normal) return -1;
        struct DialogCapture {
            DialogCapture() { gControlledFileSafetyDialogCapture = true; }
            ~DialogCapture() { gControlledFileSafetyDialogCapture = false; }
        } capture;
        wchar_t rootText[32768]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) return -1;
        const auto root = std::filesystem::path(rootText) / L"file-safety";
        std::filesystem::create_directories(root);
        int failures = 0;
        const auto check = [&](bool value, const wchar_t* name) {
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(L"FILE_SAFETY_TEST", std::wstring(value ? L"PASS " : L"FAIL ") + name);
        };
        const std::wstring quickCropBrowsePath = CurrentSourcePath();
        const auto quickCropBrowseImage = currentImage_;
        EnsureCompressionControls();
        wchar_t compressionSaveText[32]{};
        wchar_t compressionCopyText[32]{};
        wchar_t compressionCancelText[32]{};
        if (compressionSaveButton_) GetWindowTextW(compressionSaveButton_, compressionSaveText,
            static_cast<int>(std::size(compressionSaveText)));
        if (compressionCopyButton_) GetWindowTextW(compressionCopyButton_, compressionCopyText,
            static_cast<int>(std::size(compressionCopyText)));
        if (compressionCancelButton_) GetWindowTextW(compressionCancelButton_, compressionCancelText,
            static_cast<int>(std::size(compressionCancelText)));
        check(std::wstring(compressionSaveText) == L"保存新文件" &&
            std::wstring(compressionCopyText) == L"创建副本" &&
            std::wstring(compressionCancelText) == L"取消" &&
            GetDlgCtrlID(compressionSaveButton_) == static_cast<int>(kButtonCompressionSave) &&
            GetDlgCtrlID(compressionCopyButton_) == static_cast<int>(kButtonCompressionCopy) &&
            GetDlgCtrlID(compressionCancelButton_) == static_cast<int>(kButtonCompressionCancel),
            L"compression comparison exposes distinct Save, Create Copy and Cancel commands");
        const auto sentinel = [](const std::wstring& path) {
            HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE) return false;
            const char bytes[] = "third-party-sentinel";
            DWORD written = 0u;
            const bool ok = WriteFile(handle, bytes, sizeof(bytes), &written, nullptr) && written == sizeof(bytes);
            CloseHandle(handle);
            return ok;
        };
        const auto intact = [](const std::wstring& path) {
            HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE) return false;
            char bytes[64]{};
            DWORD read = 0u;
            const bool ok = ReadFile(handle, bytes, sizeof(bytes), &read, nullptr) &&
                read == sizeof("third-party-sentinel") && std::memcmp(bytes, "third-party-sentinel", read) == 0;
            CloseHandle(handle);
            return ok;
        };
        const auto source = currentImage_;
        const auto realJpeg = (root.parent_path() / L"fruits.jpg").wstring();
        const auto rotationJpeg = (root / L"rotation.jpg").wstring();
        const auto realJpegIdentity = QueryFileIdentity(realJpeg);
        const auto rotationCopy = fasticc::FileCommitTransaction::RestoreCheckpointNew(
            realJpeg, rotationJpeg, realJpegIdentity);
        check(rotationCopy.committed, L"real JPEG rotation fixture uses protected copy");
        if (rotationCopy.committed) {
            FileIdentityRecord publishedRotationIdentity{};
            std::wstring rotationCommitError;
            const auto rotationOutcome = TryStageAndCommitLosslessJpegRotation(
                realJpeg, rotationJpeg, true, *source, 1, false, wicFactory_,
                &rotationCopy.committedIdentity, []() { return false; },
                []() { return true; }, &publishedRotationIdentity, &rotationCommitError);
            check(rotationOutcome == LosslessJpegStageResult::Committed &&
                publishedRotationIdentity.valid &&
                VerifySavedImageFile(rotationJpeg, source->height, source->width, false,
                    &GUID_ContainerFormatJpeg, wicFactory_, true),
                L"worker JPEG rotation stages and publishes through a verified file transaction");
        }
        std::wstring error;
        const auto collision = (root / L"encode-collision.png").wstring();
        check(sentinel(collision), L"encoding collision fixture");
        FileIdentityRecord collisionStage{};
        check(FAILED(EncodeImageToFile(collision, GUID_ContainerFormatPng, *source, 95, {},
            wicFactory_, false, 0u, &collisionStage)) && !collisionStage.valid && intact(collision),
            L"creator refuses existing staging object without truncation");
        const auto target = (root / L"target.png").wstring();
        check(sentinel(target), L"publish target sentinel fixture");
        const auto targetIdentity = QueryFileIdentity(target);
        std::wstring replacedStage;
        controlledPreparedFileHook_ = [&](const std::wstring& path) {
            const auto owned = QueryFileIdentity(path);
            check(fasticc::FileCommitTransaction::DeleteOwnedFile(path, owned) && sentinel(path),
                L"swap validated staging before actual wrapper publication");
            replacedStage = path;
        };
        check(!SaveImageToChosenPath(*source, target, GUID_ContainerFormatPng, {}, &error,
            wicFactory_, nullptr, {}, &targetIdentity) && intact(target) && intact(replacedStage),
            L"save chosen rejects staged swap and preserves both sentinels");
        controlledPreparedFileHook_ = {};
        if (!replacedStage.empty()) fasticc::FileCommitTransaction::DeleteOwnedFile(replacedStage, QueryFileIdentity(replacedStage));
        const auto nativeSource = (root / L"native-source.png").wstring();
        const auto nativeStage = (root / L"native-stage.png").wstring();
        check(SaveImageToChosenPath(*source, nativeSource, GUID_ContainerFormatPng, {}, &error, wicFactory_),
            L"native PNG source created through production encoder");
        FileIdentityRecord nativeIdentity{};
        check(SUCCEEDED(RunIsolatedPngReencode(nativeSource, nativeStage, {}, &nativeIdentity)) &&
            SameFileIdentity(nativeIdentity, QueryFileIdentity(nativeStage)),
            L"isolated PNG result carries actual creator version through inherited mapping");
        const auto nativeFinal = (root / L"native-final.png").wstring();
        check(fasticc::FileCommitTransaction::PublishNew(nativeStage, nativeFinal, &nativeIdentity).committed,
            L"native PNG transported creator identity publishes exact prepared object");
        const auto compressionSourceIdentity = QueryFileIdentity(nativeSource);
        const auto compressionStage = (root / L"compression-stage.png").wstring();
        FileIdentityRecord compressionIdentity{};
        check(SUCCEEDED(EncodeImageToFile(compressionStage, GUID_ContainerFormatPng, *source, 95, {},
                wicFactory_, false, 0u, &compressionIdentity)), L"compression creator fixture");
        check(fasticc::FileCommitTransaction::DeleteOwnedFile(compressionStage, compressionIdentity) && sentinel(compressionStage),
            L"compression stage swap fixture");
        compression_.sourcePath = nativeSource;
        compression_.finalPath = nativeSource;
        compression_.temporaryPath = compressionStage;
        compression_.sourceIdentity = compressionSourceIdentity;
        compression_.stagedIdentity = compressionIdentity;
        SetWorkspaceMode(WorkspaceMode::CompressionCompare);
        ConfirmCompression();
        check(intact(compressionStage) && SameFileIdentity(compressionSourceIdentity, QueryFileIdentity(nativeSource)),
            L"real ConfirmCompression refuses foreign staged object without touching source");
        compression_.Clear();
        SetWorkspaceMode(WorkspaceMode::Normal);
        const auto replacementStage = (root / L"compression-replacement-stage.jpg").wstring();
        const auto replacementFinal = (root / L"compression-replacement-final.jpg").wstring();
        FileIdentityRecord replacementStageIdentity{};
        const HRESULT replacementEncodeHr = EncodeImageToFile(
            replacementStage, GUID_ContainerFormatJpeg, *source, 92, {},
            wicFactory_, false, 0u, &replacementStageIdentity);
        check(SUCCEEDED(replacementEncodeHr) && replacementStageIdentity.valid,
            L"compression replacement creates a creator-bound JPEG stage from the native PNG source");
        const auto replacementSourceIdentity = QueryFileIdentity(nativeSource);
        const bool originalReplaceSourceAfterFormatChange = settings_.replaceSourceAfterFormatChange;
        settings_.replaceSourceAfterFormatChange = false;
        const auto savedCompressionFiles = files_;
        const auto savedCompressionIndex = currentIndex_;
        const auto savedCompressionMode = workspaceMode_;
        if (SUCCEEDED(replacementEncodeHr) && replacementStageIdentity.valid &&
            replacementSourceIdentity.valid) {
            files_ = {nativeSource};
            currentIndex_ = 0u;
            compression_.sourcePath = nativeSource;
            compression_.finalPath = replacementFinal;
            compression_.temporaryPath = replacementStage;
            compression_.sourceIdentity = replacementSourceIdentity;
            compression_.stagedIdentity = replacementStageIdentity;
            workspaceMode_ = WorkspaceMode::CompressionCompare;
            ConfirmCompression();
            const auto replacementFinalIdentity = QueryFileIdentity(replacementFinal);
            const auto replacementSourceAfter = QueryFileIdentity(nativeSource);
            const auto replacementSnapshot = std::find_if(
                undoStack_.rbegin(), undoStack_.rend(), [&](const EditSnapshot& item) {
                    return SamePath(item.originalPath, nativeSource) &&
                        SamePath(item.replacementPath, replacementFinal);
                });
            check(replacementFinalIdentity.valid &&
                VerifySavedImageFile(replacementFinal, source->width, source->height, false,
                    &GUID_ContainerFormatJpeg, wicFactory_) &&
                GetFileAttributesW(replacementStage.c_str()) == INVALID_FILE_ATTRIBUTES &&
                SameFileIdentity(replacementSourceIdentity, replacementSourceAfter),
                L"different-format ConfirmCompression publishes the JPEG and preserves the PNG source identity");
            check(replacementSnapshot != undoStack_.rend() &&
                replacementSnapshot->backupPath.empty() &&
                SamePath(replacementSnapshot->replacementPath, replacementFinal) &&
                replacementSnapshot->removeReplacementOnUndo &&
                !replacementSnapshot->originalRemovedByCommit &&
                replacementSnapshot->committedIdentity.valid,
                L"different-format ConfirmCompression retains replacement-only Undo without a source checkpoint");
            HANDLE heldReplacement = CreateFileW(replacementFinal.c_str(), GENERIC_READ,
                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            check(heldReplacement != INVALID_HANDLE_VALUE, L"owned output lock fixture for replacement-only Undo");
            UndoLastEdit();
            check(QueryFileIdentity(replacementFinal).valid &&
                std::any_of(undoStack_.begin(), undoStack_.end(), [&](const EditSnapshot& item) {
                    return SamePath(item.replacementPath, replacementFinal) && item.removeReplacementOnUndo;
                }) && SameFileIdentity(replacementSourceIdentity, QueryFileIdentity(nativeSource)),
                L"busy generated output retains exact Undo ownership and both original files for retry");
            if (heldReplacement != INVALID_HANDLE_VALUE) CloseHandle(heldReplacement);
            const auto retryDeadline = GetTickCount64() + 10000u;
            while (QueryFileIdentity(replacementFinal).valid && GetTickCount64() < retryDeadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message); DispatchMessageW(&message);
                }
                UndoLastEdit();
                Sleep(5u);
            }
            check(!QueryFileIdentity(replacementFinal).valid &&
                SameFileIdentity(replacementSourceIdentity, QueryFileIdentity(nativeSource)),
                L"real replacement-only Undo removes generated JPEG and preserves retained PNG identity");
        } else {
            compression_.Clear();
        }
        const auto copyStage = (root / L"compression-copy-stage.jpg").wstring();
        FileIdentityRecord copyStageIdentity{};
        const HRESULT copyEncodeHr = EncodeImageToFile(
            copyStage, GUID_ContainerFormatJpeg, *source, 92, {},
            wicFactory_, false, 0u, &copyStageIdentity);
        const std::wstring copyFinal = CompressionCopyFinalPath(nativeSource, replacementFinal);
        const FileIdentityRecord copySourceIdentity = QueryFileIdentity(nativeSource);
        const auto savedCopyUndoStack = undoStack_;
        const auto savedCopyFiles = files_;
        const auto savedCopyIndex = currentIndex_;
        const auto savedCopyMode = workspaceMode_;
        settings_.replaceSourceAfterFormatChange = true;
        undoStack_.clear();
        if (SUCCEEDED(copyEncodeHr) && copyStageIdentity.valid && !copyFinal.empty() && copySourceIdentity.valid) {
            files_ = {nativeSource};
            currentIndex_ = 0u;
            compression_.sourcePath = nativeSource;
            compression_.finalPath = replacementFinal;
            compression_.temporaryPath = copyStage;
            compression_.sourceIdentity = copySourceIdentity;
            compression_.stagedIdentity = copyStageIdentity;
            workspaceMode_ = WorkspaceMode::CompressionCompare;
            CreateCompressionCopy();
            const auto copyIdentity = QueryFileIdentity(copyFinal);
            check(copyIdentity.valid &&
                VerifySavedImageFile(copyFinal, source->width, source->height, false,
                    &GUID_ContainerFormatJpeg, wicFactory_) &&
                GetFileAttributesW(copyStage.c_str()) == INVALID_FILE_ATTRIBUTES &&
                SameFileIdentity(copySourceIdentity, QueryFileIdentity(nativeSource)),
                L"Create Copy publishes a correctly extended JPEG and preserves the PNG source even when replacement is enabled");
            const bool copyHasUndoOwner = std::any_of(undoStack_.begin(), undoStack_.end(), [&](const EditSnapshot& item) {
                return SamePath(item.replacementPath, copyFinal);
            });
            check(undoStack_.empty() && !copyHasUndoOwner,
                L"Create Copy does not install destructive source-replacement Undo ownership");
            if (!editWorkspaceRuntime_.Session().Active() && deletedAssetUndoStack_.empty()) UndoLastEdit();
            check(QueryFileIdentity(copyFinal).valid &&
                SameFileIdentity(copySourceIdentity, QueryFileIdentity(nativeSource)),
                L"ordinary Undo cannot remove a published Create Copy output");
        } else {
            check(false, L"Create Copy prepares a creator-bound JPEG stage");
        }
        undoStack_ = savedCopyUndoStack;
        files_ = savedCopyFiles;
        currentIndex_ = savedCopyIndex;
        workspaceMode_ = savedCopyMode;
        settings_.replaceSourceAfterFormatChange = originalReplaceSourceAfterFormatChange;
        files_ = savedCompressionFiles;
        currentIndex_ = savedCompressionIndex;
        workspaceMode_ = savedCompressionMode;
        const auto recipeSourceJpeg = (root / L"recipe-alpha-source.jpg").wstring();
        check(SaveImageToChosenPath(*source, recipeSourceJpeg, GUID_ContainerFormatJpeg, {}, &error,
            wicFactory_), L"recipe conversion creates a real JPEG source fixture");
        const auto recipeSourceIdentity = QueryFileIdentity(recipeSourceJpeg);
        const auto alphaRendered = std::make_shared<DecodedImage>(*source);
        alphaRendered->width = 2u;
        alphaRendered->height = 2u;
        alphaRendered->sourceWidth = 2u;
        alphaRendered->sourceHeight = 2u;
        alphaRendered->outputWidth = 0u;
        alphaRendered->outputHeight = 0u;
        alphaRendered->animationSrgbFrames.clear();
        alphaRendered->animationDisplayFrames.clear();
        alphaRendered->animationDelaysMs.clear();
        alphaRendered->srgbPixels = {
            255u, 0u, 0u, 128u, 0u, 255u, 0u, 255u,
            0u, 0u, 255u, 255u, 255u, 255u, 255u, 255u};
        alphaRendered->displayPixels = alphaRendered->srgbPixels;

        // U4: drive the real save entry through the controlled prompt seam.
        // The JPEG fixture contains alpha in the edited result, so an injected
        // overwrite ID is deliberately unsafe and must still cancel before any
        // worker or output is created.
        const std::wstring promptOriginalPath = CurrentSourcePath();
        const auto promptOriginalImage = currentImage_;
        const bool promptOriginalDirty = dirty_;
        const bool promptOriginalSession = editWorkspaceRuntime_.Session().Active();
        const bool promptOriginalOverwrite = settings_.overwriteOriginal;
        const bool promptOriginalInputCapture = controlledInputCapture_;
        const auto promptOriginalCallback = controlledSaveWritePrompt_;
        check(!promptOriginalDirty && !promptOriginalSession && !promptOriginalPath.empty(),
            L"U4 cancellation regression starts with a clean source");
        if (!promptOriginalDirty && !promptOriginalSession && !promptOriginalPath.empty()) {
            auto promptOriginalUndo = std::move(undoStack_);
            auto promptOriginalRedo = std::move(redoStack_);
            OpenResolvedPath(recipeSourceJpeg, std::wstring{}, alphaRendered);
            const bool promptFixtureReady = SamePath(CurrentSourcePath(), recipeSourceJpeg) &&
                currentImage_ == alphaRendered && !dirty_ &&
                !editWorkspaceRuntime_.Session().Active();
            check(promptFixtureReady, L"U4 prompt fixture enters a clean JPEG browse source");
            if (promptFixtureReady) {
                InvertCurrentImage();
                const bool promptDirtyReady = dirty_ && editWorkspaceRuntime_.Session().Active();
                check(promptDirtyReady, L"U4 prompt fixture creates a real dirty DocumentSession");
                if (promptDirtyReady) {
                    const auto promptFiles = [&]() {
                        std::unordered_set<std::wstring> files;
                        std::error_code scanError;
                        for (std::filesystem::directory_iterator it(root, scanError), end;
                             !scanError && it != end; it.increment(scanError)) {
                            std::error_code fileError;
                            if (it->is_regular_file(fileError) && !fileError)
                                files.insert(it->path().lexically_normal().wstring());
                        }
                        return files;
                    };
                    const auto runPromptCase = [&](int returnedId, HRESULT promptHr,
                        const wchar_t* label) {
                        controlledSaveWritePrompt_ = [returnedId, promptHr](int& pressed, BOOL& remember) {
                            pressed = returnedId;
                            remember = TRUE;
                            return promptHr;
                        };
                        const auto beforeState = editWorkspaceRuntime_.Session().State();
                        const auto beforeRevision = editWorkspaceRuntime_.Session().Revision();
                        const std::size_t beforeHistory =
                            editWorkspaceRuntime_.Session().CurrentHistoryIndex();
                        const auto beforeIdentity = QueryFileIdentity(recipeSourceJpeg);
                        std::vector<BYTE> beforeBytes;
                        const bool readBefore = ReadImageFileBytes(recipeSourceJpeg, beforeBytes);
                        const auto filesBefore = promptFiles();
                        const std::size_t pendingBefore = recipeSave_.PendingCount();
                        const std::size_t undoBefore = undoStack_.size();
                        const bool overwriteBefore = settings_.overwriteOriginal;
                        fasticc::ViewerSaveRequest saveRequest{};
                        saveRequest.notifyUser = true;
                        const bool saved = SaveCurrentEdits(saveRequest);
                        std::vector<BYTE> afterBytes;
                        const bool readAfter = ReadImageFileBytes(recipeSourceJpeg, afterBytes);
                        check(!saved && dirty_ && editWorkspaceRuntime_.Session().Active() &&
                            PersistentEquivalent(beforeState, editWorkspaceRuntime_.Session().State()) &&
                            editWorkspaceRuntime_.Session().Revision() == beforeRevision &&
                            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeHistory &&
                            overwriteBefore == settings_.overwriteOriginal &&
                            SameFileIdentity(beforeIdentity, QueryFileIdentity(recipeSourceJpeg)) &&
                            readBefore && readAfter && beforeBytes == afterBytes &&
                            filesBefore == promptFiles() &&
                            pendingBefore == recipeSave_.PendingCount() &&
                            undoBefore == undoStack_.size(), label);
                    };
                    controlledInputCapture_ = false;
                    settings_.overwriteOriginal = false;
                    runPromptCase(kSavePromptCancel, S_OK,
                        L"U4 explicit cancel stops SaveCurrentEdits");
                    runPromptCase(IDCANCEL, S_OK,
                        L"U4 task-dialog IDCANCEL stops SaveCurrentEdits");
                    runPromptCase(0, S_OK,
                        L"U4 task-dialog close/Esc value stops SaveCurrentEdits");
                    runPromptCase(0x7FFF, S_OK,
                        L"U4 unknown task-dialog ID stops SaveCurrentEdits");
                    runPromptCase(kSavePromptCopy, E_FAIL,
                        L"U4 failed task-dialog call stops SaveCurrentEdits");
                    runPromptCase(kSavePromptOverwrite, S_OK,
                        L"U4 unsafe overwrite ID stops SaveCurrentEdits");

                    controlledSaveWritePrompt_ = [](int& pressed, BOOL& remember) {
                        pressed = kSavePromptCopy;
                        remember = TRUE;
                        return S_OK;
                    };
                    check(ChooseSaveWriteMode(true, nativeSource) == SaveWriteChoice::Copy &&
                        !settings_.overwriteOriginal,
                        L"U4 explicit save-copy choice does not alter overwrite preference");
                    controlledSaveWritePrompt_ = [](int& pressed, BOOL& remember) {
                        pressed = kSavePromptOverwrite;
                        remember = FALSE;
                        return S_OK;
                    };
                    check(ChooseSaveWriteMode(true, nativeSource) == SaveWriteChoice::Overwrite &&
                        !settings_.overwriteOriginal,
                        L"U4 explicit safe-overwrite choice is accepted without saving");
                }
            }
            controlledSaveWritePrompt_ = promptOriginalCallback;
            controlledInputCapture_ = promptOriginalInputCapture;
            settings_.overwriteOriginal = promptOriginalOverwrite;
            if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
            else if (editWorkspaceRuntime_.Session().Active()) {
                UndoEditSessionState();
                check(!editWorkspaceRuntime_.Session().HasUnsavedChanges() &&
                    RetireCleanQuickRasterSessionForLegacyHistory(),
                    L"U4 test retires its cancelled quick-edit session through existing owner");
            }
            // InvertCurrentImage also records the quick edit in ordinary browse
            // history. Retire this owned fixture before the following disk-Undo
            // sequence, which intentionally starts with an empty history.
            ClearEditHistory();
            undoStack_ = std::move(promptOriginalUndo);
            redoStack_ = std::move(promptOriginalRedo);
            OpenResolvedPath(promptOriginalPath, std::wstring{}, promptOriginalImage);
        }
        const std::uint64_t recipeRevision = 2301u;
        const auto recipeAuthority = recipeSave_.BeginSubmission(recipeSourceJpeg, recipeRevision);
        auto recipeResult = std::make_unique<RecipeSaveAsyncResult>();
        recipeResult->sourcePath = recipeSourceJpeg;
        recipeResult->sourceFileIdentity = recipeSourceIdentity;
        recipeResult->sourceToken = {
            recipeSourceJpeg, recipeSourceIdentity, recipeRevision, recipeAuthority.generation};
        recipeResult->generation = recipeAuthority.generation;
        recipeResult->recipeRevision = recipeRevision;
        recipeResult->latestGenerationToken = recipeAuthority.token;
        recipeResult->recipeSource = std::make_shared<DecodedImage>(*source);
        recipeResult->undoPreview = recipeResult->recipeSource;
        recipeResult->rendered = alphaRendered;
        recipeResult->overwriteRequested = true;
        recipeResult->saveSettings = settings_;
        recipeResult->saveSettings.overwriteOriginal = true;
        recipeResult->saveSettings.replaceSourceAfterFormatChange = true;
        recipeSave_.EnqueueLatest(std::move(recipeResult),
            [](const auto& left, const auto& right) { return SamePath(left, right); });
        auto rendering = recipeSave_.WaitTakeNext();
        std::wstring recipeOutput;
        const bool recipeSaved = rendering && SaveRenderedRecipeResult(
            *rendering, recipeOutput, wicFactory_, &rendering->saveSettings);
        const auto recipeOutputIdentity = recipeOutput.empty()
            ? FileIdentityRecord{} : QueryFileIdentity(recipeOutput);
        const auto recipeSourceAfter = QueryFileIdentity(recipeSourceJpeg);
        const bool retainedWarning = rendering &&
            rendering->warning.find(L"已保存") != std::wstring::npos &&
            rendering->warning.find(L"已保留") != std::wstring::npos;
        check(recipeSaved && !recipeOutput.empty() && recipeOutputIdentity.valid &&
            VerifySavedImageFile(recipeOutput, alphaRendered->width, alphaRendered->height, true,
                &GUID_ContainerFormatPng, wicFactory_) &&
            SameFileIdentity(recipeSourceIdentity, recipeSourceAfter),
            L"real recipe format conversion publishes verified alpha PNG output and preserves JPEG source identity");
        const bool recipeSourceRecycled = rendering && rendering->sourceRecycledAfterConversion &&
            !QueryFileIdentity(recipeSourceJpeg).valid;
        const bool recipeSourceRetained = rendering && !rendering->sourceRecycledAfterConversion &&
            QueryFileIdentity(recipeSourceJpeg).valid && retainedWarning;
        check(rendering && (recipeSourceRecycled || recipeSourceRetained),
            L"recipe format conversion keeps the reviewed source either recycled or explicitly retained");
        const auto recipeAccounted = recipeSave_.AccountCompletion(
            recipeSourceJpeg, recipeAuthority.generation, recipeRevision);
        check(recipeAccounted.accounted && recipeAccounted.remaining == 0u,
            L"real recipe conversion completion clears its exact pending request");
        const auto original = (root / L"ordinary-undo.png").wstring();
        check(SaveImageToChosenPath(*source, original, GUID_ContainerFormatPng, {}, &error, wicFactory_),
            L"ordinary Undo source created through production save");
        FileIdentityRecord afterBackup{};
        const auto backup = CreateUndoBackup(original, &afterBackup);
        check(!backup.empty() && OwnedCheckpointIdentity(backup).valid, L"ordinary checkpoint owner retains creator identity");
        FileIdentityRecord committed{};
        check(SaveImageToChosenPath(*source, original, GUID_ContainerFormatPng, {}, &error,
            wicFactory_, nullptr, {}, &afterBackup, -1, false, 0u, {}, &committed), L"ordinary source commit production wrapper");
        EditSnapshot snapshot;
        snapshot.actionSequence = ++undoActionSequence_;
        snapshot.image = source;
        snapshot.imageMatchesSource = true;
        snapshot.backupPath = backup;
        snapshot.backupIdentity = OwnedCheckpointIdentity(backup);
        snapshot.originalPath = original;
        snapshot.committedIdentity = committed;
        undoStack_.push_back(snapshot);
        UndoLastEdit();
        check(undoStack_.empty() && QueryFileIdentity(original).valid &&
            GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES,
            L"real ordinary Undo restores through identity-bound checkpoint and releases it after success");
        ClearSnapshotDeque(redoStack_);
        const auto swappedBackup = CreateUndoBackup(original, &afterBackup);
        const auto checkpointIdentity = OwnedCheckpointIdentity(swappedBackup);
        snapshot.backupPath = swappedBackup;
        snapshot.backupIdentity = checkpointIdentity;
        snapshot.committedIdentity = afterBackup;
        check(fasticc::FileCommitTransaction::DeleteOwnedFile(swappedBackup, checkpointIdentity) && sentinel(swappedBackup),
            L"checkpoint swap fixture");
        undoStack_.push_back(snapshot);
        const auto beforeRejectedUndo = QueryFileIdentity(original);
        UndoLastEdit();
        check(!undoStack_.empty() && intact(swappedBackup) &&
            SameFileIdentity(beforeRejectedUndo, QueryFileIdentity(original)),
            L"real ordinary Undo rejects replaced checkpoint without touching target");
        ClearEditHistory();
        check(intact(swappedBackup), L"history cleanup preserves foreign checkpoint occupant");
        const auto deleted = (root / L"deleted-only-image.png").wstring();
        check(SaveImageToChosenPath(*source, deleted, GUID_ContainerFormatPng, {}, &error, wicFactory_),
            L"deleted Undo local source fixture");
        DeletedAssetUndoRecord record;
        std::vector<std::pair<std::wstring, FileIdentityRecord>> sourceIdentities;
        check(PrepareDeletedAssetUndoRecord({deleted}, deleted, true, record, nullptr, &sourceIdentities),
            L"production deleted record preparation");
        const auto deletedCheckpoint = record.files.empty() ? std::wstring{} : record.files.front().second;
        check(!sourceIdentities.empty() && fasticc::FileCommitTransaction::DeleteOwnedFile(deleted, sourceIdentities.front().second),
            L"self-owned project fixture deletion simulation");
        PushDeletedAssetUndoRecord(std::move(record));
        check(UndoLastDeletedAsset(), L"real deleted Undo worker admitted");
        const auto started = GetTickCount64();
        while (deletedAssetUndoBusy_ && GetTickCount64() - started < 10000u) {
            DrainUndeliveredRecipeSaves(false);
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message); DispatchMessageW(&message);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        check(!deletedAssetUndoBusy_ && QueryFileIdentity(deleted).valid &&
            !folderBrowse_.PendingFolderPath().empty() && SamePath(folderBrowse_.PendingFolderPath(), deleted),
            L"delete only image then real Undo retains refresh target after cleanup");
        check(GetFileAttributesW(deletedCheckpoint.c_str()) == INVALID_FILE_ATTRIBUTES,
            L"deleted Undo checkpoint released only after verified restoration");
        // A native recycle request without the reviewed open-time versions must
        // be rejected before Shell admission; this keeps the test project
        // untouched while asserting the new version-confirmation boundary.
        const bool nativeRecycled = MovePathsToRecycleBinWithOwner({original, deleted}, nullptr);
        const DWORD nativeRecycleError = GetLastError();
        check(!nativeRecycled && nativeRecycleError == ERROR_INVALID_PARAMETER &&
            QueryFileIdentity(original).valid && QueryFileIdentity(deleted).valid,
            L"native recycle requires reviewed open-time identities before Shell admission");
        // Exercise the delivered native-delete receipt and close eviction owner
        // with project-local rename simulations. No Shell/Recycle Bin is used,
        // and ordinary delete owns zero physical checkpoint backups.
        for (int variant = 0; variant != 2; ++variant) {
            const auto closeRoot = root / (L"delete-close-" + std::to_wstring(variant));
            std::filesystem::create_directory(closeRoot);
            const auto closeSource = (closeRoot / L"original.bin").wstring();
            const auto returnedItem = (closeRoot / L"returned-item.bin").wstring();
            const auto undoDirectory = closeRoot / L".qiewer_undo";
            check(sentinel(closeSource), L"normal delete close source fixture");
            const auto originalId = QueryFileIdentity(closeSource, false);
            auto completed = std::make_unique<DeletePhotoAsyncResult>();
            completed->generation = deletePhotoGeneration_.load();
            completed->success = true;
            completed->sourceRemovalAttempted = true;
            completed->displayPath = closeSource;
            completed->undoRecord.source = DeletedAssetUndoSource::NativeRecycle;
            completed->undoRecord.displayPath = closeSource;
            check(MoveFileExW(closeSource.c_str(), returnedItem.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE,
                L"project-local simulation moves exact selected object");
            fasticc::FileCommitRecycleResult receipt;
            receipt.recycled = true;
            if (variant == 0) {
                receipt.nativeRecycleFilePath = returnedItem;
                receipt.nativeRecycleFileIdentity = QueryFileIdentity(returnedItem, false);
            }
            check(RecordSuccessfulRecycle(*completed, closeSource, receipt, originalId),
                L"successful native recycle records physical effect without checkpoint copy");
            const auto originalUndoShortcut = settings_.shortcutUndo;
            settings_.shortcutUndo = fasticc::MakeShortcutBinding('U', fasticc::kShortcutModifierCtrl);
            completed->deletingCurrentNormalPhoto = true;  // The view is already on a different source.
            HandleDeletePhotoReady(completed.release());
            settings_.shortcutUndo = originalUndoShortcut;
            if (variant == 0) {
                check(toastText_.find(L"original.bin") != std::wstring::npos &&
                    toastText_.find(L"Ctrl+U") != std::wstring::npos &&
                    deleteVisualState_ != DeleteVisualState::AwaitingReplacement,
                    L"late native delete receipt reports its own file and rebound Undo without replacing the current view");
                check(!deletedAssetUndoStack_.empty() &&
                    deletedAssetUndoStack_.back().source == DeletedAssetUndoSource::NativeRecycle &&
                    deletedAssetUndoStack_.back().HasRestorableMembers(),
                    L"identity-proven delivered recycle enters NativeRecycle undo stack");
            } else {
                check(toastText_.find(L"original.bin") != std::wstring::npos &&
                    toastText_.find(L"Ctrl+U") == std::wstring::npos &&
                    deletedAssetUndoStack_.empty(),
                    L"unrecoverable recycle without identity/PIDL suppresses misleading Ctrl+Z hint and invalid stack entry");
            }
            ClearDeletedAssetUndoHistory();
            RetireAcceptedUndoCheckpointsOnClose();
            check(intact(returnedItem) && !QueryFileIdentity(closeSource).valid &&
                !std::filesystem::exists(undoDirectory),
                L"native recycle history eviction and close leave Recycle Bin object intact and create zero .qiewer_undo backups");
        }

        // Section 17 matrix: end-to-end async DeletePhotoAsset -> NativeRecycle ->
        // Ctrl+Z RestoreNativeRecycledSourceForControlledTest -> incremental browse
        // order, companion RAW+JPG, empty-folder restore, folder-switch non-hijack,
        // occupied-slot / missing-bin handling, and local cache invalidation.
        {
            const auto pumpUntil = [&](const auto& predicate, ULONGLONG timeoutMs = 10000u) {
                const auto deadline = GetTickCount64() + timeoutMs;
                while (!predicate() && GetTickCount64() < deadline) {
                    MSG message{};
                    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&message); DispatchMessageW(&message);
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                return predicate();
            };

            const auto savedFiles = files_;
            const auto savedIndex = currentIndex_;
            const auto savedAssets = photoAssets_;
            const auto savedPolicy = folderBrowse_.CompleteFolderProjectionPolicy();
            const auto savedEmptyFolder = lastEmptyBrowseFolderPath_;
            const auto savedEmptyPolicy = lastEmptyBrowseCasePolicy_;
            const auto savedEmptyExplicit = lastEmptyBrowseExplicitSource_;
            const bool savedRawGroup = settings_.rawJpegGroupBrowse;
            const bool savedPreferRaster = settings_.preferRasterCompanion;
            const bool savedConfirmDelete = settings_.confirmDelete;
            const auto savedRecycleHook = std::move(controlledNativeRecycleHook_);
            const auto savedRestoreHook = std::move(controlledNativeRestoreHook_);

            const auto matrixDir = root / L"native-matrix";
            const auto otherDir = root / L"native-matrix-other";
            const auto binDir = root / L"native-matrix-bin";
            std::filesystem::create_directories(matrixDir);
            std::filesystem::create_directories(otherDir);
            std::filesystem::create_directories(binDir);

            const auto p1 = (matrixDir / L"01_alpha.png").wstring();
            const auto p2 = (matrixDir / L"02_beta.png").wstring();
            const auto p3 = (matrixDir / L"03_gamma.png").wstring();
            const auto otherImg = (otherDir / L"other.png").wstring();
            check(SaveImageToChosenPath(*source, p1, GUID_ContainerFormatPng, {}, &error, wicFactory_) &&
                SaveImageToChosenPath(*source, p2, GUID_ContainerFormatPng, {}, &error, wicFactory_) &&
                SaveImageToChosenPath(*source, p3, GUID_ContainerFormatPng, {}, &error, wicFactory_) &&
                SaveImageToChosenPath(*source, otherImg, GUID_ContainerFormatPng, {}, &error, wicFactory_),
                L"native recycle matrix image fixtures");

            std::unordered_map<std::wstring, int> restoreInvokeCounts;
            std::uint64_t binSeq = 0u;
            controlledNativeRecycleHook_ = [&](const std::wstring& srcPath,
                                               const FileIdentityRecord* expectedId,
                                               const std::function<bool()>&) {
                fasticc::FileCommitRecycleResult res;
                if (!expectedId || !expectedId->valid) {
                    res.errorCode = ERROR_INVALID_PARAMETER;
                    return res;
                }
                const auto cur = QueryFileIdentity(srcPath, false);
                if (!SameFileIdentity(*expectedId, cur)) {
                    res.errorCode = ERROR_INVALID_DATA;
                    return res;
                }
                const auto leaf = L"$R" + std::to_wstring(++binSeq) + L"_" +
                    std::filesystem::path(srcPath).filename().wstring();
                const auto binTarget = (binDir / leaf).wstring();
                if (MoveFileExW(srcPath.c_str(), binTarget.c_str(), MOVEFILE_WRITE_THROUGH) == FALSE) {
                    res.errorCode = GetLastError();
                    return res;
                }
                res.recycled = true;
                res.errorCode = ERROR_SUCCESS;
                res.nativePostDeleteCalled = true;
                res.nativeNewlyCreated = true;
                res.nativePostDeleteHr = S_OK;
                res.nativePerformOperationsHr = S_OK;
                res.nativeRecycleFilePath = binTarget;
                res.nativeRecycleFileIdentity = QueryFileIdentity(binTarget, false);
                res.nativeRecycleItemDisplayName = srcPath;
                return res;
            };
            controlledNativeRestoreHook_ = [&](const fasticc::FileCommitNativeRecycleItem& item,
                                               const std::function<bool()>&) -> unsigned long {
                ++restoreInvokeCounts[item.originalPath];
                if (MoveFileExW(item.recycleFilePath.c_str(), item.originalPath.c_str(),
                        MOVEFILE_WRITE_THROUGH) == FALSE) {
                    return GetLastError();
                }
                return ERROR_SUCCESS;
            };

            const auto setupFolderView = [&](const std::vector<std::wstring>& list, std::size_t idx) {
                folderBrowse_.NextScanGeneration();
                folderBrowse_.ClearPendingFolderPath();
                folderBrowse_.SetFolderScanPending(false);
                folderBrowse_.SetFolderRefreshInProgress(false);
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::FolderRefresh);
                ResetDeleteVisualState();
                dirty_ = false;
                std::unordered_map<LogicalPathKey, fasticc::FolderFileFingerprint> fps;
                std::vector<fasticc::PhotoAsset> assets;
                const auto folderPolicy = fasticc::QueryFolderPathCasePolicy(
                    std::filesystem::path(list.front()).parent_path().wstring());
                for (const auto& itemPath : list) {
                    const auto id = QueryFileIdentity(itemPath, false);
                    const auto k = LogicalCacheKey(itemPath);
                    fasticc::FolderFileFingerprint fp{};
                    fp.path = itemPath;
                    fp.logicalPathKey = k;
                    fp.identity = id;
                    fp.fileSize = id.fileSize;
                    fp.source = fasticc::FolderFingerprintSource::FullScan;
                    fps[k] = std::move(fp);
                    fasticc::PhotoAsset a{};
                    a.displayPath = itemPath;
                    a.displayKey = k;
                    a.displayIdentity = id;
                    a.casePolicy = folderPolicy;
                    assets.push_back(std::move(a));
                }
                folderBrowse_.ClearExplicitInputSource();
                folderBrowse_.ReplaceFolderFingerprints(std::move(fps));
                folderBrowse_.SetCompleteFolderProjection(folderPolicy);
                photoAssets_ = std::move(assets);
                files_ = list;
                currentIndex_ = idx;
                RebuildNavigationIndex();
                sequenceSession_.ResetCandidateFlags(files_.size());
                ResetEditSession();
                LoadCurrent();
                check(pumpUntil([&] { return CurrentImageActuallyDisplays(files_[currentIndex_]); }),
                    L"matrix folder loads target image");
            };

            settings_.rawJpegGroupBrowse = false;
            settings_.preferRasterCompanion = true;
            settings_.confirmDelete = false;
            ClearDeletedAssetUndoHistory();

            // 1) Explorer custom reverse order delete + incremental Ctrl+Z restore
            setupFolderView({p3, p1, p2}, 1u); // displaying p1 between p3 and p2
            const auto epochBeforeDelete = imageCache_.CurrentPrefetchEpoch();
            const auto p3Id = QueryFileIdentity(p3, false);
            check(imageCache_.StoreCpuImage(LogicalCacheKey(p3), source, p3Id, false),
                L"warm unrelated cache p3");
            const auto p1IdBefore = QueryFileIdentity(p1, false);
            check(DeletePhotoAsset(p1, false), L"ordinary async delete admits without UI disk stat");
            check(pumpUntil([&] { return !deletePhotoBusy_; }), L"ordinary async delete finishes");
            check(!QueryFileIdentity(p1).valid,
                L"deleted file removed from original path");
            check(!std::filesystem::exists(matrixDir / L".qiewer_undo") &&
                !std::filesystem::exists(std::filesystem::path(fasticc::SettingsFilePath()).parent_path() / L"Undo" / L".qiewer_undo"),
                L"ordinary delete creates zero .qiewer_undo folders");
            check(imageCache_.CurrentPrefetchEpoch() == epochBeforeDelete &&
                imageCache_.LookupCpuImage(LogicalCacheKey(p3), p3Id).image != nullptr,
                L"local delete cache invalidation preserves global prefetch epoch and unrelated cache p3");
            check(files_.size() == 2u && SamePath(files_[0], p3) && SamePath(files_[1], p2) &&
                SamePath(CurrentSourcePath(), p2),
                L"delete incrementally removes p1 and preserves custom order [p3, p2]");
            check(deletedAssetUndoStack_.size() == 1u &&
                deletedAssetUndoStack_.back().source == DeletedAssetUndoSource::NativeRecycle,
                L"undo stack records NativeRecycle entry");

            // 2) Ctrl+Z restores exact identity into exact Explorer position [p3, p1, p2] & displays p1
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"native recycle Ctrl+Z completes");
            check(fasticc::SameFileIdentityIgnoringChangeTime(p1IdBefore, QueryFileIdentity(p1, false)) &&
                deletedAssetUndoStack_.empty() && toastText_ == L"已撤销删除",
                L"Ctrl+Z restores exact p1 identity and emits exact success Toast");
            check(files_.size() == 3u && SamePath(files_[0], p3) && SamePath(files_[1], p1) &&
                SamePath(files_[2], p2) && SamePath(CurrentSourcePath(), p1) &&
                pumpUntil([&] { return CurrentImageActuallyDisplays(p1); }),
                L"Ctrl+Z restores exact Explorer sort position [p3, p1, p2] and displays restored p1");

            // 3) Occupied original slot refuses overwrite, keeps occupant & keeps retryable Undo
            check(DeletePhotoAsset(p1, false) && pumpUntil([&] { return !deletePhotoBusy_; }),
                L"re-delete p1 for conflict test");
            {
                std::ofstream occupant(p1, std::ios::binary | std::ios::trunc);
                occupant << "occupant-bytes";
            }
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"Ctrl+Z against occupied slot runs cleanly");
            {
                std::ifstream checkOcc(p1, std::ios::binary);
                std::string got((std::istreambuf_iterator<char>(checkOcc)), {});
                check(got == "occupant-bytes", L"occupied slot occupant is strictly preserved");
            }
            check(toastText_ == L"原位置已有同名文件，无法恢复" && !deletedAssetUndoStack_.empty(),
                L"conflict emits exact Toast and keeps retryable NativeRecycle record");
            std::error_code rmErr;
            std::filesystem::remove(p1, rmErr);
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"retry Ctrl+Z after clearing occupant succeeds");
            check(fasticc::SameFileIdentityIgnoringChangeTime(p1IdBefore, QueryFileIdentity(p1, false)) &&
                deletedAssetUndoStack_.empty() &&
                pumpUntil([&] { return CurrentImageActuallyDisplays(p1); }),
                L"retry restores original p1 cleanly");

            // 4) Purged Recycle Bin item reports permanently unavailable & pops dead entry
            check(DeletePhotoAsset(p1, false) && pumpUntil([&] { return !deletePhotoBusy_; }),
                L"delete p1 for missing recycle bin test");
            if (!deletedAssetUndoStack_.empty() && !deletedAssetUndoStack_.back().nativeRecycleMembers.empty()) {
                std::filesystem::remove(deletedAssetUndoStack_.back().nativeRecycleMembers.front().recycleFilePath, rmErr);
            }
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"Ctrl+Z with emptied recycle bin settles cleanly");
            check(toastText_ == L"回收站中的文件已不存在，无法撤销删除" &&
                deletedAssetUndoStack_.empty(),
                L"emptied recycle bin emits exact Toast and does not wedge undo stack");

            // Restore p1 fixture on disk for next sub-test
            check(SaveImageToChosenPath(*source, p1, GUID_ContainerFormatPng, {}, &error, wicFactory_),
                L"recreate p1 fixture");

            // 5) Paired RAW+JPG partial batch delete & undo never repeats restored member
            const auto pairDir = root / L"native-pair";
            std::filesystem::create_directories(pairDir);
            const auto pairJpg = (pairDir / L"shot.jpg").wstring();
            const auto pairRaw = (pairDir / L"shot.cr2").wstring();
            const auto pairNext = (pairDir / L"z_next.png").wstring();
            check(SaveImageToChosenPath(*source, pairJpg, GUID_ContainerFormatPng, {}, &error, wicFactory_) &&
                SaveImageToChosenPath(*source, pairNext, GUID_ContainerFormatPng, {}, &error, wicFactory_) &&
                sentinel(pairRaw),
                L"RAW+JPG companion pair fixtures");
            const auto pairPolicy = fasticc::QueryFolderPathCasePolicy(pairDir.wstring());
            const auto pairJpgId = QueryFileIdentity(pairJpg, false);
            const auto pairRawId = QueryFileIdentity(pairRaw, false);
            const auto pairNextId = QueryFileIdentity(pairNext, false);
            {
                std::unordered_map<LogicalPathKey, fasticc::FolderFileFingerprint> fps;
                const auto addFp = [&](const std::wstring& path, const FileIdentityRecord& id) {
                    const auto k = LogicalCacheKey(path);
                    fasticc::FolderFileFingerprint fp{};
                    fp.path = path;
                    fp.logicalPathKey = k;
                    fp.identity = id;
                    fp.fileSize = id.fileSize;
                    fp.source = fasticc::FolderFingerprintSource::FullScan;
                    fps[k] = std::move(fp);
                };
                addFp(pairJpg, pairJpgId);
                addFp(pairRaw, pairRawId);
                addFp(pairNext, pairNextId);
                folderBrowse_.ReplaceFolderFingerprints(std::move(fps));
                folderBrowse_.SetCompleteFolderProjection(pairPolicy);
                folderBrowse_.ReplaceCompanionIndex(
                    {LogicalCacheKey(pairRaw)},
                    {{ThumbnailAssetKey(pairJpg), pairJpg}});
                fasticc::PhotoAsset pairAsset{};
                pairAsset.displayPath = pairJpg;
                pairAsset.displayKey = LogicalCacheKey(pairJpg);
                pairAsset.displayIdentity = pairJpgId;
                pairAsset.rawPath = pairRaw;
                pairAsset.rawIdentity = pairRawId;
                pairAsset.casePolicy = pairPolicy;
                fasticc::PhotoAsset nextAsset{};
                nextAsset.displayPath = pairNext;
                nextAsset.displayKey = LogicalCacheKey(pairNext);
                nextAsset.displayIdentity = pairNextId;
                nextAsset.casePolicy = pairPolicy;
                photoAssets_ = {pairAsset, nextAsset};
                files_ = {pairJpg, pairNext};
                currentIndex_ = 0u;
                RebuildNavigationIndex();
                ResetEditSession();
                LoadCurrent();
                check(pumpUntil([&] { return CurrentImageActuallyDisplays(pairJpg); }),
                    L"pair display fixture loads");
            }
            restoreInvokeCounts.clear();
            check(DeletePhotoAsset(pairJpg, false) && pumpUntil([&] { return !deletePhotoBusy_; }),
                L"paired delete succeeds");
            check(!QueryFileIdentity(pairJpg).valid && !QueryFileIdentity(pairRaw).valid &&
                files_.size() == 1u && SamePath(files_[0], pairNext),
                L"paired delete recycles both JPG and RAW and advances to z_next");
            // Block pairJpg so only pairRaw restores on first Ctrl+Z
            check(sentinel(pairJpg), L"occupy shot.jpg");
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"partial batch Ctrl+Z restores pairRaw only");
            check(fasticc::SameFileIdentityIgnoringChangeTime(pairRawId, QueryFileIdentity(pairRaw, false)) &&
                restoreInvokeCounts[pairRaw] == 1 &&
                deletedAssetUndoStack_.size() == 1u,
                L"pairRaw restored once and pairJpg kept pending");
            std::filesystem::remove(pairJpg, rmErr);
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"second Ctrl+Z completes partial pair restore");
            check(fasticc::SameFileIdentityIgnoringChangeTime(pairJpgId, QueryFileIdentity(pairJpg, false)),
                L"second Ctrl+Z restores exact pairJpg identity");
            check(restoreInvokeCounts[pairRaw] == 1 && restoreInvokeCounts[pairJpg] == 1,
                L"pairRaw was never re-invoked and pairJpg restored once");
            check(deletedAssetUndoStack_.empty(), L"second Ctrl+Z pops NativeRecycle undo stack");
            check(files_.size() == 2u && SamePath(files_[0], pairJpg) && SamePath(CurrentSourcePath(), pairJpg),
                (L"paired display incrementally restored to index 0 (files=" + std::to_wstring(files_.size()) +
                 L" current=" + CurrentSourcePath() + L")").c_str());
            check(pumpUntil([&] { return CurrentImageActuallyDisplays(pairJpg); }),
                L"second Ctrl+Z displays restored pairJpg");

            // 6) Last-file empty folder deletion + Ctrl+Z restore + folder-switch non-hijack
            const auto soloDir = root / L"native-solo";
            std::filesystem::create_directories(soloDir);
            const auto soloImg = (soloDir / L"solo.png").wstring();
            check(SaveImageToChosenPath(*source, soloImg, GUID_ContainerFormatPng, {}, &error, wicFactory_),
                L"solo fixture");
            const auto soloId = QueryFileIdentity(soloImg, false);
            setupFolderView({soloImg}, 0u);
            check(DeletePhotoAsset(soloImg, false) && pumpUntil([&] { return !deletePhotoBusy_; }),
                L"last-file delete finishes");
            check(files_.empty() && CurrentSourcePath().empty() && !lastEmptyBrowseFolderPath_.empty(),
                L"last-file delete cleanly empties files_ without losing folder context");
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"Ctrl+Z from empty folder restores solo image");
            check(fasticc::SameFileIdentityIgnoringChangeTime(soloId, QueryFileIdentity(soloImg, false)) &&
                files_.size() == 1u && SamePath(CurrentSourcePath(), soloImg) &&
                pumpUntil([&] { return CurrentImageActuallyDisplays(soloImg); }),
                L"empty folder Ctrl+Z incrementally restores and displays solo image");

            // 7) Folder switch before Ctrl+Z restores disk file without hijacking view
            check(DeletePhotoAsset(soloImg, false) && pumpUntil([&] { return !deletePhotoBusy_; }),
                L"re-delete soloImg");
            setupFolderView({otherImg}, 0u);
            check(UndoLastDeletedAsset() && pumpUntil([&] { return !deletedAssetUndoBusy_; }),
                L"Ctrl+Z after switching to otherDir completes");
            check(fasticc::SameFileIdentityIgnoringChangeTime(soloId, QueryFileIdentity(soloImg, false)) &&
                toastText_ == L"已撤销删除" && files_.size() == 1u &&
                SamePath(CurrentSourcePath(), otherImg),
                L"Ctrl+Z after folder switch restores disk file without yanking current folder view");

            // 8) Per-path cache/prefetch invalidation: deleting/invalidating A does
            // not advance global prefetchEpoch_ or discard unrelated in-flight/cached B,
            // while rejecting stale A republish captured before invalidation.
            {
                const auto pfEpoch = imageCache_.CurrentPrefetchEpoch();
                const auto p1IdNow = QueryFileIdentity(p1, false);
                const auto p2IdNow = QueryFileIdentity(p2, false);
                const auto pfPathA = (matrixDir / L"pf_in_flight_a.png").wstring();
                const auto pfPathB = (matrixDir / L"pf_in_flight_b.png").wstring();
                fasticc::PrefetchRequest reqA{};
                reqA.path = pfPathA;
                reqA.key = LogicalCacheKey(pfPathA);
                reqA.epoch = pfEpoch;
                reqA.maximumEdge = 512u;
                reqA.fitViewportWidth = 800u;
                reqA.fitViewportHeight = 600u;
                fasticc::PrefetchRequest reqB{};
                reqB.path = pfPathB;
                reqB.key = LogicalCacheKey(pfPathB);
                reqB.epoch = pfEpoch;
                reqB.maximumEdge = 512u;
                reqB.fitViewportWidth = 800u;
                reqB.fitViewportHeight = 600u;
                // Begin in-flight for both A and B at pfEpoch directly (without waking
                // background workers via QueuePrefetchCandidate), then invalidate A locally.
                check(imageCache_.TryBeginPrefetch(reqA) && imageCache_.TryBeginPrefetch(reqB),
                    L"begin in-flight A and B prefetch");
                const std::uint64_t revA = reqA.pathInvalidationRevision;
                const std::uint64_t revB = reqB.pathInvalidationRevision;
                InvalidateCachedPaths({pfPathA}, false);
                check(imageCache_.CurrentPrefetchEpoch() == pfEpoch,
                    L"local InvalidateCachedPaths does not advance global prefetchEpoch_");
                check(!imageCache_.IsPrefetchPathInFlight(reqA.key, pfEpoch) &&
                    !imageCache_.IsBrowsePrefetchPathInFlight(reqA.key, pfEpoch) &&
                    !imageCache_.PrefetchInFlightSatisfies(reqA.key, pfEpoch, 512u, false) &&
                    imageCache_.IsPrefetchPathAnyEpochInFlight(reqA.key),
                    L"invalidated in-flight A is excluded from handoff queries while retaining worker slot until unwind");
                check(imageCache_.IsBrowsePrefetchPathInFlight(reqB.key, pfEpoch) &&
                    imageCache_.PrefetchInFlightSatisfies(reqB.key, pfEpoch, 512u, false),
                    L"unrelated in-flight B remains handoff-eligible at same epoch");
                check(!imageCache_.StoreCpuImageIfPrefetchCurrent(
                        reqA.key, source, p1IdNow, pfEpoch, false,
                        fasticc::RawPreviewAuthority::Unknown, revA),
                    L"stale invalidated A cannot republish under unchanged epoch");
                check(imageCache_.StoreCpuImageIfPrefetchCurrent(
                        reqB.key, source, p2IdNow, pfEpoch, false,
                        fasticc::RawPreviewAuthority::Unknown, revB),
                    L"unrelated in-flight B commits normally at same epoch after A invalidation");
                imageCache_.CompletePrefetchInFlight(reqA.key, pfEpoch);
                imageCache_.CompletePrefetchInFlight(reqB.key, pfEpoch);
            }

            // 9) Standalone RAW in companionHiddenMode restores its visible PhotoAsset entry
            {
                const auto rawSolo = (otherDir / L"standalone.cr2").wstring();
                check(sentinel(rawSolo), L"standalone RAW fixture");
                const auto rawSoloId = QueryFileIdentity(rawSolo, false);
                const auto otherPolicy = fasticc::QueryFolderPathCasePolicy(otherDir.wstring());
                const bool applied = ApplyVerifiedBrowseChange(
                    otherImg, {}, {{rawSolo, rawSoloId}}, rawSolo, nullptr, false);
                const bool hasRawAsset = std::any_of(photoAssets_.begin(), photoAssets_.end(),
                    [&](const fasticc::PhotoAsset& asset) {
                        return SamePath(asset.displayPath, rawSolo) && asset.displayIdentity.valid;
                    });
                check(applied && hasRawAsset && otherPolicy != fasticc::PathCasePolicy::Unknown,
                    L"companionHiddenMode incremental restore of standalone RAW creates visible PhotoAsset");
            }

            // Restore test harness state
            controlledNativeRecycleHook_ = savedRecycleHook;
            controlledNativeRestoreHook_ = savedRestoreHook;
            settings_.rawJpegGroupBrowse = savedRawGroup;
            settings_.preferRasterCompanion = savedPreferRaster;
            settings_.confirmDelete = savedConfirmDelete;
            lastEmptyBrowseFolderPath_ = savedEmptyFolder;
            lastEmptyBrowseCasePolicy_ = savedEmptyPolicy;
            lastEmptyBrowseExplicitSource_ = savedEmptyExplicit;
            files_ = savedFiles;
            currentIndex_ = savedIndex < files_.size() ? savedIndex : 0u;
            photoAssets_ = savedAssets;
            folderBrowse_.SetCompleteFolderProjection(savedPolicy);
            RebuildNavigationIndex();
            LoadCurrent();
            (void)pumpUntil([&] { return files_.empty() || CurrentImageActuallyDisplays(files_[currentIndex_]); });
            ClearDeletedAssetUndoHistory();
        }
        // Produce a durable interrupted recycle simulation in this test root,
        // then use the actual review menu and existing Undo executor to recover.
        const auto recoveredSource = (root / L"explicit-recovery.png").wstring();
        check(SaveImageToChosenPath(*source, recoveredSource, GUID_ContainerFormatPng, {}, &error, wicFactory_),
            L"explicit recovery source fixture");
        const auto recoverySourceIdentity = QueryFileIdentity(recoveredSource);
        FileIdentityRecord recoveryOccupant{};
        const auto uncertain = fasticc::FileCommitTransaction::RecycleSource(recoveredSource, &recoverySourceIdentity,
            [&](const std::wstring&) {
                const bool created = sentinel(recoveredSource);
                recoveryOccupant = QueryFileIdentity(recoveredSource);
                check(created, L"recovery target occupation simulation");
                return false;
            });
        check(!uncertain.recycled && !uncertain.recoveryPath.empty() && intact(recoveredSource),
            L"uncertain transaction retains durable journal without replacing target occupant");
        fasticc::FileCommitTransaction::DeleteOwnedFile(recoveredSource, recoveryOccupant);
        const auto discovered = fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
        const auto discoveredIt = std::find_if(discovered.begin(), discovered.end(), [&](const auto& item) {
            return SamePath(item.originalPath, recoveredSource) &&
                item.state == fasticc::FileCommitRecoveryState::OriginalMoved;
        });
        check(discoveredIt != discovered.end(), L"durable record discovery identifies actual moved object");
        if (discoveredIt != discovered.end()) {
            discoveredRecoveryRecords_ = {*discoveredIt};
            gControlledFileSafetyRecoveryConsent = true;
            ReviewRecoveryRecords();
            gControlledFileSafetyRecoveryConsent = false;
            const auto recoveryStarted = GetTickCount64();
            while (deletedAssetUndoBusy_ && GetTickCount64() - recoveryStarted < 10000u) {
                DrainUndeliveredRecipeSaves(false);
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message); DispatchMessageW(&message);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            check(!deletedAssetUndoBusy_ && VerifySavedImageFile(recoveredSource, source->width, source->height,
                    false, &GUID_ContainerFormatPng, wicFactory_) && QueryFileIdentity(uncertain.recoveryPath).valid,
                L"actual review menu restores through existing Undo worker and retains recovery object");
            check(GetFileAttributesW(discoveredIt->journalPath.c_str()) == INVALID_FILE_ATTRIBUTES,
                L"explicit recovery discharges matching journal after verified publication");
            discoveredRecoveryRecords_.clear();
        }
        // Run large reversible preparation through the actual ViewerApp helper.
        // Logical zero-filled fixtures avoid a giant in-memory allocation.
        for (const std::uint64_t bytes : {100ull * 1024ull * 1024ull, 1024ull * 1024ull * 1024ull}) {
            const auto path = (root / (L"large-" + std::to_wstring(bytes) + L".bin")).wstring();
            HANDLE large = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            LARGE_INTEGER end{}; end.QuadPart = static_cast<LONGLONG>(bytes);
            const bool ready = large != INVALID_HANDLE_VALUE && SetFilePointerEx(large, end, nullptr, FILE_BEGIN) && SetEndOfFile(large);
            if (large != INVALID_HANDLE_VALUE) CloseHandle(large);
            check(ready, L"large project-local fixture allocation");
            if (!ready) continue;
            const auto before = QueryFileIdentity(path);
            FileIdentityRecord sourceAfter{};
            const auto largeBackup = CreateUndoBackup(path, &sourceAfter, &before);
            const auto owned = OwnedCheckpointIdentity(largeBackup);
            check(!largeBackup.empty() && owned.valid && owned.fileSize == bytes &&
                owned.fileIndex != before.fileIndex && SameFileIdentity(before, sourceAfter),
                bytes > 100ull * 1024ull * 1024ull ? L"actual 1 GiB independent checkpoint" : L"actual 100 MiB independent checkpoint");
            DeleteUndoBackupFile(largeBackup);
            int cancelledChecks = 0;
            const auto cancelledBackup = CreateUndoBackup(path, nullptr, &before, [&] { return ++cancelledChecks >= 3; });
            check(cancelledBackup.empty() && cancelledChecks >= 3 && SameFileIdentity(before, QueryFileIdentity(path)),
                L"production checkpoint cancellation leaves source version unchanged");
            fasticc::FileCommitTransaction::DeleteOwnedFile(path, before);
        }
        // A sparse project-owned file advertises more bytes than this volume
        // can copy. Exercise the real capacity refusal without filling it.
        const auto capacityPath = (root / L"capacity-refusal.bin").wstring();
        ULARGE_INTEGER capacityFree{};
        HANDLE capacityFile = CreateFileW(capacityPath.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD sparseBytes = 0;
        LARGE_INTEGER capacityEnd{};
        const bool queriedFree = GetDiskFreeSpaceExW(root.c_str(), &capacityFree, nullptr, nullptr) != FALSE;
        capacityEnd.QuadPart = static_cast<LONGLONG>(capacityFree.QuadPart + 256ull * 1024ull * 1024ull);
        const bool capacityReady = queriedFree && capacityFile != INVALID_HANDLE_VALUE &&
            DeviceIoControl(capacityFile, FSCTL_SET_SPARSE, nullptr, 0u, nullptr, 0u, &sparseBytes, nullptr) &&
            SetFilePointerEx(capacityFile, capacityEnd, nullptr, FILE_BEGIN) && SetEndOfFile(capacityFile);
        if (capacityFile != INVALID_HANDLE_VALUE) CloseHandle(capacityFile);
        check(capacityReady, L"sparse capacity fixture consumes no advertised payload space");
        if (capacityReady) {
            const auto capacityIdentity = QueryFileIdentity(capacityPath);
            check(CreateUndoBackup(capacityPath, nullptr, &capacityIdentity).empty() &&
                SameFileIdentity(capacityIdentity, QueryFileIdentity(capacityPath)),
                L"production insufficient-capacity checkpoint refuses without source mutation");
            fasticc::FileCommitTransaction::DeleteOwnedFile(capacityPath, capacityIdentity);
        }
        const auto uncertainRecipeSource = (root / L"uncertain-recipe.png").wstring();
        check(SaveImageToChosenPath(*source, uncertainRecipeSource, GUID_ContainerFormatPng, {}, &error, wicFactory_),
            L"uncertain recipe close source fixture");
        auto uncertainRecipe = std::make_unique<RecipeSaveAsyncResult>();
        uncertainRecipe->sourcePath = uncertainRecipeSource;
        uncertainRecipe->sourceFileIdentity = QueryFileIdentity(uncertainRecipeSource);
        uncertainRecipe->backupPath = CreateUndoBackup(uncertainRecipeSource, nullptr, &uncertainRecipe->sourceFileIdentity);
        const auto uncertainRecipeCheckpoint = uncertainRecipe->backupPath;
        check(!uncertainRecipeCheckpoint.empty() && fasticc::FileCommitTransaction::DeleteOwnedFile(
                uncertainRecipeSource, uncertainRecipe->sourceFileIdentity) && sentinel(uncertainRecipeSource),
            L"uncertain recipe foreign source occupant fixture");
        RetireRecipeSaveOnClose(std::move(uncertainRecipe));
        check(QueryFileIdentity(uncertainRecipeCheckpoint).valid && intact(uncertainRecipeSource),
            L"actual failed recipe close retains checkpoint when source responsibility is unsettled");
        // Restore the original controlled browse frame after the other file
        // transactions have exercised their own source/preview lifecycles.
        OpenResolvedPath(quickCropBrowsePath, {}, quickCropBrowseImage, {quickCropBrowsePath});
        const bool quickCropBrowseReady = !editWorkspaceRuntime_.Active() && !dirty_ &&
            SamePath(CurrentSourcePath(), quickCropBrowsePath) && currentImage_ == quickCropBrowseImage;
        check(quickCropBrowseReady && RunControlledQuickCropCopyAfterRefusalTest() == 0,
            L"Quick Crop owner-refusal copy preserves source and history");
        // Exercise the actual result mailboxes and close domain, not a stand-in.
        DeletedAssetUndoRecord retainedRecord;
        check(PrepareDeletedAssetUndoRecord({original}, original, false, retainedRecord), L"close recovery fixture");
        const auto retainedCheckpoint = retainedRecord.files.empty() ? std::wstring{} : retainedRecord.files.front().second;
        auto result = std::make_unique<DeletePhotoAsyncResult>();
        result->generation = deletePhotoGeneration_.load() - 1u;
        result->sourceRemovalAttempted = true;
        result->undoRecord = retainedRecord;
        const auto failedPost = deletePhotoMailbox_.PublishRetained(std::move(result), [](std::uintptr_t) { return false; });
        check(failedPost.id && !failedPost.posted && deletePhotoMailbox_.PendingCount() == 1u,
            L"actual delete failed post retains recovery payload");
        DrainUndeliveredRecipeSaves(false);
        check(deletePhotoMailbox_.PendingCount() == 0u && QueryFileIdentity(retainedCheckpoint).valid,
            L"stale actual delete handler retains durable recovery checkpoint");
        auto closeResult = std::make_unique<DeletedAssetUndoAsyncResult>();
        closeResult->record = std::move(retainedRecord);
        const auto posted = deletedAssetUndoMailbox_.PublishRetained(std::move(closeResult), [](std::uintptr_t) { return true; });
        check(posted.posted && deletedAssetUndoMailbox_.PendingCount() == 1u, L"posted actual Undo payload awaits dispatch");
        CloseN09AsyncMailboxes();
        check(deletedAssetUndoMailbox_.PendingCount() == 0u && QueryFileIdentity(retainedCheckpoint).valid,
            L"close before dispatch preserves actual Undo recovery responsibility");
        fasticc::AppendDiagnosticLog(L"FILE_SAFETY_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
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
        check(cancelChecks >= 2 && !recipeSaved && rendering->backupPath.empty() &&
            SameFileIdentity(recipeIdentity, QueryFileIdentity(recipeTarget)),
            L"production recipe cancellation between verified staging and commit preserves source and retires backup");
        const auto accounted = recipeSave_.AccountCompletion(recipeTarget, authority.generation, 1u);
        check(accounted.accounted && accounted.remaining == 0u &&
            !recipeSave_.HasQueuedSource(recipeTarget), L"production cancelled recipe terminal clears count and queued source");
        for (const auto& entry : std::filesystem::directory_iterator(root)) {
            check(entry.is_directory() || entry.path().filename().wstring().find(L".qiewer_") != 0u,
                L"no owned staging file leak; persistent checkpoint directory allowed");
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

        check(AnnotationPenSampleCount(256u) == 256u && AnnotationPenSampleCount(257u) == 256u &&
            AnnotationPenSampleCount(257u, 256u) == 256u && AnnotationPenSampleCount(3u, 8u) == 3u &&
            AnnotationPenSampleCount(8u, 3u) == 3u,
            L"Pen pointer history clamps 256 and 257 reported samples to the allocated buffer");

        const std::wstring sourcePath = CurrentSourcePath();
        const auto sourceImage = currentImage_;
        const bool sourceWasDirty = dirty_;
        const bool sourceHadSession = editWorkspaceRuntime_.Session().Active();
        if (sourcePath.empty() || sourceWasDirty || sourceHadSession) {
            fasticc::AppendDiagnosticLog(L"EDIT_SESSION_TEST", L"FAIL precondition-clean-browse");
            return -1;
        }

        // Retained-source presentation is separate from mutation authority.
        // Repeated navigation must not flash both rotate buttons, and even a
        // direct command must refuse the stale frame before touching pixels.
        const bool sourceMatchBeforeProjection = currentImageMatchesSource_;
        currentImageMatchesSource_ = false;
        check(!CurrentRasterMatchesNavigationTarget(),
            L"retained stale frame cannot repeatedly force target-ACK presentation ticks");
        const auto retainedSpec = BuildToolbarPresentationSpec();
        const auto rotationEnabled = [&](UINT id) {
            return std::any_of(retainedSpec.buttons.begin(), retainedSpec.buttons.end(),
                [id](const auto& button) { return button.id == id && button.enabled; });
        };
        check(rotationEnabled(kButtonRotateLeft) && rotationEnabled(kButtonRotateRight) &&
            rotationEnabled(kButtonAutoOptimize),
            L"retained frame keeps stable rotation and editor presentation during navigation");
        check(!CurrentOperationGate().CanMutateImage().allowed,
            L"retained frame has no mutation authority for the logical target");
        RotateCurrent(true);
        check(currentImage_ == sourceImage && !dirty_ &&
            !editWorkspaceRuntime_.Session().Active(),
            L"actual rotate handler refuses a retained stale frame without editing or saving");
        check(!EnterEditWorkspace() && !editWorkspaceRuntime_.Session().Active(),
            L"actual editor entry refuses retained stale pixels despite stable button presentation");
        currentImageMatchesSource_ = sourceMatchBeforeProjection;

        // P0 Quick presentation: entering C must reuse the edit runtime/session
        // without eagerly constructing the Full editor HWND hierarchy.  This is
        // an in-memory presentation check; it never queues a disk commit.
        const HWND fullToolBeforeQuick = editorToolAutoButton_;
        const HWND fullExitBeforeQuick = editorExitButton_;
        const HWND quickCropBeforeQuick = customCropConfirmButton_;
        check(fullToolBeforeQuick == nullptr && fullExitBeforeQuick == nullptr &&
            quickCropBeforeQuick == nullptr,
            L"clean browse defers Full editor HWND creation");
        const auto browseGeometry = CurrentViewportGeometry();
        EnterQuickCrop();
        const auto quickGeometry = CurrentViewportGeometry();
        check(quickGeometry.fitScale == browseGeometry.fitScale &&
            quickGeometry.destination.left == browseGeometry.destination.left &&
            quickGeometry.destination.top == browseGeometry.destination.top,
            L"Quick C preserves the browse camera and Fit geometry");
        check(editWorkspaceRuntime_.Active() &&
            editorPresentation_ == EditorPresentation::QuickOverlay &&
            editActiveTool_ == fasticc::EditTool::CropTransform,
            L"Quick C enters the lightweight crop presentation");
        check(QuickCropModeHintVisible(), L"Quick crop exposes its top mode hint");
        check(!editorRecoveryButton_ || !IsWindowVisible(editorRecoveryButton_),
            L"Quick Crop does not display the redundant Full Editor promotion button");
        check(editorToolAutoButton_ == fullToolBeforeQuick &&
            editorExitButton_ == fullExitBeforeQuick &&
            customCropConfirmButton_ == quickCropBeforeQuick,
            L"Quick C does not create Full editor or crop HWNDs");

        const auto quickCropRevision = editWorkspaceRuntime_.Session().Revision();
        const auto quickCropState = editWorkspaceRuntime_.Session().State();
        const std::size_t quickCropHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto cropMouse = [&](UINT message, float u, float v) {
            const auto image = DestinationRect();
            const int x = static_cast<int>(std::lround(image.left + (image.right-image.left)*u));
            const int y = static_cast<int>(std::lround(image.top + (image.bottom-image.top)*v));
            SendMessageW(hwnd_, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(x,y));
        };
        const auto wholeCrop = [&]() {
            return cropHasSelection_ && cropRectImage_.left == 0.0f && cropRectImage_.top == 0.0f &&
                cropRectImage_.right == currentImage_->width && cropRectImage_.bottom == currentImage_->height &&
                cropRotationDegrees_ == 0.0f;
        };
        cropHasSelection_ = false;
        cropMouse(WM_LBUTTONDOWN, 0.5f, 0.5f);
        cropMouse(WM_LBUTTONUP, 0.5f, 0.5f);
        check(wholeCrop(), L"Quick crop image click creates an exact full-image selection");
        cropMouse(WM_LBUTTONDBLCLK, 0.5f, 0.5f);
        cropMouse(WM_LBUTTONUP, 0.5f, 0.5f);
        check(IsCropMode() && wholeCrop(),
            L"double-clicking an empty crop canvas creates a full-image selection without prematurely exiting");
        cropRectImage_ = D2D1::RectF(currentImage_->width*0.25f, currentImage_->height*0.25f,
            currentImage_->width*0.75f, currentImage_->height*0.75f);
        cropRotationDegrees_ = 0.0f;
        cropAspectSelection_ = CropAspectPreset::Square;
        cropMouse(WM_LBUTTONDOWN, 0.5f, 0.5f);
        cropMouse(WM_LBUTTONUP, 0.5f, 0.5f);
        check(wholeCrop() && CropAspectPresetIsSelected(CropAspectPreset::Original),
            L"click inside an existing unrotated crop restores the full image and its aspect");
        cropRectImage_ = D2D1::RectF(currentImage_->width*0.25f, currentImage_->height*0.25f,
            currentImage_->width*0.75f, currentImage_->height*0.75f);
        cropRotationDegrees_ = 12.0f;
        cropAspectSelection_ = CropAspectPreset::Square;
        cropMouse(WM_LBUTTONDOWN, 0.5f, 0.5f);
        cropMouse(WM_MOUSEMOVE, 0.5f, 0.5f);
        cropMouse(WM_LBUTTONUP, 0.5f, 0.5f);
        check(wholeCrop() && CropAspectPresetIsSelected(CropAspectPreset::Original),
            L"click inside an existing rotated crop restores the full image and its aspect");
        cropHasSelection_ = false;
        cropAspectSelection_ = CropAspectPreset::Free;
        cropMouse(WM_LBUTTONDOWN, 0.2f, 0.2f);
        cropMouse(WM_MOUSEMOVE, 0.7f, 0.7f);
        cropMouse(WM_LBUTTONUP, 0.7f, 0.7f);
        check(cropHasSelection_ && cropDragMoved_ && !wholeCrop() &&
            cropRectImage_.right > cropRectImage_.left && cropRectImage_.bottom > cropRectImage_.top,
            L"real crop drag still creates a bounded selection rather than selecting the full image");
        const auto beforeHandle = cropRectImage_;
        cropMouse(WM_LBUTTONDOWN, beforeHandle.right/currentImage_->width,
            beforeHandle.bottom/currentImage_->height);
        cropMouse(WM_MOUSEMOVE, 0.8f, 0.8f);
        cropMouse(WM_LBUTTONUP, 0.8f, 0.8f);
        check(cropDragMoved_ && !wholeCrop() && cropRectImage_.right > beforeHandle.right &&
            cropRectImage_.bottom > beforeHandle.bottom,
            L"existing crop corner still resizes through the production pointer route");
        const auto beforeCaptureLoss = cropRectImage_;
        cropMouse(WM_LBUTTONDOWN, 0.5f, 0.5f);
        if (GetCapture() == hwnd_) ReleaseCapture();
        check(!wholeCrop() && cropRectImage_.right == beforeCaptureLoss.right &&
            cropRectImage_.bottom == beforeCaptureLoss.bottom,
            L"capture cancellation never turns an interrupted crop press into full-image selection");
        check(editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickCropHistory &&
            fasticc::HistoryEquivalent(quickCropState, CurrentEditSessionState()),
            L"crop selection gestures do not commit document history before confirmation");
        POINT cropWheelPoint{10, 60};
        ClientToScreen(hwnd_, &cropWheelPoint);
        const auto cropWheel = [&](int delta, bool control = true) {
            SendMessageW(hwnd_, WM_MOUSEWHEEL,
                MAKEWPARAM(control ? MK_CONTROL : 0, static_cast<WORD>(delta)),
                MAKELPARAM(cropWheelPoint.x, cropWheelPoint.y));
        };
        const auto cropRatio = [&]() {
            return (cropRectImage_.right - cropRectImage_.left) /
                (cropRectImage_.bottom - cropRectImage_.top);
        };
        const auto setFreeCrop = [&](float ratio) {
            const float h = std::min(static_cast<float>(currentImage_->height) * 0.4f,
                static_cast<float>(currentImage_->width) * 0.4f / ratio);
            const float cx = currentImage_->width * 0.5f;
            const float cy = currentImage_->height * 0.5f;
            cropRectImage_ = D2D1::RectF(cx - h * ratio * 0.5f, cy - h * 0.5f,
                cx + h * ratio * 0.5f, cy + h * 0.5f);
            cropHasSelection_ = true;
            cropAspectSelection_ = CropAspectPreset::Free;
            quickCropWheelRemainder_ = 0;
        };
        setFreeCrop(1.4f);
        const auto beforeRatioCrop = cropRectImage_;
        const float ratioZoomBefore = zoomTarget_;
        cropWheel(WHEEL_DELTA / 2);
        check(CropAspectPresetIsSelected(CropAspectPreset::Free) &&
            cropRectImage_.right == beforeRatioCrop.right,
            L"Quick crop partial Ctrl wheel waits for one full detent");
        cropWheel(WHEEL_DELTA / 2);
        check(CropAspectPresetIsSelected(CropAspectPreset::FourThree) &&
            std::fabs(cropRatio() - 4.0f / 3.0f) < 0.0001f && zoomTarget_ == ratioZoomBefore,
            L"Quick crop first Ctrl wheel snaps the actual selection to its nearest preset without zoom");
        const float oldArea = (beforeRatioCrop.right - beforeRatioCrop.left) *
            (beforeRatioCrop.bottom - beforeRatioCrop.top);
        check(std::fabs((cropRectImage_.left + cropRectImage_.right) -
                (beforeRatioCrop.left + beforeRatioCrop.right)) < 0.001f &&
            std::fabs((cropRectImage_.top + cropRectImage_.bottom) -
                (beforeRatioCrop.top + beforeRatioCrop.bottom)) < 0.001f &&
            std::fabs((cropRectImage_.right - cropRectImage_.left) *
                (cropRectImage_.bottom - cropRectImage_.top) - oldArea) < oldArea * 0.001f,
            L"Quick crop ratio snap preserves selection center and area");
        cropWheel(WHEEL_DELTA);
        check(std::fabs(cropRatio() - 1.5f) < 0.0001f,
            L"Quick crop next upward detent advances to a wider preset");
        cropWheel(-WHEEL_DELTA);
        check(CropAspectPresetIsSelected(CropAspectPreset::FourThree),
            L"Quick crop downward detent returns to the preceding preset");
        setFreeCrop(0.70f);
        cropWheel(-WHEEL_DELTA);
        check(CropAspectPresetIsSelected(CropAspectPreset::TwoThree),
            L"Quick crop first downward detent also snaps before stepping");
        cropWheel(-WHEEL_DELTA * 2);
        check(CropAspectPresetIsSelected(CropAspectPreset::NineSixteen),
            L"Quick crop multiple detents stop at the narrowest preset");
        setFreeCrop(1.0f);
        cropWheel(WHEEL_DELTA / 2);
        SendMessageW(hwnd_, WM_KEYUP, VK_CONTROL, 0);
        cropWheel(WHEEL_DELTA / 2);
        check(CropAspectPresetIsSelected(CropAspectPreset::Free),
            L"Quick crop Ctrl release clears fractional detents");
        cropWheel(WHEEL_DELTA / 2);
        check(CropAspectPresetIsSelected(CropAspectPreset::Square),
            L"Quick crop exact free selection matches before advancing");
        cropHasSelection_ = false;
        cropAspectSelection_ = CropAspectPreset::Free;
        cropWheel(WHEEL_DELTA);
        check(cropHasSelection_ && CropAspectIsLocked() &&
            std::fabs(cropRatio() - static_cast<float>(currentImage_->width) / currentImage_->height) < 0.0001f,
            L"Quick crop without a selection starts at the original image ratio");
        setFreeCrop(1.4f);
        ToggleCropAspectLock();
        HandleCropEscape();
        check(editWorkspaceRuntime_.Active() &&
            editorPresentation_ == EditorPresentation::QuickOverlay &&
            editActiveTool_ == fasticc::EditTool::CropTransform &&
            !cropHasSelection_,
            L"Crop overlay local cancellation clears selection without changing its ratio");
        cropMouse(WM_LBUTTONDOWN, 0.08f, 0.12f);
        cropMouse(WM_MOUSEMOVE, 0.28f, 0.44f);
        cropMouse(WM_LBUTTONUP, 0.28f, 0.44f);
        check(cropHasSelection_ && std::fabs(cropRatio() - 1.4f) < 0.001f,
            L"redrawing a crop after Esc keeps the previously locked selection ratio");
        check(editWorkspaceRuntime_.Session().Revision() == quickCropRevision &&
            HistoryEquivalent(quickCropState, editWorkspaceRuntime_.Session().State()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickCropHistory,
            L"Quick crop ratio gestures change only the pending overlay without history or commit");
        cropHasSelection_ = false;
        HandleKey(VK_RETURN);
        check(!editWorkspaceRuntime_.Active() && !editWorkspaceRuntime_.SaveBusy(),
            L"Quick C unchanged confirmation exits without a save");
        EnterQuickCrop();
        check(QuickCropModeHintVisible(), L"Quick C can be reentered after unchanged confirmation");
        HandleKey(VK_ESCAPE);
        check(!QuickCropModeHintVisible(), L"Quick C Escape exits and retires the top mode hint");
        check(!editWorkspaceRuntime_.Active() &&
            editorPresentation_ == EditorPresentation::Browse &&
            !editWorkspaceRuntime_.Session().Active() &&
            editorToolAutoButton_ == fullToolBeforeQuick &&
            editorExitButton_ == fullExitBeforeQuick &&
            customCropConfirmButton_ == quickCropBeforeQuick,
            L"clean Quick C cancel returns to browse without creating Full HWNDs");

        // S owns the same Session but exposes only its resize Inspector.
        SetFocus(hwnd_);
        ExecuteShortcutAction(fasticc::ShortcutAction::QuickResize, 'S');
        check(QuickResizeInspectorVisible() && editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize &&
            editorToolAutoButton_ == fullToolBeforeQuick && !IsWindowVisible(transformTabCropButton_) &&
            !IsWindowVisible(transformTabFixedSizeButton_) && !IsWindowVisible(transformTabExpandButton_),
            L"Quick S opens only resize without allocating the Full tool rail or displaying mode tabs");
        check(!editWorkspaceRuntime_.Session().HasUnsavedChanges() && !HasEditorTransientAction(),
            L"Quick S starts with an unchanged clean baseline");
        HandleKey(VK_RETURN);
        check(!editWorkspaceRuntime_.Active() && !editWorkspaceRuntime_.SaveBusy(),
            L"Quick S unchanged confirmation returns to browse without queueing a save");
        EnterQuickResize();
        check(QuickResizeInspectorVisible(), L"Quick S can be reentered after unchanged confirmation");
        if (QuickResizeInspectorVisible()) {
            const auto historyBefore = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
            const auto revisionBefore = editWorkspaceRuntime_.Session().Revision();
            const auto widthBefore = editorTransformResizeWidthPx_;
            const auto heightBefore = editorTransformResizeHeightPx_;
            check(SetValidatedTransformResize(widthBefore > 2u ? widthBefore - 1u : widthBefore + 1u,
                    heightBefore, EffectiveEditDpi()), L"Quick S accepts a valid target size");
            PreviewEditorCanvasTransform();
            check(editorCanvasTransformDraft_.has_value() &&
                editWorkspaceRuntime_.Session().CurrentHistoryIndex() == historyBefore &&
                editWorkspaceRuntime_.Session().Revision() == revisionBefore,
                L"Quick S preview is isolated from the confirmed Session");

            const auto clickSelectsAllQuickResizeValue = [this](HWND edit) {
                if (!edit || !IsWindow(edit)) return false;
                SetFocus(hwnd_);
                const LPARAM clickPoint = MAKELPARAM(Ui(8), Ui(12));
                SendMessageW(edit, WM_LBUTTONDOWN, MK_LBUTTON, clickPoint);
                SendMessageW(edit, WM_LBUTTONUP, 0, clickPoint);
                DWORD selectionStart = 1u;
                DWORD selectionEnd = 0u;
                SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&selectionStart),
                    reinterpret_cast<LPARAM>(&selectionEnd));
                return GetFocus() == edit && selectionStart == 0u &&
                    selectionEnd == static_cast<DWORD>(GetWindowTextLengthW(edit));
            };
            check(clickSelectsAllQuickResizeValue(transformResizeWidthEdit_) &&
                clickSelectsAllQuickResizeValue(transformResizeHeightEdit_),
                L"Quick S real width/height clicks select the entire numeric value");

            const bool resizeLockBeforeEnterTest = editorTransformResizeLocked_;
            editorTransformResizeLocked_ = false;
            const UINT enterWidth = editorTransformResizeWidthPx_ > 20u
                ? editorTransformResizeWidthPx_ - 20u : editorTransformResizeWidthPx_ + 20u;
            const UINT enterHeight = editorTransformResizeHeightPx_ > 20u
                ? editorTransformResizeHeightPx_ - 20u : editorTransformResizeHeightPx_ + 20u;
            const auto enterQuickResizeValue = [this, &clickSelectsAllQuickResizeValue,
                    revisionBefore, historyBefore](HWND edit, UINT controlId, UINT targetPx) {
                if (!clickSelectsAllQuickResizeValue(edit)) return false;
                const std::wstring value = FormatTransformValue(
                    targetPx, editorTransformUnit_, EffectiveEditDpi());
                SetWindowTextW(edit, value.c_str());
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(controlId, EN_CHANGE),
                    reinterpret_cast<LPARAM>(edit));
                SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
                SendMessageW(edit, WM_CHAR, L'\r', 0);
                SendMessageW(edit, WM_KEYDOWN, VK_RETURN,
                    static_cast<LPARAM>((std::uintptr_t{1} << 30u) | 1u));
                const auto& draft = editorCanvasTransformDraft_;
                const UINT actualDraftValue = controlId == kEditTransformResizeWidth
                    ? (draft ? draft->crop.resizeWidthPx : 0u)
                    : (draft ? draft->crop.resizeHeightPx : 0u);
                return GetFocus() == edit && QuickResizeInspectorVisible() &&
                    !editWorkspaceRuntime_.SaveBusy() && editorTransformPreviewActive_ &&
                    draft && draft->crop.HasResize() && actualDraftValue == targetPx &&
                    editWorkspaceRuntime_.Session().Revision() == revisionBefore &&
                    editWorkspaceRuntime_.Session().CurrentHistoryIndex() == historyBefore &&
                    !editWorkspaceRuntime_.Session().HasUnsavedChanges();
            };
            const bool widthEnterAppliedPreview = enterQuickResizeValue(
                transformResizeWidthEdit_, kEditTransformResizeWidth, enterWidth);
            const bool heightEnterAppliedPreview = enterQuickResizeValue(
                transformResizeHeightEdit_, kEditTransformResizeHeight, enterHeight);
            editorTransformResizeLocked_ = resizeLockBeforeEnterTest;
            UpdateToolbarState();
            check(widthEnterAppliedPreview && heightEnterAppliedPreview,
                L"Quick S width/height Enter submits the preview, consumes WM_CHAR and repeats, and never saves");

            SetFocus(hwnd_);
            editWorkspaceRuntime_.MarkSaveQueued();
            HandleKey(VK_RETURN);
            HandleKey(VK_ESCAPE);
            check(QuickResizeInspectorVisible() && editWorkspaceRuntime_.SaveBusy() &&
                editWorkspaceRuntime_.Session().Revision() == revisionBefore,
                L"Quick S SaveBusy blocks duplicate confirmation and cancellation");
            editWorkspaceRuntime_.MarkSaveFailed();
            HandleKey(VK_ESCAPE);
            check(!editWorkspaceRuntime_.Active() && !editWorkspaceRuntime_.Session().Active(),
                L"Quick S Escape discards only its uncommitted draft and exits");
        }

        // An explicit Full entry promotes the same live Session.  SaveBusy is
        // an owner-level barrier: it must reject promotion without resetting
        // the Quick presentation or its history, and the retry after the
        // barrier clears must create the Full controls once.
        check(EnterEditWorkspace(true) &&
            editorPresentation_ == EditorPresentation::QuickOverlay,
            L"direct Quick entry keeps the lightweight presentation");
        const auto* quickSessionOwner = &editWorkspaceRuntime_.Session();
        const auto quickSessionState = editWorkspaceRuntime_.Session().State();
        const auto quickSessionRevision = editWorkspaceRuntime_.Session().Revision();
        const std::size_t quickSessionHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        editWorkspaceRuntime_.MarkSaveQueued();
        HandleKey(VK_ESCAPE);
        HandleKey(VK_RETURN);
        check(editWorkspaceRuntime_.Active() && editWorkspaceRuntime_.SaveBusy() &&
            editorPresentation_ == EditorPresentation::QuickOverlay &&
            editWorkspaceRuntime_.Session().Revision() == quickSessionRevision,
            L"SaveBusy Quick ignores Esc and Enter without cancelling its owner");
        check(!EnterEditWorkspace() &&
            editorPresentation_ == EditorPresentation::QuickOverlay &&
            editWorkspaceRuntime_.Session().Revision() == quickSessionRevision &&
            HistoryEquivalent(quickSessionState, editWorkspaceRuntime_.Session().State()),
            L"SaveBusy rejects Quick to Full promotion without state loss");
        editWorkspaceRuntime_.MarkSaveFailed();
        check(EnterEditWorkspace() && FullEditorVisible() &&
            &editWorkspaceRuntime_.Session() == quickSessionOwner &&
            editWorkspaceRuntime_.Session().Revision() == quickSessionRevision &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickSessionHistory &&
            HistoryEquivalent(quickSessionState, editWorkspaceRuntime_.Session().State()) &&
            editorToolAutoButton_ && editorExitButton_,
            L"Full promotion reuses the same Session and lazily creates controls");
        check(!QuickCropModeHintVisible(), L"Full editor does not retain the quick crop mode hint");
        check(editActiveTool_ == fasticc::EditTool::ColorAdjustment && editorInspectorVisible_ &&
            IsWindowVisible(editorColorExposureButton_),
            L"Full entry without an explicit quick tool selects color adjustment and shows its parameters");

        // Exercise the real owner-draw path for the six newly-added inspector
        // controls on a private compatible DC.  This catches an ID falling
        // through DrawOwnerButton without changing the visible window.
        const std::array<std::pair<UINT, HWND>, 7> newInspectorButtons{{
            {kEditorColorVibrance, editorColorVibranceButton_},
            {kEditorEffectsTexture, editorEffectsTextureButton_},
            {kEditorEffectsClarity, editorEffectsClarityButton_},
            {kEditorEffectsDehaze, editorEffectsDehazeButton_},
            {kEditorEffectsVignette, editorEffectsVignetteButton_},
            {kEditorEffectsGrain, editorEffectsGrainButton_},
            {kEditorEffectsGrainSize, editorEffectsGrainSizeButton_}}};
        HDC drawScreenDc = hwnd_ ? GetDC(hwnd_) : nullptr;
        HDC drawMemoryDc = drawScreenDc ? CreateCompatibleDC(drawScreenDc) : nullptr;
        HBITMAP drawBitmap = drawScreenDc ? CreateCompatibleBitmap(drawScreenDc, Ui(90), Ui(kButtonSize)) : nullptr;
        HGDIOBJ drawOldBitmap = nullptr;
        bool ownerDrawsNewInspector = drawScreenDc && drawMemoryDc && drawBitmap;
        if (ownerDrawsNewInspector) {
            drawOldBitmap = SelectObject(drawMemoryDc, drawBitmap);
            for (const auto& [id, control] : newInspectorButtons) {
                DRAWITEMSTRUCT item{};
                item.CtlID = id;
                item.hwndItem = control;
                item.hDC = drawMemoryDc;
                item.rcItem = RECT{0, 0, Ui(90), Ui(kButtonSize)};
                ownerDrawsNewInspector = ownerDrawsNewInspector && DrawOwnerButton(&item);
            }

            // Fit is a one-shot view action, so its background should match
            // Save Copy even when the camera is already fitted. Test the actual
            // renderer in normal, hovered and pressed states.
            const bool fitBeforeDraw = fitMode_;
            const HWND hoverBeforeDraw = hoveredButton_;
            bool fitMatchesAction = true;
            std::array<COLORREF, 3> actionFeedbackSamples{{CLR_INVALID, CLR_INVALID, CLR_INVALID}};
            for (bool fitted : {false, true}) {
                fitMode_ = fitted;
                for (int feedback = 0; feedback < 3; ++feedback) {
                    const auto sampleActionBackground = [&](UINT id, HWND control) -> COLORREF {
                        hoveredButton_ = feedback == 1 ? control : nullptr;
                        DRAWITEMSTRUCT item{};
                        item.CtlID = id;
                        item.hwndItem = control;
                        item.hDC = drawMemoryDc;
                        item.itemState = feedback == 2 ? ODS_SELECTED : 0u;
                        item.rcItem = RECT{0, 0, Ui(40), Ui(kButtonSize)};
                        if (!DrawOwnerButton(&item)) return CLR_INVALID;
                        return GetPixel(drawMemoryDc, Ui(4), Ui(kButtonSize / 2));
                    };
                    const COLORREF fitBackground = sampleActionBackground(kEditorFit, editorFitButton_);
                    const COLORREF actionBackground = sampleActionBackground(kEditorSaveCopy, editorSaveCopyButton_);
                    actionFeedbackSamples[static_cast<std::size_t>(feedback)] = actionBackground;
                    fitMatchesAction = fitMatchesAction && fitBackground != CLR_INVALID &&
                        fitBackground == actionBackground;
                }
            }
            const auto sampleToolBackground = [&](UINT id, HWND control) -> COLORREF {
                hoveredButton_ = nullptr;
                DRAWITEMSTRUCT item{};
                item.CtlID = id;
                item.hwndItem = control;
                item.hDC = drawMemoryDc;
                item.rcItem = RECT{0, 0, Ui(40), Ui(kButtonSize)};
                if (!DrawOwnerButton(&item)) return CLR_INVALID;
                return GetPixel(drawMemoryDc, Ui(4), Ui(kButtonSize / 2));
            };
            const COLORREF activeToolBackground = sampleToolBackground(kEditorToolColor, editorToolColorButton_);
            const COLORREF idleToolBackground = sampleToolBackground(kEditorToolMask, editorToolMaskButton_);
            fitMode_ = fitBeforeDraw;
            hoveredButton_ = hoverBeforeDraw;
            check(fitMatchesAction &&
                actionFeedbackSamples[0] != actionFeedbackSamples[1] &&
                actionFeedbackSamples[1] != actionFeedbackSamples[2] &&
                activeToolBackground != CLR_INVALID && idleToolBackground != CLR_INVALID &&
                activeToolBackground != idleToolBackground,
                L"Fit and rail tools render distinct active/hover/press surface feedback");
        }
        if (drawOldBitmap) SelectObject(drawMemoryDc, drawOldBitmap);
        if (drawBitmap) DeleteObject(drawBitmap);
        if (drawMemoryDc) DeleteDC(drawMemoryDc);
        if (drawScreenDc) ReleaseDC(hwnd_, drawScreenDc);
        check(ownerDrawsNewInspector,
            L"new color/effects inspector controls all use the production owner-draw path");

        // Check the actual UI -> Session mapping, rather than testing only
        // ColorAdjustmentState assignments in the pixel-algorithm tests.
        struct ColorControlCase {
            EditorParameterKind kind;
            float fasticc::ColorAdjustmentState::* member;
        };
        const std::array<ColorControlCase, 17> colorControls{{
            {EditorParameterKind::Exposure, &fasticc::ColorAdjustmentState::exposureEv},
            {EditorParameterKind::Contrast, &fasticc::ColorAdjustmentState::contrast},
            {EditorParameterKind::Highlights, &fasticc::ColorAdjustmentState::highlights},
            {EditorParameterKind::Shadows, &fasticc::ColorAdjustmentState::shadows},
            {EditorParameterKind::Temperature, &fasticc::ColorAdjustmentState::temperature},
            {EditorParameterKind::Tint, &fasticc::ColorAdjustmentState::tint},
            {EditorParameterKind::Vibrance, &fasticc::ColorAdjustmentState::vibrance},
            {EditorParameterKind::Saturation, &fasticc::ColorAdjustmentState::saturation},
            {EditorParameterKind::Hue, &fasticc::ColorAdjustmentState::hslHueDegrees},
            {EditorParameterKind::HslSaturation, &fasticc::ColorAdjustmentState::hslSaturation},
            {EditorParameterKind::Lightness, &fasticc::ColorAdjustmentState::hslLightness},
            {EditorParameterKind::Texture, &fasticc::ColorAdjustmentState::texture},
            {EditorParameterKind::Clarity, &fasticc::ColorAdjustmentState::clarity},
            {EditorParameterKind::Dehaze, &fasticc::ColorAdjustmentState::dehaze},
            {EditorParameterKind::Vignette, &fasticc::ColorAdjustmentState::vignette},
            {EditorParameterKind::Grain, &fasticc::ColorAdjustmentState::grain},
            {EditorParameterKind::GrainSize, &fasticc::ColorAdjustmentState::grainSize}}};
        const auto mappingBefore = CurrentEditSessionState();
        for (const auto& item : colorControls) {
            editWorkspaceRuntime_.Session().State() = mappingBefore;
            const float value = item.kind == EditorParameterKind::Exposure ? 0.5f : 30.0f;
            SetEditorParameterValue(item.kind, value, false);
            auto expected = mappingBefore;
            expected.color.*item.member = value;
            const HWND control = EditorControlForParameter(item.kind);
            const auto& widgets = editorParameterWidgets_[static_cast<std::size_t>(item.kind)];
            wchar_t displayedValue[64]{};
            GetWindowTextW(widgets.value, displayedValue, static_cast<int>(std::size(displayedValue)));
            check(control && EditorParameterForControl(control) == item.kind &&
                EditorParameterValue(item.kind) == value &&
                std::wstring(displayedValue) == (item.kind == EditorParameterKind::Exposure ? L"0.5" : L"30") &&
                PersistentEquivalent(expected, CurrentEditSessionState()),
                L"color control maps exactly to its Session parameter and displays the expected precision");
        }
        editWorkspaceRuntime_.Session().State() = mappingBefore;
        editorParameterScrubChanged_ = false;
        UpdateEditorControlTexts();

        // Native EDIT focus notifications travel through the production command
        // dispatcher. They must not be treated as toolbar clicks that return
        // focus to the Viewer before the user can type a crop dimension.
        editActiveTool_ = fasticc::EditTool::CropTransform;
        EnsureCustomCropControls();
        LayoutToolbarButtons();
        UpdateToolbarState();
        for (HWND dimension : {cropPixelWidthEdit_, cropPixelHeightEdit_}) {
            SetFocus(dimension);
            check(GetFocus() == dimension && IsTextEntryFocused(),
                L"Full crop dimension retains native EN_SETFOCUS");
            SendMessageW(dimension, EM_SETSEL, 0, -1);
            SendMessageW(dimension, WM_CHAR, L'3', 1);
            wchar_t dimensionText[8]{};
            GetWindowTextW(dimension, dimensionText, static_cast<int>(std::size(dimensionText)));
            check(GetFocus() == dimension && std::wstring(dimensionText) == L"3" && cropHasSelection_,
                L"Full crop native typing retains focus and updates pending selection");
            SetWindowTextW(dimension, L"");
            SetFocus(hwnd_);
            GetWindowTextW(dimension, dimensionText, static_cast<int>(std::size(dimensionText)));
            check(dimensionText[0] != L'\0' && GetFocus() == hwnd_,
                L"Full crop invalid empty input normalizes on native blur");
        }
        const auto dimensionSourceImage = currentImage_;
        const auto dimensionSourceRect = cropRectImage_;
        const bool dimensionSourceHasSelection = cropHasSelection_;
        const float dimensionSourceRotation = cropRotationDegrees_;
        const auto dimensionSourceAspect = cropAspectSelection_;
        const auto setDimensionText = [&](HWND edit, const wchar_t* value) {
            const bool wasUpdating = cropUpdatingDimensionsInput_;
            cropUpdatingDimensionsInput_ = true;
            SetWindowTextW(edit, value);
            cropUpdatingDimensionsInput_ = wasUpdating;
        };
        const auto cropFitsDimensionSource = [&]() {
            const auto dimensions = CropSelectionLogicalDimensions();
            return cropHasSelection_ && cropRectImage_.left >= 0.0f && cropRectImage_.top >= 0.0f &&
                cropRectImage_.right <= currentImage_->width && cropRectImage_.bottom <= currentImage_->height &&
                dimensions.width == dimensions.height;
        };

        currentImage_ = std::make_shared<DecodedImage>();
        currentImage_->width = 1000u;
        currentImage_->height = 500u;
        cropHasSelection_ = true;
        cropRotationDegrees_ = 0.0f;
        cropRectImage_ = D2D1::RectF(100.0f, 50.0f, 700.0f, 450.0f);
        cropAspectSelection_ = CropAspectPreset::Square;
        setDimensionText(cropPixelWidthEdit_, L"800");
        ReadCropWidthInput(false);
        check(cropFitsDimensionSource() &&
            CropSelectionLogicalDimensions().width == 500u,
            L"locked crop width fits both dimensions at image bounds");

        currentImage_ = std::make_shared<DecodedImage>();
        currentImage_->width = 500u;
        currentImage_->height = 1000u;
        cropRectImage_ = D2D1::RectF(50.0f, 100.0f, 450.0f, 700.0f);
        cropAspectSelection_ = CropAspectPreset::Square;
        setDimensionText(cropPixelHeightEdit_, L"800");
        ReadCropHeightInput(false);
        check(cropFitsDimensionSource() &&
            CropSelectionLogicalDimensions().height == 500u,
            L"locked crop height fits both dimensions at image bounds");

        currentImage_ = std::make_shared<DecodedImage>();
        currentImage_->width = 1000u;
        currentImage_->height = 500u;
        cropRectImage_ = D2D1::RectF(100.0f, 50.0f, 700.0f, 450.0f);
        cropAspectSelection_ = CropAspectPreset::Free;
        ToggleCropAspectLock();
        const auto* lockedCurrent = std::get_if<CropAspectLockedCurrentRatio>(&cropAspectSelection_);
        check(lockedCurrent && std::fabs(lockedCurrent->ratio - 1.5) < 0.0001,
            L"crop lock captures the current selection ratio");
        setDimensionText(cropPixelWidthEdit_, L"700");
        ReadCropWidthInput(false);
        check(CropSelectionLogicalDimensions().width == 700u &&
            CropSelectionLogicalDimensions().height == 467u,
            L"locked current crop ratio survives dimension input to the nearest logical pixel");

        cropAspectSelection_ = CropAspectPreset::Square;
        cropRectImage_ = D2D1::RectF(100.0f, 50.0f, 700.0f, 450.0f);
        const auto invalidBefore = cropRectImage_;
        setDimensionText(cropPixelWidthEdit_, L"999999999999999999999999999999");
        ReadCropWidthInput(false);
        check(cropRectImage_.left == invalidBefore.left && cropRectImage_.top == invalidBefore.top &&
            cropRectImage_.right == invalidBefore.right && cropRectImage_.bottom == invalidBefore.bottom,
            L"oversized crop input is rejected without changing the last selection");

        currentImage_ = std::make_shared<DecodedImage>();
        currentImage_->width = 1u;
        currentImage_->height = 500u;
        cropRectImage_ = D2D1::RectF(0.0f, 0.0f, 1.0f, 500.0f);
        cropAspectSelection_ = CropAspectPreset::Square;
        setDimensionText(cropPixelWidthEdit_, L"999999");
        ReadCropWidthInput(false);
        check(cropHasSelection_ && cropRectImage_.left == 0.0f && cropRectImage_.right == 1.0f &&
            cropRectImage_.top == 0.0f && cropRectImage_.bottom == 500.0f,
            L"one-pixel image edge rejects impossible crop input without invalid clamp");

        currentImage_ = std::make_shared<DecodedImage>();
        currentImage_->width = 1000u; currentImage_->height = 667u;
        currentImage_->outputWidth = 6000u; currentImage_->outputHeight = 4000u;
        cropRectImage_ = D2D1::RectF(0.0f, 0.0f, 1000.0f, 667.0f);
        cropAspectSelection_ = CropAspectPreset::Free;
        setDimensionText(cropPixelWidthEdit_, L"3001");
        ReadCropWidthInput(true);
        setDimensionText(cropPixelHeightEdit_, L"2003");
        ReadCropHeightInput(true);
        const auto proxyCrop = CropSelectionLogicalDimensions();
        check(proxyCrop.width == 3001u && proxyCrop.height == 2003u &&
            TransformEditCurrentValue(kEditCropWidth) == 3001.0 &&
            TransformEditCurrentValue(kEditCropHeight) == 2003.0,
            L"proxy crop input and scrub values use exact logical output pixels");

        currentImage_ = dimensionSourceImage;
        cropRectImage_ = dimensionSourceRect;
        cropHasSelection_ = dimensionSourceHasSelection;
        cropRotationDegrees_ = dimensionSourceRotation;
        cropAspectSelection_ = dimensionSourceAspect;
        UpdateCropDimensionsDisplay();
        check(editWorkspaceRuntime_.Session().Revision() == quickSessionRevision &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickSessionHistory,
            L"Full crop input draft does not create a Session checkpoint");
        cropHasSelection_ = false;
        const bool savedFit = fitMode_;
        const float savedZoom = actualZoom_, savedPanX = panX_, savedPanY = panY_;
        fitMode_ = true;
        editActiveTool_ = fasticc::EditTool::ColorAdjustment;
        const auto collapsedFit = CurrentViewportGeometry();
        editorInspectorVisible_ = true;
        LayoutToolbarButtons();
        const auto expandedFit = CurrentViewportGeometry();
        check(expandedFit.fitScale == collapsedFit.fitScale &&
            expandedFit.fitViewport.right == CurrentEditorShellLayout().inspector.left &&
            expandedFit.canvas.right == collapsedFit.canvas.right,
            L"Full fixed frame preserves the central opening when parameter content changes");
        SetFocus(editorColorExposureButton_);
        HandleCommand(kEditorInspector, BN_CLICKED, editorInspectorButton_);
        check(!editorInspectorVisible_ && !IsWindowVisible(editorColorExposureButton_) &&
            GetFocus() != editorColorExposureButton_ &&
            editWorkspaceRuntime_.Session().Revision() == quickSessionRevision &&
            CurrentViewportGeometry().canvas.right == expandedFit.canvas.right,
            L"Full inspector menu hides parameters and retires focus without mutating the Session or frame");
        HandleCommand(kEditorInspector, BN_CLICKED, editorInspectorButton_);
        check(editorInspectorVisible_ && IsWindowVisible(editorColorExposureButton_) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickSessionHistory,
            L"Full inspector menu shows parameters again without creating history");
        fitMode_ = false; actualZoom_ = 1.4f; panX_ = 27.0f; panY_ = -13.0f;
        const auto expandedCustom = CurrentViewportGeometry();
        editorInspectorVisible_ = false;
        const auto collapsedCustom = CurrentViewportGeometry();
        check(expandedCustom.scale == collapsedCustom.scale &&
            expandedCustom.destination.left == collapsedCustom.destination.left &&
            expandedCustom.destination.top == collapsedCustom.destination.top,
            L"Full inspector toggle preserves custom zoom and pan");
        const auto beforeFitNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        HandleCommand(kEditorFit, BN_CLICKED, editorFitButton_);
        check(fitMode_ && panX_ == 0.0f && panY_ == 0.0f &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeFitNode,
            L"Full editor Fit action restores the view without adding edit history");
        editorInspectorVisible_ = true;
        LayoutToolbarButtons();
        SetFocus(editorColorExposureButton_);
        ScrollEditorInspector(UiF(2000.0f));
        check(!IsWindowVisible(editorColorExposureButton_) && IsWindowVisible(editorColorResetButton_) &&
            GetFocus() != editorColorExposureButton_,
            L"Full inspector scrolling reaches the final parameter and retires hidden focus");
        fitMode_ = savedFit; actualZoom_ = savedZoom; panX_ = savedPanX; panY_ = savedPanY;

        // Full-editor regressions must use the real tool-selection and worker
        // owners.  Keep a complete semantic baseline so the temporary checks
        // below cannot change the older exit/quick-session assertions.
        const auto fullRegressionState = editWorkspaceRuntime_.Session().State();
        const auto fullRegressionRevision = editWorkspaceRuntime_.Session().Revision();
        const auto fullRegressionHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto fullRegressionNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const bool fullRegressionDirty = dirty_;
        const fasticc::EditTool fullRegressionTool = editActiveTool_;
        const auto pumpEditorMessages = [&]() {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        };
        const auto waitRestoreIdleForEditTest = [&](ULONGLONG timeoutMs) {
            const ULONGLONG deadline = GetTickCount64() + timeoutMs;
            while (GetTickCount64() < deadline) {
                pumpEditorMessages();
                DrainRestorePreviewCompletions();
                if (!editWorkspaceRuntime_.RestoreRequestActive()) return true;
                Sleep(5u);
            }
            pumpEditorMessages();
            DrainRestorePreviewCompletions();
            return !editWorkspaceRuntime_.RestoreRequestActive();
        };
        const auto closeThumbnailWallOverCurrentCanvas = [&]() {
            const auto image = currentImage_;
            const bool wasDirty = dirty_;
            const auto generation = imageLoad_.CurrentGeneration();
            const bool animations = settings_.uiAnimations;
            settings_.uiAnimations = false;
            HandleKey('F');
            const bool opened = normalThumbnailBrowserState_.visible &&
                !normalThumbnailBrowserState_.closing;
            if (opened) HandleKey('F');
            const bool returnedToCanvas = opened && !ThumbnailInputActive() &&
                currentImage_ == image && dirty_ == wasDirty && imageLoad_.CurrentGeneration() == generation;
            if (ThumbnailInputActive()) {
                normalThumbnailBrowserState_.Reset(true);
                UpdateToolbarState();
            }
            settings_.uiAnimations = animations;
            return returnedToCanvas;
        };
        const auto editedCanvasClosesThumbnailWall = [&](const std::shared_ptr<DecodedImage>& previous) {
            return waitRestoreIdleForEditTest(10000u) && currentImage_ && currentImage_ != previous &&
                currentImage_->editPreview && bitmap_ && !currentImageMatchesSource_ &&
                closeThumbnailWallOverCurrentCanvas();
        };

        // Each card reset must stay within its visible parameter group.
        SelectEditTool(fasticc::EditTool::ColorAdjustment);
        editorInspectorScrollOffset_ = 0.0f;
        LayoutToolbarButtons();
        auto& groupedColorSession = editWorkspaceRuntime_.Session();
        groupedColorSession.State().color.exposureEv = 1.5f;
        groupedColorSession.State().color.contrast = 14.0f;
        groupedColorSession.State().color.highlights = -9.0f;
        groupedColorSession.State().color.shadows = 27.0f;
        groupedColorSession.State().color.temperature = 23.0f;
        groupedColorSession.State().color.tint = -17.0f;
        groupedColorSession.State().color.saturation = 35.0f;
        groupedColorSession.State().color.vibrance = 42.0f;
        groupedColorSession.Checkpoint(L"card reset test setup");
        const auto groupedColorState = CurrentEditSessionState();
        RefreshEditSessionPreview();
        HandleKey('F');
        check(editWorkspaceRuntime_.Active() && !ThumbnailInputActive(),
            L"Full Color Adjustment keeps F inside the editor while its preview is pending");

        // Use the shared layout's actual header hit rectangle, then send the
        // same double-click message handled by the production window procedure.
        const auto groupedInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
        const auto basicLightingCard = std::find_if(groupedInspector.cards.begin(), groupedInspector.cards.end(),
            [](const auto& card) { return card.id == fasticc::EditorCardId::BasicLighting; });
        auto basicLightingHit = fasticc::EditorCardId::None;
        int basicLightingHitX = 0;
        int basicLightingHitY = 0;
        if (basicLightingCard != groupedInspector.cards.end()) {
            basicLightingHitX = static_cast<int>(std::lround(
                (basicLightingCard->headerHit.left + basicLightingCard->headerHit.right) * 0.5f));
            basicLightingHitY = static_cast<int>(std::lround(
                (basicLightingCard->headerHit.top + basicLightingCard->headerHit.bottom) * 0.5f));
            const auto resetBounds = fasticc::EditorCardResetBounds(*basicLightingCard);
            basicLightingHitX = static_cast<int>(std::lround((resetBounds.left + resetBounds.right) * 0.5f));
            basicLightingHitY = static_cast<int>(std::lround((resetBounds.top + resetBounds.bottom) * 0.5f));
            basicLightingHit = HitTestEditorCardReset(
                static_cast<float>(basicLightingHitX), static_cast<float>(basicLightingHitY));
        }
        check(basicLightingHit == fasticc::EditorCardId::BasicLighting,
            L"shared inspector header geometry resolves the Basic Lighting stable card ID");
        auto expectedBasicReset = groupedColorState;
        expectedBasicReset.color.exposureEv = 0.0f;
        expectedBasicReset.color.contrast = 0.0f;
        expectedBasicReset.color.highlights = 0.0f;
        expectedBasicReset.color.shadows = 0.0f;
        const auto historyBeforeHeaderReset = groupedColorSession.CurrentHistoryIndex();
        if (basicLightingHit == fasticc::EditorCardId::BasicLighting) {
            // Stage 3 exercises thumbnail selection before this fixture.
            // Let its production double-click suppression expire before the
            // independent Inspector gesture.
            const ULONGLONG now = GetTickCount64();
            if (now <= suppressViewportDoubleClickUntil_) {
                const auto remaining = static_cast<DWORD>(suppressViewportDoubleClickUntil_ - now + 1u);
                fasticc::AppendDiagnosticLog(L"EDIT_SESSION_TEST",
                    L"Waiting for thumbnail double-click suppression ms=" + std::to_wstring(remaining));
                Sleep(remaining);
                // Sleep can return before the coarse tick counter advances
                // beyond the inclusive suppression deadline.
                while (GetTickCount64() <= suppressViewportDoubleClickUntil_) Sleep(1u);
            }
            SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON,
                MAKELPARAM(basicLightingHitX, basicLightingHitY));
            SendMessageW(hwnd_, WM_LBUTTONUP, 0,
                MAKELPARAM(basicLightingHitX, basicLightingHitY));
        }
        check(basicLightingHit == fasticc::EditorCardId::BasicLighting &&
            PersistentEquivalent(expectedBasicReset, groupedColorSession.State()) &&
            groupedColorSession.CurrentHistoryIndex() == historyBeforeHeaderReset + 1u,
            L"card reset link single click resets the layout-hit group in one normal Session checkpoint");
        UndoEditSessionState();
        check(HistoryEquivalent(groupedColorState, groupedColorSession.State()),
            L"card reset link is undoable through DocumentSession");
        RedoEditSessionState();
        check(PersistentEquivalent(expectedBasicReset, groupedColorSession.State()) &&
            groupedColorSession.CurrentHistoryIndex() == historyBeforeHeaderReset + 1u,
            L"card-header reset Redo restores the exact layout-hit parameter group");
        UndoEditSessionState();
        check(HistoryEquivalent(groupedColorState, groupedColorSession.State()),
            L"card-header reset Undo restores the original color state after Redo");

        auto expectedCardReset = groupedColorState;
        expectedCardReset.color.temperature = 0.0f;
        expectedCardReset.color.tint = 0.0f;
        check(ResetEditorCardParameters(fasticc::EditorCardId::WhiteBalance) &&
            PersistentEquivalent(expectedCardReset, groupedColorSession.State()),
            L"White balance card reset preserves saturation and vibrance");
        UndoEditSessionState();
        check(HistoryEquivalent(groupedColorState, groupedColorSession.State()),
            L"White balance card reset is undoable");
        expectedCardReset = groupedColorState;
        expectedCardReset.color.saturation = 0.0f;
        expectedCardReset.color.vibrance = 0.0f;
        check(ResetEditorCardParameters(fasticc::EditorCardId::Saturation) &&
            PersistentEquivalent(expectedCardReset, groupedColorSession.State()),
            L"Saturation card reset preserves white balance and other color parameters");
        UndoEditSessionState();
        check(HistoryEquivalent(groupedColorState, groupedColorSession.State()),
            L"Saturation card reset is undoable");
        UndoEditSessionState();
        check(HistoryEquivalent(fullRegressionState, groupedColorSession.State()) &&
            groupedColorSession.CurrentHistoryNodeId() == fullRegressionNode && dirty_ == fullRegressionDirty,
            L"Card reset regression restores the original Session and history");

        // Full Annotation is not the legacy modal Redact owner.  In
        // particular redactSessionUsesDocument_ must stay false while the
        // production handler still commits the object into DocumentSession.
        SelectEditTool(fasticc::EditTool::Annotation);
        SetRedactTool(fasticc::RedactToolKind::Brush);
        const auto annotationBefore = CurrentEditSessionState();
        const auto annotationBeforeNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const std::size_t annotationCount = annotationBefore.annotation.objects.size();
        {
            const int savedSlider = ActiveRedactBrushSliderValue();
            SetRedactBrushDiameterPercent(74);
            const float fractionalRadius = redactBrushRadius_;
            SyncAnnotationEraserSizeText();
            CommitAnnotationEraserSizeInput();
            check(redactBrushRadius_ == fractionalRadius,
                L"Unchanged brush field preserves the precise slider radius on blur");
            SetWindowTextW(redactEraserSizeEdit_, L"7");
            CommitAnnotationEraserSizeInput();
            check(CurrentAnnotationDiameterPixels() == 7 &&
                std::abs(AnnotationBrushSourceDiameterFactor() * redactBrushRadius_ - 7.0) < 0.001 &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == annotationBeforeNode,
                L"Brush entry uses source pixel diameter without changing history");
            SetRedactBrushDiameterPercent(savedSlider);
        }
        redactGesturePoints_.clear();
        redactGesturePoints_.push_back({0.20f, 0.20f});
        redactGesturePoints_.push_back({0.65f, 0.65f});
        {
            auto draft=annotationBefore.annotation;
            check(BuildEditorAnnotationGesturePreviewState(draft) && draft.objects.size()==annotationCount+1u &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==annotationBeforeNode &&
                HistoryEquivalent(annotationBefore,CurrentEditSessionState()),
                L"Annotation drawing snapshot adds an object without touching live history");
        }
        {
            const auto savedTool=redactTool_;
            SetRedactTool(fasticc::RedactToolKind::Rectangle);
            redactGestureActive_=true;
            redactGestureStartVersion_=editWorkspaceRuntime_.Session().StateVersion();
            redactGesturePoints_={{0.20f,0.20f},{0.80f,0.80f}};
            auto validDraft=annotationBefore.annotation;
            const bool validPreview=BuildEditorAnnotationGesturePreviewState(validDraft);
            const auto stalePreview=editWorkspaceRuntime_.BeginRestoreRequest();
            pendingRestorePreviewToken_=stalePreview;
            editorAnnotationGesturePreviewActive_=true; // prior valid frame is in flight or presented
            redactGesturePoints_[1].u=redactGesturePoints_[0].u+0.25f/
                static_cast<float>((std::max)(1u,currentImage_->width));
            check(validPreview && editWorkspaceRuntime_.CanCommitRestore(stalePreview,editWorkspaceRuntime_.SourcePath()),
                L"valid rectangle draft can own its temporary preview request");
            QueueEditorAnnotationGesturePreview();
            check(!editorAnnotationGesturePreviewActive_ &&
                pendingRestorePreviewToken_.generation==0u &&
                !editWorkspaceRuntime_.CanCommitRestore(stalePreview,editWorkspaceRuntime_.SourcePath()) &&
                editorAnnotationGesturePreviewRestore_,
                L"invalid rectangle draft retires the older temporary preview request");
            PumpEditorAnnotationGesturePreview();
            ClearRedactGesture(false);
            SetRedactTool(savedTool);
            check(!editorAnnotationGesturePreviewRestore_ &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==annotationBeforeNode &&
                HistoryEquivalent(annotationBefore,CurrentEditSessionState()) &&
                waitRestoreIdleForEditTest(10000u),
                L"invalid rectangle preview restores the canonical frame without changing history");
            redactGesturePoints_={{0.20f,0.20f},{0.65f,0.65f}};
        }
        ApplyCurrentRedactGesture();
        check(IsRedactMode() && editActiveTool_ == fasticc::EditTool::Annotation &&
            !redactSessionUsesDocument_ &&
            CurrentEditSessionState().annotation.objects.size() == annotationCount + 1u &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != annotationBeforeNode && dirty_,
            L"Full Annotation selection commits a brush into DocumentSession without the legacy redact flag");
        const auto committedAnnotation = CurrentEditSessionState();
        const auto committedAnnotationNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const auto startAnnotationDraft = [this]() {
            redactGestureActive_=true;
            redactGestureStartVersion_=editWorkspaceRuntime_.Session().StateVersion();
            redactGesturePoints_={{0.30f,0.30f},{0.70f,0.70f}};
        };
        startAnnotationDraft();
        UndoEditSessionState();
        check(!redactGestureActive_ &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==committedAnnotationNode &&
            HistoryEquivalent(committedAnnotation,CurrentEditSessionState()),
            L"Full Annotation Undo during drawing cancels only the active draft");
        UndoEditSessionState();
        check(HistoryEquivalent(annotationBefore, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == annotationBeforeNode && !dirty_,
            L"Full Annotation next Undo restores the previous committed state");
        startAnnotationDraft();
        RedoEditSessionState();
        check(!redactGestureActive_ && editWorkspaceRuntime_.Session().CanRedo() &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==annotationBeforeNode &&
            HistoryEquivalent(annotationBefore,CurrentEditSessionState()),
            L"Full Annotation Redo during drawing cancels only the active draft");
        RedoEditSessionState();
        check(editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==committedAnnotationNode &&
            HistoryEquivalent(committedAnnotation,CurrentEditSessionState()),
            L"Full Annotation next Redo restores the committed brush");
        UndoEditSessionState();
        check(HistoryEquivalent(annotationBefore,CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==annotationBeforeNode && !dirty_,
            L"Full Annotation history regression returns to its original state");

        // Annotation object operations must remain in AnnotationState and use
        // the same DocumentSession checkpoints as the production handlers.
        const auto annotationInteractionBaseline = CurrentEditSessionState();
        const auto annotationInteractionBaselineNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const auto annotationToolBefore = redactTool_;
        const auto annotationEffectBefore = redactEffect_;
        const bool annotationMoveModeBefore = editorAnnotationMoveMode_;
        if (!HasErasableEditorAnnotations()) {
            SetEditorAnnotationEraser();
            UpdateToolbarState();
            check(!editorAnnotationEraserMode_ && redactEraserButton_ && !IsWindowEnabled(redactEraserButton_),
                L"Annotation eraser is disabled and cannot activate with empty content");
        }
        const auto addAnnotationFixture = [this](
            fasticc::RedactToolKind tool, std::initializer_list<fasticc::RedactPoint> points) {
            SetRedactTool(tool);
            redactGesturePoints_.assign(points.begin(), points.end());
            ApplyCurrentRedactGesture();
            redactGesturePoints_.clear();
        };
        addAnnotationFixture(fasticc::RedactToolKind::Brush, {{0.10f, 0.12f}, {0.20f, 0.22f}});
        const std::uint64_t annotationBrushId =
            CurrentEditSessionState().annotation.objects.back().id;
        addAnnotationFixture(fasticc::RedactToolKind::Rectangle, {{0.72f, 0.72f}, {0.32f, 0.32f}});
        const std::uint64_t annotationRectangleId =
            CurrentEditSessionState().annotation.objects.back().id;
        const auto& reverseRectangle = CurrentEditSessionState().annotation.objects.back();
        check(reverseRectangle.tool == fasticc::RedactToolKind::Rectangle &&
            reverseRectangle.points.size() >= 2u &&
            reverseRectangle.points.front().u > reverseRectangle.points.back().u &&
            reverseRectangle.points.front().v > reverseRectangle.points.back().v,
            L"Annotation rectangle preserves reverse-drag geometry");
        addAnnotationFixture(fasticc::RedactToolKind::Lasso,
            {{0.35f, 0.35f}, {0.65f, 0.35f}, {0.65f, 0.65f}, {0.35f, 0.65f}});
        const std::uint64_t annotationLassoId =
            CurrentEditSessionState().annotation.objects.back().id;
        check(annotationBrushId != 0u && annotationRectangleId != 0u &&
            annotationLassoId != 0u && annotationBrushId != annotationRectangleId &&
            annotationRectangleId != annotationLassoId &&
            CurrentEditSessionState().annotation.objects.size() ==
                annotationInteractionBaseline.annotation.objects.size() + 3u &&
            CurrentEditSessionState().annotation.objects.back().tool == fasticc::RedactToolKind::Lasso &&
            CurrentEditSessionState().annotation.objects.back().points.size() >= 3u,
            L"Annotation brush, rectangle, and lasso create independent consecutive objects");

        check(HitTestEditorAnnotation({0.50f, 0.50f}) == annotationLassoId,
            L"Annotation overlap hit testing selects the newest topmost object");
        // Pixel coverage, not just object identity: retain both ends of a cut
        // brush stroke, reject a repeated erasure, and carry its hole on move.
        {
            using namespace fasticc::annotation_raster;
            using P=fasticc::RedactPoint;
            constexpr UINT w=101u,h=101u;
            const float radius=0.02f;
            std::vector<P> stroke{{0.2f,0.5f},{0.8f,0.5f}};
            std::vector<P> cut{{0.5f,0.4f},{0.5f,0.6f}};
            std::vector<EraseStroke<P>> holes;
            check(EraseStrokeHits(Shape::Brush,stroke,w,h,radius,holes,cut,4.0f),
                L"Annotation eraser intersects the brush's actual covered pixels");
            holes.push_back(LocalEraseStroke(ErasureFrame(Shape::Brush,stroke,w,h,radius),cut,4.0f,w,h));
            std::vector<bool> coverage(w*h,false);
            VisitVisibleRows(Shape::Brush,stroke,w,h,radius,holes,ImageClip(w,h),[&](int y,int l,int r){
                for (int x=l;x<=r;++x) coverage[static_cast<std::size_t>(y)*w+x]=true;
                return false;
            });
            check(coverage[50u*w+20u] && coverage[50u*w+80u] && !coverage[50u*w+50u] &&
                !EraseStrokeHits(Shape::Brush,stroke,w,h,radius,holes,cut,4.0f),
                L"Annotation eraser retains both ends, cuts the middle, and repeated erase is a no-op");
            for (auto& p:stroke) p.v+=0.1f;
            const std::vector<P> movedCut{{0.5f,0.5f},{0.5f,0.7f}};
            check(!EraseStrokeHits(Shape::Brush,stroke,w,h,radius,holes,movedCut,4.0f),
                L"Annotation erasure follows object movement");
        }
        const auto eraserBefore = CurrentEditSessionState();
        const auto eraserBeforeNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const auto readVersion = editWorkspaceRuntime_.Session().StateVersion();
        check(EditorAnnotationById(annotationLassoId) != nullptr && HasErasableEditorAnnotations() &&
            editWorkspaceRuntime_.Session().StateVersion() == readVersion,
            L"Annotation read-only lookup and availability do not change Session version");
        SetEditorAnnotationEraser();
        check(editorAnnotationEraserMode_ && !editorAnnotationMoveMode_ && IsWindowEnabled(redactEraserButton_),
            L"Annotation eraser activates only with drawable objects");
        if (redactEraserSizeEdit_) {
            const auto sizeVersion=editWorkspaceRuntime_.Session().StateVersion();
            SetWindowTextW(redactEraserSizeEdit_,L"999");
            CommitAnnotationEraserSizeInput();
            check(editorAnnotationEraserDiameterPx_==200, L"Annotation numeric eraser size clamps upper bound");
            SetWindowTextW(redactEraserSizeEdit_,L"0");
            CommitAnnotationEraserSizeInput();
            check(editorAnnotationEraserDiameterPx_==1, L"Annotation numeric eraser size clamps lower bound");
            SetWindowTextW(redactEraserSizeEdit_,L"");
            CommitAnnotationEraserSizeInput();
            check(editorAnnotationEraserDiameterPx_==1, L"Annotation blank size restores last value");
            SetRedactBrushDiameterPercent(11);
            wchar_t sizeText[8]{};
            GetWindowTextW(redactEraserSizeEdit_,sizeText,static_cast<int>(std::size(sizeText)));
            check(std::wstring_view(sizeText)==L"12" && editWorkspaceRuntime_.Session().StateVersion()==sizeVersion &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId()==eraserBeforeNode,
                L"Annotation slider synchronizes numeric input without creating Session history");
        } else check(false,L"Annotation eraser numeric edit exists");
        const auto emptyPathVersion = editWorkspaceRuntime_.Session().StateVersion();
        ApplyEditorAnnotationEraseGesture({});
        check(editWorkspaceRuntime_.Session().StateVersion() == emptyPathVersion &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == eraserBeforeNode,
            L"Annotation empty eraser path is a true no-op");
        const auto gestureCenter = RedactPointToScreen({0.50f, 0.50f});
        const int eraserX = static_cast<int>(std::lround(gestureCenter.x));
        const int eraserY = static_cast<int>(std::lround(gestureCenter.y));
        BeginRedactGesture(eraserX, eraserY);
        UpdateRedactGesture(eraserX + std::max(1, Ui(1)), eraserY);
        check(redactGestureActive_ && !editorAnnotationEraserDragged_ &&
            redactGesturePoints_.size() == 1u && editorAnnotationEraserPendingIds_.size() == 2u,
            L"Annotation small pointer jitter remains a click with the same layer policy as drag");
        UpdateRedactGesture(static_cast<int>(std::floor(DestinationRect().left))-10, eraserY);
        check(editorAnnotationEraserOutside_ && editorAnnotationEraserPendingIds_.empty() &&
            editorAnnotationErasePaths_.empty(),
            L"Leaving the canvas before drag discards the initial erase point as well as its hits");
        ClearRedactGesture(false);
        check(editorAnnotationEraserPendingIds_.empty() &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == eraserBeforeNode,
            L"Annotation eraser cancel clears pending objects without history");
        BeginRedactGesture(eraserX, eraserY);
        const auto eraseViewport = ImageViewportRect();
        UpdateRedactGesture(eraseViewport.left - Ui(10), eraserY);
        EndRedactGesture(eraserX, eraserY);
        check(HistoryEquivalent(eraserBefore, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == eraserBeforeNode,
            L"Annotation eraser click leaving canvas is cancelled, no clamped edge hit");
        // A stale commit must not touch Session, even if its IDs still exist.
        const auto beforeStaleCommit = editWorkspaceRuntime_.Session().StateVersion();
        CommitEditorAnnotationEraseHits({annotationLassoId}, beforeStaleCommit ^ 1u);
        check(editWorkspaceRuntime_.Session().StateVersion() == beforeStaleCommit &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == eraserBeforeNode &&
            HistoryEquivalent(eraserBefore, CurrentEditSessionState()),
            L"Annotation eraser rejects stale pending IDs without mutation");
        BeginRedactGesture(eraserX, eraserY);
        const auto confirmedClickIds = editorAnnotationEraserPendingIds_;
        EndRedactGesture(eraserX, eraserY);
        check(confirmedClickIds.size() == 2u &&
            std::find(confirmedClickIds.begin(),confirmedClickIds.end(),annotationLassoId)!=confirmedClickIds.end() &&
            std::find(confirmedClickIds.begin(),confirmedClickIds.end(),annotationRectangleId)!=confirmedClickIds.end(),
            L"Annotation eraser click cuts all touched layers, just like drag");
        check(EditorAnnotationById(annotationLassoId) && !EditorAnnotationById(annotationLassoId)->erasures.empty() &&
            EditorAnnotationById(annotationRectangleId) && !EditorAnnotationById(annotationRectangleId)->erasures.empty() &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != eraserBeforeNode,
            L"Annotation click eraser cuts covered pixels on both overlapping objects");
        UndoEditSessionState();
        check(HistoryEquivalent(eraserBefore, CurrentEditSessionState()), L"Annotation eraser Undo restores exact state");
        RedoEditSessionState();
        check(EditorAnnotationById(annotationLassoId) && !EditorAnnotationById(annotationLassoId)->erasures.empty(),
            L"Annotation eraser Redo restores the same cutout");
        UndoEditSessionState();
        // The actual drag path must commit its preview IDs as one undo operation.
        SetEditorAnnotationEraser();
        const auto dragEnd = RedactPointToScreen({0.60f, 0.50f});
        const int dragX = static_cast<int>(std::lround(dragEnd.x));
        const int dragY = static_cast<int>(std::lround(dragEnd.y));
        BeginRedactGesture(eraserX, eraserY);
        UpdateRedactGesture(dragX, dragY);
        const auto dragIds = editorAnnotationEraserPendingIds_;
        check(editorAnnotationEraserDragged_ &&
            std::find(dragIds.begin(), dragIds.end(), annotationRectangleId) != dragIds.end() &&
            std::find(dragIds.begin(), dragIds.end(), annotationLassoId) != dragIds.end() &&
            HistoryEquivalent(eraserBefore, CurrentEditSessionState()),
            L"Annotation eraser drag queues a temporary snapshot without mutating Session");
        EndRedactGesture(dragX, dragY);
        check(!dragIds.empty() &&
            std::all_of(dragIds.begin(), dragIds.end(), [this](auto id) {
                const auto* object=EditorAnnotationById(id);return !object||!object->erasures.empty();
            }) && EditorAnnotationById(annotationRectangleId) && EditorAnnotationById(annotationLassoId),
            L"Annotation eraser drag cuts touched objects without deleting their untouched regions");
        UndoEditSessionState();
        check(HistoryEquivalent(eraserBefore, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == eraserBeforeNode,
            L"Annotation eraser drag is restored by a single Undo");
        SetRedactTool(fasticc::RedactToolKind::Lasso);

        // Re-selecting the active drawing tool while object mode is enabled must
        // leave move mode and clear stale selection, even though the tool kind
        // itself does not change.
        editorAnnotationMoveMode_ = true;
        editorAnnotationSelectedId_ = annotationLassoId;
        const auto sameDrawingTool = redactTool_;
        SetRedactTool(sameDrawingTool);
        check(!editorAnnotationMoveMode_ && editorAnnotationSelectedId_ == 0u &&
            redactTool_ == sameDrawingTool,
            L"Annotation re-selecting the current drawing tool exits move mode and clears selection");

        const auto annotationCaptionChecked = [this](HWND control) {
            if (!control) return false;
            const auto spec = BuildToolbarPresentationSpec();
            const auto id = static_cast<UINT>(GetDlgCtrlID(control));
            for (const auto& button : spec.buttons) if (button.id == id) return button.checked;
            return false;
        };
        check(annotationCaptionChecked(redactLassoButton_) &&
            !annotationCaptionChecked(redactRectButton_) &&
            !annotationCaptionChecked(redactBrushButton_) &&
            !annotationCaptionChecked(editorAnnotationMoveButton_),
            L"Annotation draw mode displays only the active drawing tool");
        editorAnnotationMoveMode_ = true;
        UpdateAnnotationToolButtonCaptions();
        // Exercise the inspector lookup too, which previously restored a stale
        // checkmark on the last drawing tool after the mode switched to Move.
        EditorControlForInspectorAction(fasticc::EditorInspectorActionId::AnnotationLasso);
        EditorControlForInspectorAction(fasticc::EditorInspectorActionId::AnnotationMove);
        check(annotationCaptionChecked(editorAnnotationMoveButton_) &&
            !annotationCaptionChecked(redactRectButton_) &&
            !annotationCaptionChecked(redactBrushButton_) &&
            !annotationCaptionChecked(redactLassoButton_),
            L"Annotation object move mode displays no selected drawing tool");
        if (tooltipWindow_ && redactLassoButton_) {
            const auto countBefore = SendMessageW(tooltipWindow_, TTM_GETTOOLCOUNT, 0, 0);
            for (int repeat = 0; repeat < 4; ++repeat) {
                EditorControlForInspectorAction(fasticc::EditorInspectorActionId::AnnotationLasso);
                EditorControlForInspectorAction(fasticc::EditorInspectorActionId::AnnotationMove);
            }
            const auto countAfter = SendMessageW(tooltipWindow_, TTM_GETTOOLCOUNT, 0, 0);
            wchar_t tooltipText[256]{};
            TOOLINFOW info{};
            info.cbSize = sizeof(info);
            info.hwnd = GetParent(redactLassoButton_);
            info.uId = reinterpret_cast<UINT_PTR>(redactLassoButton_);
            const bool registered = SendMessageW(tooltipWindow_, TTM_GETTOOLINFOW, 0,
                reinterpret_cast<LPARAM>(&info)) != 0;
            info.lpszText = tooltipText;
            SendMessageW(tooltipWindow_, TTM_GETTEXTW, std::size(tooltipText), reinterpret_cast<LPARAM>(&info));
            check(registered && countBefore == countAfter &&
                std::wstring_view(tooltipText).find(L"套索") != std::wstring_view::npos,
                L"Annotation tooltip relayout retains a single registered tool and its text");
        } else {
            check(false, L"Annotation tooltip controls exist for regression verification");
        }
        const D2D1_POINT_2F lassoCenterScreen = RedactPointToScreen({0.50f, 0.50f});
        const POINT lassoCenter{static_cast<LONG>(std::lround(lassoCenterScreen.x)),
            static_cast<LONG>(std::lround(lassoCenterScreen.y))};
        const auto* lassoBeforeMove = EditorAnnotationById(annotationLassoId);
        const fasticc::RedactPoint lassoPointBeforeMove =
            lassoBeforeMove && !lassoBeforeMove->points.empty()
                ? lassoBeforeMove->points.front() : fasticc::RedactPoint{};
        BeginEditorAnnotationMove(lassoCenter.x, lassoCenter.y);
        const bool annotationSelected = editorAnnotationSelectedId_ == annotationLassoId &&
            editorAnnotationMoveActive_;
        ConfirmEditorAnnotationMove();
        const auto moveHistoryNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        BeginEditorAnnotationMove(lassoCenter.x, lassoCenter.y);
        UpdateEditorAnnotationMove(lassoCenter.x + Ui(16), lassoCenter.y + Ui(12));
        ConfirmEditorAnnotationMove();
        const auto* lassoAfterMove = EditorAnnotationById(annotationLassoId);
        const bool annotationMoved = lassoAfterMove && !lassoAfterMove->points.empty() &&
            (std::fabs(lassoAfterMove->points.front().u - lassoPointBeforeMove.u) > 0.0001f ||
             std::fabs(lassoAfterMove->points.front().v - lassoPointBeforeMove.v) > 0.0001f);
        check(annotationSelected && annotationMoved &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != moveHistoryNode,
            L"Annotation object selection and move checkpoint through DocumentSession");
        UndoEditSessionState();
        const auto* lassoAfterMoveUndo = EditorAnnotationById(annotationLassoId);
        check(lassoAfterMoveUndo && !lassoAfterMoveUndo->points.empty() &&
            std::fabs(lassoAfterMoveUndo->points.front().u - lassoPointBeforeMove.u) < 0.0001f &&
            std::fabs(lassoAfterMoveUndo->points.front().v - lassoPointBeforeMove.v) < 0.0001f,
            L"Annotation move Undo restores original object coordinates");
        RedoEditSessionState();
        const auto* lassoAfterMoveRedo = EditorAnnotationById(annotationLassoId);
        check(lassoAfterMoveRedo && !lassoAfterMoveRedo->points.empty() &&
            (std::fabs(lassoAfterMoveRedo->points.front().u - lassoPointBeforeMove.u) > 0.0001f ||
             std::fabs(lassoAfterMoveRedo->points.front().v - lassoPointBeforeMove.v) > 0.0001f),
            L"Annotation move Redo reapplies object coordinates");

        // Exercise the production resize targets, cancellation and one-node history.
        if (const auto* resizeObject = EditorAnnotationById(annotationLassoId)) {
            const auto resizeBefore = CurrentEditSessionState();
            const auto resizeBeforeNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
            const auto resizeBoundsBefore = fasticc::annotation_geometry::PointBounds(resizeObject->points);
            const auto resizeHandles = EditorAnnotationResizeHandles(*resizeObject);
            const auto resizeRight = std::find_if(resizeHandles.begin(), resizeHandles.end(), [](const auto& h) {
                return h.direction == fasticc::annotation_geometry::Right;
            });
            check(resizeRight != resizeHandles.end(), L"Annotation selected lasso exposes a right resize handle");
            if (resizeRight != resizeHandles.end()) {
                const int rx = static_cast<int>(std::lround(resizeRight->x));
                const int ry = static_cast<int>(std::lround(resizeRight->y));
                BeginEditorAnnotationMove(rx, ry);
                check(editorAnnotationResizeHandle_ == fasticc::annotation_geometry::Right &&
                    editorAnnotationSelectedId_ == annotationLassoId,
                    L"Annotation resize handle takes precedence over underlying objects");
                UpdateEditorAnnotationMove(rx - Ui(12), ry);
                CancelEditorAnnotationMove();
                check(HistoryEquivalent(resizeBefore, CurrentEditSessionState()) &&
                    editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == resizeBeforeNode,
                    L"Annotation cancelled resize restores geometry without adding history");
                BeginEditorAnnotationMove(rx, ry);
                UpdateEditorAnnotationMove(rx - Ui(12), ry);
                ConfirmEditorAnnotationMove();
                const auto* afterResize = EditorAnnotationById(annotationLassoId);
                if (afterResize) {
                    const auto boundsAfterResize = fasticc::annotation_geometry::PointBounds(afterResize->points);
                    check(boundsAfterResize.Width() < resizeBoundsBefore.Width() &&
                        std::fabs(boundsAfterResize.left - resizeBoundsBefore.left) < 0.0001f &&
                        editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != resizeBeforeNode,
                        L"Annotation resize keeps the opposite edge fixed and checkpoints once");
                } else check(false, L"Annotation resize preserves the selected object ID");
                const auto resizeAfter = CurrentEditSessionState();
                if (editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != resizeBeforeNode) {
                    UndoEditSessionState();
                    check(HistoryEquivalent(resizeBefore, CurrentEditSessionState()) &&
                        editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == resizeBeforeNode,
                        L"Annotation one Undo restores resize baseline");
                    RedoEditSessionState();
                    check(HistoryEquivalent(resizeAfter, CurrentEditSessionState()),
                        L"Annotation Redo restores resized geometry");
                    UndoEditSessionState();
                }
            }
        } else check(false, L"Annotation resize fixture object exists");
        const auto effectHistoryNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        SetEditorAnnotationEffect(fasticc::RedactEffectKind::Blur);
        const auto* lassoAfterEffect = EditorAnnotationById(annotationLassoId);
        check(lassoAfterEffect && lassoAfterEffect->effect == fasticc::RedactEffectKind::Blur &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != effectHistoryNode,
            L"Annotation effect change updates the selected object and Session history");
        UndoEditSessionState();
        const auto* lassoAfterEffectUndo = EditorAnnotationById(annotationLassoId);
        check(lassoAfterEffectUndo && lassoAfterEffectUndo->effect != fasticc::RedactEffectKind::Blur,
            L"Annotation effect Undo restores the previous object effect");
        RedoEditSessionState();
        const auto* lassoAfterEffectRedo = EditorAnnotationById(annotationLassoId);
        check(lassoAfterEffectRedo && lassoAfterEffectRedo->effect == fasticc::RedactEffectKind::Blur,
            L"Annotation effect Redo reapplies the selected object effect");

        const std::size_t selectedDeleteCount = CurrentEditSessionState().annotation.objects.size();
        SendMessageW(hwnd_, WM_COMMAND,
            MAKEWPARAM(kEditorAnnotationDeleteLast, BN_CLICKED),
            reinterpret_cast<LPARAM>(editorAnnotationDeleteLastButton_));
        check(CurrentEditSessionState().annotation.objects.size() + 1u == selectedDeleteCount &&
            editorAnnotationSelectedId_ == 0u,
            L"Annotation delete removes the selected object and clears selection");
        UndoEditSessionState();
        check(CurrentEditSessionState().annotation.objects.size() == selectedDeleteCount,
            L"Annotation selected-object delete Undo restores the object");
        RedoEditSessionState();
        check(CurrentEditSessionState().annotation.objects.size() + 1u == selectedDeleteCount,
            L"Annotation selected-object delete Redo removes the object");

        const std::size_t lastDeleteCount = CurrentEditSessionState().annotation.objects.size();
        const std::uint64_t lastDeleteId = CurrentEditSessionState().annotation.objects.back().id;
        SendMessageW(hwnd_, WM_COMMAND,
            MAKEWPARAM(kEditorAnnotationDeleteLast, BN_CLICKED),
            reinterpret_cast<LPARAM>(editorAnnotationDeleteLastButton_));
        check(lastDeleteId != 0u &&
            CurrentEditSessionState().annotation.objects.size() + 1u == lastDeleteCount &&
            (CurrentEditSessionState().annotation.objects.empty() ||
             CurrentEditSessionState().annotation.objects.back().id != lastDeleteId),
            L"Annotation delete without selection removes the latest object");
        UndoEditSessionState();
        check(CurrentEditSessionState().annotation.objects.size() == lastDeleteCount,
            L"Annotation delete-last Undo restores the latest object");
        RedoEditSessionState();
        check(CurrentEditSessionState().annotation.objects.size() + 1u == lastDeleteCount,
            L"Annotation delete-last Redo removes the latest object");

        while (editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != annotationInteractionBaselineNode &&
            editWorkspaceRuntime_.Session().CanUndo()) {
            UndoEditSessionState();
        }
        check(HistoryEquivalent(annotationInteractionBaseline, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == annotationInteractionBaselineNode,
            L"Annotation interaction tests restore the exact Session baseline");
        if (!HasErasableEditorAnnotations()) {
            UpdateToolbarState();
            check(!editorAnnotationEraserMode_ && !editorAnnotationMoveMode_ && !IsWindowEnabled(redactEraserButton_),
                L"Annotation last-object history removal exits dependent modes and disables eraser");
        }
        editorAnnotationSelectedId_ = 0u;
        editorAnnotationMoveMode_ = annotationMoveModeBefore;
        redactTool_ = annotationToolBefore;
        redactEffect_ = annotationEffectBefore;
        redactGesturePoints_.clear();
        UpdateAnnotationToolButtonCaptions();
        UpdateToolbarState();
        InvalidateImageViewport();

        const bool restorePlanReady = EnsureEditorAutoOptimizePlan();
        check(restorePlanReady && CurrentEditSessionState().autoOptimize.planValid &&
            CurrentEditSessionState().autoOptimize.plan.restoreEngineActive,
            L"Full editor creates a Restore-backed auto-optimize plan");
        if (restorePlanReady) {
            SelectEditTool(fasticc::EditTool::AutoOptimize);
            SetEditorParameterValue(EditorParameterKind::AutoStrength, 41.0f, false);
            SetEditorParameterValue(EditorParameterKind::AutoLuminance, 52.0f, false);
            SetEditorParameterValue(EditorParameterKind::AutoColor, 63.0f, false);
            const auto saveBusyState = CurrentEditSessionState();
            const auto saveBusyRevision = editWorkspaceRuntime_.Session().Revision();
            const auto saveBusyNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
            const bool saveBusyDirty = dirty_;
            editWorkspaceRuntime_.MarkSaveQueued();
            check(!ResetEditorCardParameters(fasticc::EditorCardId::AutoOptimizeParameters) &&
                HistoryEquivalent(saveBusyState, CurrentEditSessionState()) &&
                editWorkspaceRuntime_.Session().Revision() == saveBusyRevision &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == saveBusyNode &&
                dirty_ == saveBusyDirty,
                L"SaveBusy rejects the optimization-card reset without mutating Session history");
            editWorkspaceRuntime_.MarkSaveFailed();

            const bool resetAccepted = ResetEditorCardParameters(fasticc::EditorCardId::AutoOptimizeParameters);
            const auto& resetAuto = CurrentEditSessionState().autoOptimize;
            const auto close = [](float left, float right) {
                return std::fabs(left - right) <= 0.000001f;
            };
            check(resetAccepted && close(resetAuto.strength, 0.80f) &&
                close(resetAuto.luminanceStrength, 1.0f) && close(resetAuto.colorStrength, 1.0f) &&
                resetAuto.intentValid && resetAuto.intent.enabled == resetAuto.enabled &&
                close(resetAuto.intent.correctionStrength, resetAuto.strength) &&
                close(resetAuto.intent.denoiseStrength, resetAuto.luminanceStrength) &&
                close(resetAuto.intent.saturationStrength, resetAuto.colorStrength),
                L"optimization-card reset keeps legacy .8/1/1 values and intent values identical");
            check(waitRestoreIdleForEditTest(10000u),
                L"optimization-card reset settles its Restore preview before Mask selection");
            HandleKey('F');
            check(editWorkspaceRuntime_.Active() && !ThumbnailInputActive(),
                L"Restore-backed Auto Optimize keeps F inside the editor after rendering");

            SelectEditTool(fasticc::EditTool::Annotation);
            const auto optimizedAnnotationState = CurrentEditSessionState();
            const auto optimizedAnnotationCount = optimizedAnnotationState.annotation.objects.size();
            redactGesturePoints_ = {{0.25f, 0.25f}, {0.70f, 0.70f}};
            ApplyCurrentRedactGesture();
            check(!redactSessionUsesDocument_ &&
                CurrentEditSessionState().autoOptimize.enabled &&
                CurrentEditSessionState().annotation.objects.size() == optimizedAnnotationCount + 1u &&
                waitRestoreIdleForEditTest(10000u),
                L"Full Annotation commits and renders a brush after Restore auto optimization");
            UndoEditSessionState();
            check(HistoryEquivalent(optimizedAnnotationState, CurrentEditSessionState()) &&
                waitRestoreIdleForEditTest(10000u),
                L"optimized Annotation Undo preserves auto optimization and its prior state");

            // First make Mask preparation genuinely asynchronous, then switch
            // away before the worker can publish.  The old token must be
            // retired and its completion must not repopulate chroma inputs.
            controlledRestoreDelayMs_.store(220u);
            const ULONGLONG maskDispatchStarted = GetTickCount64();
            SelectEditTool(fasticc::EditTool::Mask);
            const ULONGLONG maskDispatchMs = GetTickCount64() - maskDispatchStarted;
            const auto staleMaskToken = pendingRestorePreviewToken_;
            const auto maskStateBeforeSwitch = CurrentEditSessionState();
            const bool maskDispatchAccepted = maskDispatchMs < 150u && staleMaskToken.Valid() &&
                editWorkspaceRuntime_.RestoreRequestActive();
            if (!maskDispatchAccepted) {
                fasticc::AppendDiagnosticLog(
                    L"EDIT_SESSION_TEST",
                    L"MASK_DISPATCH_DEBUG ms=" + std::to_wstring(maskDispatchMs) +
                    L" tokenValid=" + (staleMaskToken.Valid() ? L"1" : L"0") +
                    L" restoreRequestActive=" +
                    (editWorkspaceRuntime_.RestoreRequestActive() ? L"1" : L"0") +
                    L" controlledDelayMs=" + std::to_wstring(controlledRestoreDelayMs_.load()));
            }
            check(maskDispatchAccepted,
                L"Mask selection dispatches an owner-qualified asynchronous preparation");
            controlledRestoreDelayMs_.store(0u);
            const ULONGLONG switchStarted = GetTickCount64();
            SelectEditTool(fasticc::EditTool::Annotation);
            const ULONGLONG switchMs = GetTickCount64() - switchStarted;
            check(switchMs < 150u && !editWorkspaceRuntime_.IsRestoreRequestCurrent(staleMaskToken) &&
                !chromaSessionBaseline_ && !chromaWorkingImage_,
                L"switching away from Mask cancels the pending preparation immediately");
            const bool staleMaskSettled = waitRestoreIdleForEditTest(10000u);
            editWorkspaceRuntime_.JoinRecipePreviewWorkers();
            pumpEditorMessages();
            DrainRestorePreviewCompletions();
            check(staleMaskSettled && !editWorkspaceRuntime_.IsRestoreRequestCurrent(staleMaskToken) &&
                !chromaSessionBaseline_ && !chromaWorkingImage_ &&
                HistoryEquivalent(maskStateBeforeSwitch, CurrentEditSessionState()),
                L"late cancelled Mask completion cannot write chroma inputs or edit state");

            // Re-enter Mask and wait for the real Restore owner completion,
            // rather than calling RenderEditSession directly in the test.
            SelectEditTool(fasticc::EditTool::Mask);
            bool maskReady = false;
            const ULONGLONG maskDeadline = GetTickCount64() + 10000u;
            while (GetTickCount64() < maskDeadline) {
                pumpEditorMessages();
                DrainRestorePreviewCompletions();
                if (!editWorkspaceRuntime_.RestoreRequestActive() && chromaSessionBaseline_ &&
                    chromaWorkingImage_ && !chromaSessionBaseline_->srgbPixels.empty() &&
                    !chromaWorkingImage_->srgbPixels.empty()) {
                    maskReady = true;
                    break;
                }
                Sleep(5u);
            }
            editWorkspaceRuntime_.JoinRecipePreviewWorkers();
            pumpEditorMessages();
            DrainRestorePreviewCompletions();
            check(maskReady && chromaSessionBaseline_ && chromaWorkingImage_,
                L"Restore-enabled Mask selection prepares baseline and working images asynchronously");
            if (maskReady && !fasticc::HasSessionMasks(CurrentEditSessionState())) {
                UpdateToolbarState();
                SetChromaCombineMode(ChromaCombineMode::Subtract);
                check(!CanChromaRestore() &&
                    chromaSubtractButton_ && !IsWindowEnabled(chromaSubtractButton_) &&
                    editorMaskResetButton_ && !IsWindowEnabled(editorMaskResetButton_) &&
                    chromaCombineMode_ != ChromaCombineMode::Subtract,
                    L"Full Mask disables Restore and Reset All until a mask exists");
            }

            if (maskReady) {
                const auto pendingState = CurrentEditSessionState();
                const auto pendingNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
                for (bool keyboard : {false, true}) {
                    StartChromaPreview(0u, 0u, true, true, false);
                    const auto pendingGeneration = chromaGeneration_.load();
                    check(HasPendingChromaAction(), L"Full Mask has an uncommitted sample before Undo");
                    if (keyboard) HandleEditWorkspaceKeyRoute('Z', true);
                    else HandleCommand(kEditorUndo, BN_CLICKED, editorUndoButton_);
                    pumpEditorMessages();
                    check(!HasPendingChromaAction() && !chromaBusy_ && !chromaPendingPreview_ &&
                        chromaGeneration_.load() != pendingGeneration &&
                        editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == pendingNode &&
                        HistoryEquivalent(pendingState, CurrentEditSessionState()),
                        L"Full Mask button/Ctrl-Z cancels only the pending sample and retires its generation");
                }
                const auto priorWorking = chromaWorkingImage_;
                UndoEditSessionState();
                check(waitRestoreIdleForEditTest(10000u) && chromaWorkingImage_ &&
                    chromaWorkingImage_ != priorWorking &&
                    editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != pendingNode,
                    L"Full Mask committed Undo rebuilds its working input for the new history state");
                const auto undoWorking = chromaWorkingImage_;
                RedoEditSessionState();
                maskReady = waitRestoreIdleForEditTest(10000u) && chromaWorkingImage_ && chromaSessionBaseline_;
                check(maskReady && chromaWorkingImage_ != undoWorking &&
                    editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == pendingNode &&
                    HistoryEquivalent(pendingState, CurrentEditSessionState()),
                    L"Full Mask Redo rebuilds its working input and restores the exact Session state");
            }

            const std::size_t maskOperationsBefore = CurrentEditSessionState().mask.chromaOperations.size();
            const auto maskCommitNodeBefore = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_CHROMA_COMPLETION_POST", L"1");
            if (maskReady) StartChromaPreview(0u, 0u, false, true, true);
            bool maskCommitted = false;
            const ULONGLONG chromaDeadline = GetTickCount64() + 15000u;
            while (maskReady && GetTickCount64() < chromaDeadline) {
                pumpEditorMessages();
                DrainRestorePreviewCompletions();
                if (!chromaBusy_ && !editWorkspaceRuntime_.RestoreRequestActive() &&
                    CurrentEditSessionState().mask.chromaOperations.size() == maskOperationsBefore + 1u) {
                    maskCommitted = true;
                    break;
                }
                Sleep(5u);
            }
            editWorkspaceRuntime_.JoinRecipePreviewWorkers();
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_CHROMA_COMPLETION_POST", nullptr);
            pumpEditorMessages();
            DrainRestorePreviewCompletions();
            check(maskCommitted && chromaSessionChanged_ &&
                CurrentEditSessionState().mask.chromaOperations.size() == maskOperationsBefore + 1u &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != maskCommitNodeBefore && dirty_,
                L"actual Mask StartChromaPreview commit reaches DocumentSession through owner timer after failed post");
            if (maskCommitted) {
                UpdateToolbarState();
                SetChromaCombineMode(ChromaCombineMode::Subtract);
                check(CanChromaRestore() &&
                    chromaSubtractButton_ && IsWindowEnabled(chromaSubtractButton_) &&
                    editorMaskResetButton_ && IsWindowEnabled(editorMaskResetButton_) &&
                    chromaCombineMode_ == ChromaCombineMode::Subtract,
                    L"Full Mask enables Restore and Reset All after a removal is committed");
            }
        }

        // Undo the temporary branch through the production handler, cancel and
        // join any owner worker, then restore the exact semantic baseline
        // before the pre-existing Full-editor cleanup below runs.
        controlledRestoreDelayMs_.store(0u);
        while (editWorkspaceRuntime_.Session().CurrentHistoryIndex() > fullRegressionHistory &&
            editWorkspaceRuntime_.Session().CanUndo()) {
            UndoEditSessionState();
        }
        check(!CanChromaRestore() && chromaCombineMode_ != ChromaCombineMode::Subtract &&
            chromaSubtractButton_ && !IsWindowEnabled(chromaSubtractButton_),
            L"Full Mask undo back to unmasked state disables Restore and normalizes combine mode");
        editWorkspaceRuntime_.CancelRestoreRequest();
        pendingRestorePreviewToken_ = {};
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        pumpEditorMessages();
        DrainRestorePreviewCompletions();
        if (editActiveTool_ == fasticc::EditTool::Mask) CancelEditorTransientAction();
        chromaSessionChanged_ = false;
        editActiveTool_ = fullRegressionTool;
        redactGesturePoints_.clear();
        redactSessionApplied_ = false;
        redactSessionUsesDocument_ = false;
        redactSessionHistoryStartNodeId_ = 0u;
        editorParameterScrubChanged_ = false;
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        RefreshEditSessionPreview();
        check(editActiveTool_ == fullRegressionTool &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == fullRegressionHistory &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == fullRegressionNode &&
            editWorkspaceRuntime_.Session().Revision() == fullRegressionRevision &&
            HistoryEquivalent(fullRegressionState, CurrentEditSessionState()) &&
            dirty_ == fullRegressionDirty && !redactSessionUsesDocument_,
            L"Full-editor regressions restore the original Session state, history cursor, dirty state, and tool");
        editorInspectorVisible_ = false; editorInspectorScrollOffset_ = 0.0f;
        editActiveTool_ = fasticc::EditTool::None;
        LeaveEditWorkspaceNow();
        check(!editWorkspaceRuntime_.Active() && editorPresentation_ == EditorPresentation::Browse,
            L"promoted Full workspace leaves cleanly back to browse");

        // The production FlipCurrent path must open the shared Session itself
        // when a clean browse image is edited.  Two inverse flips must
        // canonicalize to the original state and become clean again.
        const std::size_t initialHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto beforeFlipContentRevision = contentMutationRevision_;
        const auto beforeFlipImage = currentImage_;
        FlipCurrent(true);
        check(contentMutationRevision_ > beforeFlipContentRevision,
            L"quick flip invalidates older native/source results");
        check(editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), sourcePath),
            L"quick flip creates DocumentSession from direct handler");
        check(editWorkspaceRuntime_.Session().CurrentHistoryIndex() > initialHistory,
            L"quick flip checkpoints through production handler");
        const bool flipPreviewReady = waitRestoreIdleForEditTest(3000u) && currentImage_ &&
            currentImage_ != beforeFlipImage && currentImage_->editPreview && bitmap_;
        check(flipPreviewReady, L"quick flip renders a preview");
        check(flipPreviewReady && closeThumbnailWallOverCurrentCanvas(),
            L"thumbnail close retains the quick flip canvas");
        FlipCurrent(true);
        check(editWorkspaceRuntime_.Session().State().crop.IsIdentity(),
            L"two horizontal flips restore crop identity");
        check(!editWorkspaceRuntime_.Session().HasUnsavedChanges() && !dirty_,
            L"two horizontal flips restore saved state");

        const auto beforeVerticalFlip = currentImage_;
        controlledRestoreDelayMs_.store(80u);
        FlipCurrent(false);
        check(editWorkspaceRuntime_.RestoreRequestActive() && closeThumbnailWallOverCurrentCanvas(),
            L"thumbnail close hands back the last canvas while a flip preview is in flight");
        controlledRestoreDelayMs_.store(0u);
        check(CurrentEditSessionState().crop.flipVertical && dirty_ &&
            editedCanvasClosesThumbnailWall(beforeVerticalFlip),
            L"thumbnail close retains the vertical flip canvas");
        UndoEditSessionState();
        RedoEditSessionState();
        check(CurrentEditSessionState().crop.flipVertical && dirty_ &&
            waitRestoreIdleForEditTest(10000u) && currentImage_ &&
            currentImage_->editPreview && bitmap_ && closeThumbnailWallOverCurrentCanvas(),
            L"thumbnail close retains a redone Session canvas");
        UndoEditSessionState();
        check(waitRestoreIdleForEditTest(10000u) && !dirty_,
            L"vertical flip regression returns to the clean Session state");
        const auto beforeRotation = currentImage_;
        RotateCurrent(true);
        check(CurrentEditSessionState().crop.quarterTurns == 1 && dirty_ &&
            editedCanvasClosesThumbnailWall(beforeRotation),
            L"thumbnail close retains the unsaved Session rotation canvas");
        UndoEditSessionState();
        check(!dirty_ && CurrentEditSessionState().crop.IsIdentity(),
            L"rotation regression returns to the clean Session state");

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
        const auto beforeInvertImage = currentImage_;
        InvertCurrentImage();
        check(contentMutationRevision_ > beforeInvertContentRevision,
            L"quick invert invalidates older native/source results");
        const auto stateAfterFirstInvert = CurrentEditSessionState();
        check(stateAfterFirstInvert.color.invert && dirty_ &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges(),
            L"quick invert writes Session color state");
        const bool invertedPreviewReady = waitRestoreIdleForEditTest(3000u) &&
            currentImage_ && currentImage_ != beforeInvertImage && bitmap_ && !currentImageMatchesSource_;
        check(invertedPreviewReady, L"quick invert publishes a drawable in-memory preview");
        if (invertedPreviewReady) {
            const bool animationsBeforeWall = settings_.uiAnimations;
            const auto invertedImage = currentImage_;
            const auto loadGeneration = imageLoad_.CurrentGeneration();
            for (const bool animate : {false, true}) {
                settings_.uiAnimations = animate;
                HandleKey('F');
                check(normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing,
                    L"F opens the thumbnail wall over a quick edit");
                HandleKey(animate ? VK_ESCAPE : 'F');
                if (animate) {
                    check(normalThumbnailBrowserState_.closing &&
                        normalThumbnailBrowserState_.transitionUsesCommittedBitmap,
                        L"animated close uses the inverted canvas instead of a thumbnail proxy");
                    auto displayedIdentity = displayedSourceIdentity_;
                    ++displayedSourceIdentity_.fileSize;
                    check(!NormalThumbnailBrowserSelectedContentReady(),
                        L"an edit of a different source version cannot finish the close");
                    displayedSourceIdentity_ = displayedIdentity;
                }
                const ULONGLONG deadline = GetTickCount64() + 2000u;
                while (ThumbnailInputActive() && GetTickCount64() < deadline) {
                    pumpEditorMessages();
                    // An inactive test window can suspend its animation ticker.
                    // Run the same feedback handler once the duration has elapsed.
                    if (animate && ThumbnailInputActive() && !NormalThumbnailBrowserTransitionAnimating()) {
                        AdvanceUiFeedbackFrame(UiMotionNowMs());
                    }
                    Sleep(5u);
                }
                check(!ThumbnailInputActive() && !normalThumbnailBrowserState_.closing &&
                    currentImage_ == invertedImage && dirty_ &&
                    imageLoad_.CurrentGeneration() == loadGeneration,
                    L"thumbnail close returns input to the same edited canvas without reloading");
                if (ThumbnailInputActive()) {
                    normalThumbnailBrowserState_.Reset(true);
                    UpdateToolbarState();
                }
            }
            settings_.uiAnimations = animationsBeforeWall;
        }
        // A thumbnail filename tooltip belongs to the wall's hover surface.
        // Pressing F while the pointer stays on a card must revoke the active
        // tooltip as soon as the wall begins closing.
        const bool tooltipAnimationsBefore = settings_.uiAnimations;
        settings_.uiAnimations = false;
        HandleKey('F');
        if (normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing) {
            normalThumbnailBrowserState_.hoverItem = 0u;
            SetThumbnailFilenameTooltip(CurrentSourcePath(), D2D1::RectF(0.0f, 0.0f, 1.0f, 1.0f));
            ActivatePendingTrackedTooltip();
            const bool tooltipWasTracked = thumbnailFilenameTooltipToolAdded_ &&
                SendMessageW(tooltipWindow_, TTM_GETTOOLCOUNT, 0, 0) > 0;
            HandleKey('F');
            const bool tooltipWasCleared = !thumbnailFilenameTooltipToolAdded_;
            const ULONGLONG tooltipCloseDeadline = GetTickCount64() + 2000u;
            while (ThumbnailInputActive() && GetTickCount64() < tooltipCloseDeadline) {
                pumpEditorMessages();
                Sleep(5u);
            }
            check(tooltipWasTracked && tooltipWasCleared && !ThumbnailInputActive(),
                L"closing the thumbnail wall revokes its tracked filename tooltip");
        } else {
            check(false, L"thumbnail wall opens for the filename tooltip close regression");
        }
        settings_.uiAnimations = tooltipAnimationsBefore;
        // Reproduce the full-size path from a real file while a proxy is the
        // visible image. The production loader must decode the captured file
        // object, then preparation must replay the legacy adapter and the
        // captured DocumentSession state.
        auto clipboardProxy = fasticc::BuildPreviewProxy(*sourceImage, 1u, {}, false);
        ClipboardAsyncResult clipboardCopyAtFirstInvert{};
        clipboardCopyAtFirstInvert.generation = clipboardGeneration_.load();
        CaptureClipboardCopyCurrentness(clipboardCopyAtFirstInvert, sourcePath);
        const auto clipboardRecipeSnapshot = editWorkspaceRuntime_.Recipe();
        std::shared_ptr<DecodedImage> clipboardFullSource;
        std::wstring clipboardCopyError;
        const HRESULT clipboardSourceHr = LoadClipboardCopySource(
            wicFactory_, sourcePath, {}, {}, clipboardCopyAtFirstInvert.sourceIdentity,
            [] { return false; }, clipboardFullSource, &clipboardCopyError);
        const fasticc::EditRecipe noClipboardRecipe{};
        const auto sessionClipboardCopy = clipboardSourceHr == S_OK && clipboardFullSource
            ? PrepareClipboardCopyImage(clipboardFullSource, true, stateAfterFirstInvert,
                clipboardRecipeSnapshot, [] { return false; }, &clipboardCopyError)
            : std::shared_ptr<DecodedImage>{};
        const auto expectedRecipeSource = clipboardFullSource && !clipboardRecipeSnapshot.Empty()
            ? fasticc::ApplyEditRecipe(*clipboardFullSource, clipboardRecipeSnapshot,
                [] { return false; }, &clipboardCopyError, &restoreExecutionService_)
            : clipboardFullSource;
        fasticc::EditSessionRenderResult clipboardRenderExecution{};
        const auto expectedSessionClipboardCopy = expectedRecipeSource
            ? fasticc::RenderEditSession(*expectedRecipeSource, stateAfterFirstInvert, {}, {},
                &clipboardCopyError, &restoreExecutionService_, &clipboardRenderExecution)
            : std::shared_ptr<DecodedImage>{};
        const auto legacyOnlyClipboardCopy = clipboardFullSource
            ? fasticc::ApplyEditRecipe(*clipboardFullSource, clipboardRecipeSnapshot,
                [] { return false; }, &clipboardCopyError, &restoreExecutionService_)
            : std::shared_ptr<DecodedImage>{};
        check(clipboardProxy && clipboardProxy->displayProxy &&
            ShouldQueueClipboardCopy(clipboardProxy.get(), false, noClipboardRecipe) &&
            ShouldQueueClipboardCopy(clipboardProxy.get(), true, clipboardRecipeSnapshot) &&
            clipboardSourceHr == S_OK && clipboardFullSource && !clipboardFullSource->displayProxy &&
            clipboardFullSource->width >= clipboardProxy->width &&
            clipboardFullSource->height >= clipboardProxy->height,
            L"proxy copy routes through a stable full-resolution file decode");
        check(sessionClipboardCopy && expectedSessionClipboardCopy && legacyOnlyClipboardCopy &&
            sessionClipboardCopy->srgbPixels == expectedSessionClipboardCopy->srgbPixels &&
            sessionClipboardCopy->width == expectedSessionClipboardCopy->width &&
            sessionClipboardCopy->height == expectedSessionClipboardCopy->height &&
            !clipboardRenderExecution.restoreDegraded &&
            (!clipboardRenderExecution.restoreRequested ||
                clipboardRenderExecution.restoreStatus == fasticc::RestoreSdkRunStatus::Success) &&
            sessionClipboardCopy->srgbPixels != legacyOnlyClipboardCopy->srgbPixels,
            L"full-size clipboard preparation preserves edits owned by DocumentSession");
        check(IsClipboardCopyResultCurrent(clipboardCopyAtFirstInvert),
            L"clipboard result is current for its captured Session source and state version");
        auto preSessionClipboardCopy = clipboardCopyAtFirstInvert;
        preSessionClipboardCopy.sessionBacked = false;
        preSessionClipboardCopy.documentId = {};
        preSessionClipboardCopy.contextEpoch = preSessionClipboardCopy.previewGeneration =
            preSessionClipboardCopy.sessionStateVersion = 0u;
        check(!IsClipboardCopyResultCurrent(preSessionClipboardCopy),
            L"a pre-Session clipboard result cannot publish after Session editing begins");
        auto replacedClipboardIdentity = clipboardCopyAtFirstInvert.sourceIdentity;
        ++replacedClipboardIdentity.fileSize;
        std::shared_ptr<DecodedImage> rejectedClipboardSource;
        std::wstring replacedClipboardError;
        check(FAILED(LoadClipboardCopySource(wicFactory_, sourcePath, {}, {}, replacedClipboardIdentity,
                [] { return false; }, rejectedClipboardSource, &replacedClipboardError)) &&
            !rejectedClipboardSource,
            L"clipboard source decode refuses a different captured file version");
        check(FAILED(LoadClipboardCopySource(wicFactory_, sourcePath, {}, {}, {},
                [] { return false; }, rejectedClipboardSource, &replacedClipboardError)) &&
            !rejectedClipboardSource,
            L"file-backed clipboard decode requires captured source identity even without a Session");

        InvertCurrentImage();
        const auto stateAfterSecondInvert = editWorkspaceRuntime_.Session().State();
        check(!IsClipboardCopyResultCurrent(clipboardCopyAtFirstInvert),
            L"clipboard result is rejected after the captured Session state changes");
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
        OcrEditInputSnapshot ocrBeforeRedact{};
        const std::uint64_t ocrBeforeStateVersion =
            editWorkspaceRuntime_.Session().StateVersion();
        const bool ocrBeforeRedactCaptured =
            CaptureOcrEditInputSnapshot(sourcePath, ocrBeforeRedact);
        const auto ocrBeforeRedactSnapshot = CurrentEditSessionState();
        const std::uint64_t ocrImageGeneration = ocrImageGeneration_.load(std::memory_order_acquire);
        const std::wstring ocrCacheKeyBeforeRedact = BuildOcrImageCacheKey(
            sourcePath, ocrImageGeneration, false, 0u, ocrBeforeRedact);
        const std::uint64_t ocrBeforeRevision = editWorkspaceRuntime_.Session().Revision();
        std::wstring ocrReplayError;
        const auto ocrBeforeRedactImage = clipboardFullSource
            ? RenderOcrSessionInput(*clipboardFullSource, editWorkspaceRuntime_.Recipe(),
                ocrBeforeRedactSnapshot, [] { return false; }, &ocrReplayError)
            : std::shared_ptr<DecodedImage>{};
        check(ocrBeforeRedactCaptured &&
            IsOcrEditInputSnapshotCurrent(ocrBeforeRedact, sourcePath) && ocrBeforeRedactImage &&
            editWorkspaceRuntime_.Session().StateVersion() == ocrBeforeStateVersion &&
            editWorkspaceRuntime_.Session().Revision() == ocrBeforeRevision &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == redactBaselineNode,
            L"OCR renders the captured DocumentSession input without changing history or dirty revision");
        DecodedImage missingOcrSource{};
        std::wstring failedOcrReplayError;
        check(!RenderOcrSessionInput(missingOcrSource, editWorkspaceRuntime_.Recipe(),
                redactBaselineState, [] { return false; }, &failedOcrReplayError) &&
            !failedOcrReplayError.empty(),
            L"failed Session replay cannot fall through to original pixels as OCR input");
        OcrEditInputSnapshot legacyRecipeOcrV1{};
        legacyRecipeOcrV1.recipeBacked = true;
        legacyRecipeOcrV1.recipeRevision = 1u;
        OcrEditInputSnapshot legacyRecipeOcrV2 = legacyRecipeOcrV1;
        legacyRecipeOcrV2.recipeRevision = 2u;
        std::error_code ocrTestImageSizeError;
        const std::uintmax_t ocrTestImageBytes =
            std::filesystem::file_size(sourcePath, ocrTestImageSizeError);
        const bool ocrTestImageSupported =
            fasticc::ocr::TencentOcrClient::isSupportedImagePath(sourcePath);
        check(!ocrTestImageSizeError && ocrTestImageSupported &&
            !CanUseOriginalOcrSourcePath(true, false, false, false,
                ocrTestImageSupported, true, ocrTestImageBytes) &&
            !CanUseOriginalOcrSourcePath(false, true, false, false,
                ocrTestImageSupported, true, ocrTestImageBytes) &&
            CanUseOriginalOcrSourcePath(false, false, false, false,
                ocrTestImageSupported, true, ocrTestImageBytes) &&
            BuildOcrImageCacheKey(sourcePath, ocrImageGeneration, false, 0u, legacyRecipeOcrV1) !=
                BuildOcrImageCacheKey(sourcePath, ocrImageGeneration, false, 0u, legacyRecipeOcrV2),
            L"real small supported raster bypasses edits only when neither Session nor Recipe is active");
        for (const auto effect : {fasticc::RedactEffectKind::Mosaic, fasticc::RedactEffectKind::Blur}) {
            const auto beforeRedact = currentImage_;
            EnterRedactMode();
            SetEditorAnnotationEffect(effect);
            redactGesturePoints_ = {{0.45f, 0.45f}};
            ApplyCurrentRedactGesture();
            ConfirmRedactMode();
            const bool applied = editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != redactBaselineNode;
            check(applied && !IsRedactMode() && editedCanvasClosesThumbnailWall(beforeRedact),
                effect == fasticc::RedactEffectKind::Mosaic
                    ? L"thumbnail close retains the Mosaic brush canvas"
                    : L"thumbnail close retains the Blur brush canvas");
            if (applied) UndoEditSessionState();
        }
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
        HandleRedactKeyRoute('Y', true);
        check(editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == redactBaselineNode,
            L"Quick Redact cannot redo a branch that predates entry");
        redactGesturePoints_.clear();
        redactGesturePoints_.push_back({0.20f, 0.20f});
        ApplyCurrentRedactGesture();
        check(!editWorkspaceRuntime_.Session().State().annotation.Empty() && dirty_,
            L"quick redact commits AnnotationState through handler");
        const auto modalStroke = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        HandleRedactKeyRoute('Z', true);
        check(!redactSessionApplied_ && editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == redactBaselineNode,
            L"Quick Redact Undo returns to the entry node");
        HandleRedactKeyRoute('Y', true);
        check(redactSessionApplied_ && editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == modalStroke,
            L"Quick Redact Redo restores the stroke made after entry");
        CancelRedactMode();
        check(!IsRedactMode() &&
            HistoryEquivalent(redactBaselineState, editWorkspaceRuntime_.Session().State()) && dirty_,
            L"quick redact cancel restores session checkpoint");

        EnterRedactMode();
        SetEditorAnnotationEffect(fasticc::RedactEffectKind::SolidRed);
        const int ocrBrushSlider = ActiveRedactBrushSliderValue();
        // Keep a solid interior after the OCR JPEG's lossy chroma encoding.
        SetRedactBrushDiameterPercent(kRedactBrushSliderMaximum);
        redactGesturePoints_ = {{0.20f, 0.20f}};
        ApplyCurrentRedactGesture();
        SetRedactBrushDiameterPercent(ocrBrushSlider);
        const auto confirmedRedactState = CurrentEditSessionState();
        const auto confirmedRedactVersion = editWorkspaceRuntime_.Session().StateVersion();
        const auto confirmedRedactRevision = editWorkspaceRuntime_.Session().Revision();
        const auto confirmedRedactNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        OcrEditInputSnapshot ocrAfterRedact{};
        const bool ocrAfterRedactCaptured =
            CaptureOcrEditInputSnapshot(sourcePath, ocrAfterRedact);
        const auto ocrAfterRedactSnapshot = CurrentEditSessionState();
        const auto ocrAfterRedactImage = clipboardFullSource
            ? RenderOcrSessionInput(*clipboardFullSource, editWorkspaceRuntime_.Recipe(),
                ocrAfterRedactSnapshot, [] { return false; }, &ocrReplayError)
            : std::shared_ptr<DecodedImage>{};
        const auto sessionAfterOcrRender = CurrentEditSessionState();
        const std::wstring ocrCacheKeyAfterRedact = BuildOcrImageCacheKey(
            sourcePath, ocrImageGeneration, false, 0u, ocrAfterRedact);
        const auto imagePixels = [](const std::shared_ptr<DecodedImage>& image)
            -> const std::vector<BYTE>& {
            return image->srgbPixels.empty() ? image->displayPixels : image->srgbPixels;
        };
        check(ocrAfterRedactCaptured && ocrAfterRedact.sessionStateVersion !=
                ocrBeforeRedact.sessionStateVersion &&
            !IsOcrEditInputSnapshotCurrent(ocrBeforeRedact, sourcePath) &&
            IsOcrEditInputSnapshotCurrent(ocrAfterRedact, sourcePath) &&
            editWorkspaceRuntime_.Session().StateVersion() == confirmedRedactVersion &&
            HistoryEquivalent(confirmedRedactState, sessionAfterOcrRender) &&
            editWorkspaceRuntime_.Session().Revision() == confirmedRedactRevision &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == confirmedRedactNode,
            L"OCR rejects stale Session input and renders the current version without changing Session history");
        check(ocrBeforeRedactImage && ocrAfterRedactImage &&
            imagePixels(ocrBeforeRedactImage) != imagePixels(ocrAfterRedactImage),
            L"OCR Session replay includes the pending redaction pixels before network preparation");
        check(ocrCacheKeyBeforeRedact != ocrCacheKeyAfterRedact &&
            ocrImageGeneration_.load(std::memory_order_acquire) == ocrImageGeneration,
            L"full-image OCR cache identity follows Session revision even when image generation is unchanged");
        ConfirmRedactMode();
        check(!IsRedactMode() && !CurrentEditSessionState().annotation.Empty() && dirty_ &&
            IsOcrEditInputSnapshotCurrent(ocrAfterRedact, sourcePath),
            L"confirmed redaction remains the current OCR input without saving the Session");
        check(waitRestoreIdleForEditTest(10000u) && currentImage_ && currentImage_->editPreview &&
            ocrAfterRedactImage && currentImage_->srgbPixels == ocrAfterRedactImage->srgbPixels &&
            bitmap_ && closeThumbnailWallOverCurrentCanvas(),
            L"thumbnail close retains the confirmed Redact canvas");

        // Drive the real OCR preparation path for the just-confirmed Session,
        // but take its prepared message before HandleOcrPrepared can start the
        // recognizer. This covers capture -> worker replay -> JPEG encoding ->
        // message delivery without invoking Windows OCR or cloud OCR.
        {
            struct OcrEngineRestore final {
                int& setting;
                int saved;
                ~OcrEngineRestore() { setting = saved; }
            } restoreOcrEngine{settings_.ocrEngine, settings_.ocrEngine};
            CancelOcr();
            MSG priorPreparedMessage{};
            while (PeekMessageW(&priorPreparedMessage, hwnd_, kMessageOcrPrepared,
                    kMessageOcrPrepared, PM_REMOVE)) {
                HandleOcrPrepared(ocrPrepareMailbox_.Take(static_cast<std::uintptr_t>(priorPreparedMessage.lParam)).release());
            }
            settings_.ocrEngine = 0;
            {
                std::lock_guard<std::mutex> cacheLock(fullImageOcrCacheMutex_);
                fullImageOcrCache_.erase(ocrCacheKeyAfterRedact);
            }

            std::vector<std::thread::id> previousAuxiliaryWorkers;
            previousAuxiliaryWorkers.reserve(auxiliaryThreads_.size());
            for (const std::thread& worker : auxiliaryThreads_) {
                if (worker.joinable()) previousAuxiliaryWorkers.push_back(worker.get_id());
            }

            RequestOcrForRegion({});
            const std::uint64_t productionOcrGeneration =
                ocrGeneration_.load(std::memory_order_acquire);
            std::thread::id ocrPreparationWorkerId{};
            for (const std::thread& worker : auxiliaryThreads_) {
                if (worker.joinable() && std::find(previousAuxiliaryWorkers.begin(),
                        previousAuxiliaryWorkers.end(), worker.get_id()) == previousAuxiliaryWorkers.end()) {
                    ocrPreparationWorkerId = worker.get_id();
                    break;
                }
            }

            OcrPrepareAsyncResult* preparedResult = nullptr;
            std::vector<OcrPrepareAsyncResult*> duplicatePreparedResults;
            std::vector<std::wstring> preparedRequestPathsToVerify;
            const ULONGLONG preparedDeadline = GetTickCount64() + 10000u;
            while (!preparedResult && GetTickCount64() < preparedDeadline) {
                MSG preparedMessage{};
                while (PeekMessageW(&preparedMessage, hwnd_, kMessageOcrPrepared,
                        kMessageOcrPrepared, PM_REMOVE)) {
                    auto* payload = ocrPrepareMailbox_.Take(static_cast<std::uintptr_t>(preparedMessage.lParam)).release();
                    if (!payload) continue;
                    if (payload->generation == productionOcrGeneration) {
                        if (!preparedResult) preparedResult = payload;
                        else duplicatePreparedResults.push_back(payload);
                    } else {
                        // A prior preparation was invalidated when the real
                        // request began. Retire it through the real stale path.
                        HandleOcrPrepared(payload);
                    }
                }
                if (!preparedResult) Sleep(5u);
            }

            std::wstring preparedRequestPath;
            bool encodedJpegContainsRedaction = false;
            if (preparedResult) {
                preparedRequestPath = preparedResult->requestImagePath;
                if (!preparedRequestPath.empty())
                    preparedRequestPathsToVerify.push_back(preparedRequestPath);
                const bool preparedCurrent = preparedResult->error.empty() &&
                    preparedResult->generation == productionOcrGeneration &&
                    preparedResult->imageGeneration == ocrImageGeneration &&
                    SamePath(preparedResult->sourcePath, sourcePath) &&
                    preparedResult->editInput.sessionBacked &&
                    preparedResult->editInput.sessionStateVersion ==
                        ocrAfterRedact.sessionStateVersion &&
                    IsOcrEditInputSnapshotCurrent(preparedResult->editInput, sourcePath);
                const DWORD preparedAttributes = preparedRequestPath.empty()
                    ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(preparedRequestPath.c_str());
                check(preparedCurrent && preparedResult->requestImagePath.size() != 0u &&
                    !SamePath(preparedResult->requestImagePath, sourcePath) &&
                    preparedResult->requestImageOwner &&
                    std::filesystem::path(preparedResult->requestImagePath).extension().wstring() == L".jpg" &&
                    preparedAttributes != INVALID_FILE_ATTRIBUTES &&
                    (preparedAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u && ocrBusy_,
                    L"RequestOcrForRegion delivers a current Session-backed temporary image before recognition");

                std::shared_ptr<DecodedImage> encodedOcrImage;
                const HRESULT decodedPreparedImage = preparedCurrent &&
                    preparedResult->requestImageOwner &&
                    !SamePath(preparedRequestPath, sourcePath) &&
                    preparedAttributes != INVALID_FILE_ATTRIBUTES
                    ? DecodeImageFile(wicFactory_, preparedRequestPath, L"", encodedOcrImage)
                    : E_FAIL;
                if (SUCCEEDED(decodedPreparedImage) && encodedOcrImage &&
                    ocrBeforeRedactImage && ocrAfterRedactImage &&
                    ocrBeforeRedactImage->width == ocrAfterRedactImage->width &&
                    ocrBeforeRedactImage->height == ocrAfterRedactImage->height &&
                    encodedOcrImage->width == ocrAfterRedactImage->width &&
                    encodedOcrImage->height == ocrAfterRedactImage->height) {
                    const auto& beforePixels = imagePixels(ocrBeforeRedactImage);
                    const auto& expectedPixels = imagePixels(ocrAfterRedactImage);
                    const auto& encodedPixels = imagePixels(encodedOcrImage);
                    const auto pixelDistance = [](const BYTE* a, const BYTE* b) {
                        return std::max({std::abs(int(a[0]) - int(b[0])),
                            std::abs(int(a[1]) - int(b[1])), std::abs(int(a[2]) - int(b[2]))});
                    };
                    // Locate a pixel changed by the redaction in the full-source render.
                    // Sampling the old normalized crop centre can miss the actual stroke.
                    if (beforePixels.size() == expectedPixels.size() &&
                        encodedPixels.size() == expectedPixels.size()) {
                        for (std::size_t offset = 0; offset + 4 <= expectedPixels.size(); offset += 4) {
                            const BYTE* before = beforePixels.data() + offset;
                            const BYTE* expected = expectedPixels.data() + offset;
                            const BYTE* encoded = encodedPixels.data() + offset;
                            if (expected[2] > 220u && expected[1] < 35u && expected[0] < 35u &&
                                pixelDistance(before, expected) > 100 &&
                                pixelDistance(encoded, expected) <= 60 &&
                                pixelDistance(before, encoded) > 60 &&
                                int(encoded[2]) > int(encoded[1]) + 80 &&
                                int(encoded[2]) > int(encoded[0]) + 80) {
                                encodedJpegContainsRedaction = true;
                                break;
                            }
                        }
                    }
                }
            } else {
                check(false,
                    L"RequestOcrForRegion delivers a current Session-backed temporary image before recognition");
            }
            check(encodedJpegContainsRedaction,
                L"the production OCR JPEG retains the confirmed redaction at its rendered Session position");

            CancelOcr();
            const auto preparedWorker = std::find_if(auxiliaryThreads_.begin(), auxiliaryThreads_.end(),
                [ocrPreparationWorkerId](const std::thread& worker) {
                    return ocrPreparationWorkerId != std::thread::id{} && worker.joinable() &&
                        worker.get_id() == ocrPreparationWorkerId;
                });
            if (preparedWorker != auxiliaryThreads_.end()) {
                preparedWorker->join();
                auxiliaryThreads_.erase(preparedWorker);
            }
            if (preparedResult) {
                HandleOcrPrepared(preparedResult);
                preparedResult = nullptr;
            }
            for (OcrPrepareAsyncResult* duplicate : duplicatePreparedResults) {
                if (duplicate && duplicate->generation == productionOcrGeneration &&
                    !duplicate->requestImagePath.empty()) {
                    preparedRequestPathsToVerify.push_back(duplicate->requestImagePath);
                }
                if (duplicate && preparedRequestPath.empty())
                    preparedRequestPath = duplicate->requestImagePath;
                HandleOcrPrepared(duplicate);
            }
            MSG latePreparedMessage{};
            while (PeekMessageW(&latePreparedMessage, hwnd_, kMessageOcrPrepared,
                    kMessageOcrPrepared, PM_REMOVE)) {
                auto* payload = ocrPrepareMailbox_.Take(static_cast<std::uintptr_t>(latePreparedMessage.lParam)).release();
                if (payload && payload->generation == productionOcrGeneration &&
                    !payload->requestImagePath.empty()) {
                    if (preparedRequestPath.empty()) preparedRequestPath = payload->requestImagePath;
                    preparedRequestPathsToVerify.push_back(payload->requestImagePath);
                }
                HandleOcrPrepared(payload);
            }
            const bool preparedPathsRetired = std::all_of(
                preparedRequestPathsToVerify.begin(), preparedRequestPathsToVerify.end(),
                [](const std::wstring& path) {
                    return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES;
                });
            const auto activeOverlayLeases = overlayLeaseManager_.ActiveEntries();
            const bool ocrLeaseActive = std::any_of(activeOverlayLeases.begin(),
                activeOverlayLeases.end(), [](const auto& entry) {
                    return entry.lease.kind == fasticc::OverlayLeaseKind::OcrProcessing;
                });
            check(!ocrBusy_ && !ocrOverlay_.IsVisible() &&
                !ocrLeaseActive && preparedPathsRetired,
                L"cancelled OCR preparation is retired by the stale handler and deletes its temporary JPEG");
        }

        const std::uint64_t stalePreparedGeneration = ++ocrGeneration_;
        const auto stalePreparedTicket = ocrAsyncGate_.Begin(sourcePath);
        ocrBusy_ = true;
        ocrRequestId_ = 0u;
        const bool stalePreparedWorkspaceStarted = StartOcrWorkspace(L"正在准备图片…");
        if (stalePreparedWorkspaceStarted) {
            BeginOverlayLease(fasticc::OverlayLeaseKind::OcrProcessing,
                stalePreparedGeneration, L"正在准备 OCR 图片…");
            auto stalePrepared = std::make_unique<OcrPrepareAsyncResult>();
            stalePrepared->generation = stalePreparedGeneration;
            stalePrepared->ticket = stalePreparedTicket;
            stalePrepared->imageGeneration = ocrImageGeneration;
            stalePrepared->editInput = ocrBeforeRedact;
            stalePrepared->sourcePath = sourcePath;
            HandleOcrPrepared(stalePrepared.release());
        }
        check(stalePreparedWorkspaceStarted && !ocrBusy_ && !ocrOverlay_.IsVisible() &&
            !ocrAsyncGate_.CanCommit(stalePreparedTicket),
            L"prepared OCR from before redaction is retired by the real handler without leaving busy state");
        UndoEditSessionState();
        check(HistoryEquivalent(redactBaselineState, editWorkspaceRuntime_.Session().State()) &&
            !IsOcrEditInputSnapshotCurrent(ocrAfterRedact, sourcePath),
            L"OCR result from a later redaction is stale after Session Undo");
        const std::uint64_t staleResultGeneration = ++ocrGeneration_;
        const auto staleResultTicket = ocrAsyncGate_.Begin(sourcePath);
        ocrBusy_ = true;
        ocrRequestId_ = 7123u;
        const bool staleResultWorkspaceStarted = StartOcrWorkspace(L"正在识别文字…");
        if (staleResultWorkspaceStarted) {
            BeginOverlayLease(fasticc::OverlayLeaseKind::OcrProcessing,
                staleResultGeneration, L"正在识别文字…");
            auto staleResult = std::make_unique<OcrAsyncResult>();
            staleResult->generation = staleResultGeneration;
            staleResult->ticket = staleResultTicket;
            staleResult->requestId = ocrRequestId_;
            staleResult->imageGeneration = ocrImageGeneration;
            staleResult->editInput = ocrAfterRedact;
            staleResult->sourcePath = sourcePath;
            staleResult->result.success = true;
            staleResult->result.text = L"stale redaction text";
            HandleOcrReady(staleResult.release());
        }
        check(staleResultWorkspaceStarted && !ocrBusy_ && !ocrOverlay_.IsVisible() &&
            !ocrAsyncGate_.CanCommit(staleResultTicket),
            L"stale OCR completion is discarded and settles the exact current request");

        // Run the real Chroma algorithm on the tool's input, then deliver its
        // actual output through the production commit handler. Pixel equality
        // detects crop-space and RGB edge-treatment losses during Session replay.
        const auto beforeChromaState = editWorkspaceRuntime_.Session().State();
        const auto beforeChromaNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        std::shared_ptr<DecodedImage> expectedChroma;
        const auto beforeChromaPresentation = currentImage_;
        controlledRestoreDelayMs_.store(220u);
        EnterChromaMode();
        check(IsChromaMode() && chromaSessionUsesDocument_,
            L"quick chroma enters shared DocumentSession");
        const auto cancelledChromaToken = pendingRestorePreviewToken_;
        check(editWorkspaceRuntime_.RestoreRequestActive() && !chromaWorkingImage_ &&
            chromaBusy_ && currentImage_ == beforeChromaPresentation,
            L"pending quick chroma preparation keeps LastGood and blocks stale sampling");
        ExitChromaModeDiscard();
        check(!IsChromaMode() && !chromaWorkingImage_ &&
            !editWorkspaceRuntime_.IsRestoreRequestCurrent(cancelledChromaToken),
            L"quick chroma exit retires its pending input before re-entry");
        EnterChromaMode();
        controlledRestoreDelayMs_.store(0u);
        check(waitRestoreIdleForEditTest(10000u) && chromaSessionBaseline_ &&
            chromaWorkingImage_ && !chromaBusy_,
            L"quick chroma accepts current Session pixels through the async preview owner before sampling");
        {
            wchar_t globalBuf[32]{};
            wchar_t localBuf[32]{};
            if (chromaGlobalButton_) GetWindowTextW(chromaGlobalButton_, globalBuf, static_cast<int>(std::size(globalBuf)));
            if (chromaLocalButton_) GetWindowTextW(chromaLocalButton_, localBuf, static_cast<int>(std::size(localBuf)));
            SetChromaCombineMode(ChromaCombineMode::Subtract);
            check(std::wstring(globalBuf) == L"全图同色" &&
                std::wstring(localBuf) == L"相连区域" &&
                !CanChromaRestore() &&
                chromaSubtractButton_ && !IsWindowEnabled(chromaSubtractButton_) &&
                chromaCombineMode_ != ChromaCombineMode::Subtract,
                L"quick chroma uses clear scope labels and disables Restore before any removal is applied");
        }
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
        SetChromaCombineMode(ChromaCombineMode::Subtract);
        check(CanChromaRestore() &&
            chromaSubtractButton_ && IsWindowEnabled(chromaSubtractButton_) &&
            chromaCombineMode_ == ChromaCombineMode::Subtract,
            L"quick chroma enables Restore after a removal is applied");
        SetChromaCombineMode(ChromaCombineMode::Add);
        std::wstring chromaReplayError;
        const auto replay = fasticc::RenderEditSession(*editWorkspaceRuntime_.OriginalPreview(),
            fileChromaState, {}, {}, &chromaReplayError);
        check(replay && expectedChroma && chromaReplayError.empty() &&
            replay->width == expectedChroma->width && replay->height == expectedChroma->height &&
            replay->srgbPixels == expectedChroma->srgbPixels,
            L"production Chroma handler preserves exact crop-space RGB/alpha pixels");
        FinishChromaMode();
        check(!IsChromaMode() && !CurrentEditSessionState().mask.chromaOperations.empty() && dirty_,
            L"chroma finish retains shared session state");
        check(waitRestoreIdleForEditTest(10000u) && expectedChroma && currentImage_ &&
            currentImage_->editPreview && currentImage_->srgbPixels == expectedChroma->srgbPixels &&
            bitmap_ && closeThumbnailWallOverCurrentCanvas(),
            L"thumbnail close retains the finished Chroma canvas");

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
        // Hold completion at the existing controlled production seam. UI
        // relayout may consume the mailbox before the next test instruction;
        // that timing must not turn the S1/S2 competition into a synchronous save.
        controlledRestoreSaveResult_.reset();
        controlledRestoreCaptureSave_ = true;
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
        while (!saveCompletionDispatched && GetTickCount64() < saveDeadline) {
            auto completion = controlledRestoreSaveResult_
                ? std::move(controlledRestoreSaveResult_) : recipeSaveMailbox_.TakeOldest();
            if (completion) {
                controlledRestoreCaptureSave_ = false;
                HandleRecipeSaveReady(completion.release());
                saveCompletionDispatched = true;
                continue;
            }
            Sleep(10u);
        }
        controlledRestoreCaptureSave_ = false;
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
        check(editWorkspaceRuntime_.Active() && editWorkspaceRuntime_.Session().Active() &&
            editActiveTool_ == fasticc::EditTool::ColorAdjustment && editorInspectorVisible_ &&
            IsWindowVisible(editorColorExposureButton_),
            L"edit workspace reuses quick DocumentSession and opens color adjustment by default");
        check(HistoryEquivalent(quickStateBeforeWorkspace, editWorkspaceRuntime_.Session().State()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickHistoryBeforeWorkspace && dirty_,
            L"edit workspace preserves quick state and history");
        // This is an explicit discard boundary for the in-memory controlled
        // test.  It must not invoke the interactive save/discard dialog.
        LeaveEditWorkspaceNow();
        const bool retainedPreview = !editWorkspaceRuntime_.Session().Active() &&
            !currentImageMatchesSource_ && currentImage_ && currentImage_->editPreview && bitmap_;
        check(retainedPreview && closeThumbnailWallOverCurrentCanvas(),
            L"thumbnail close retains the browse preview after editor exit");

        // Q08/Q09: a real Quick OneShot owns the workspace while its immutable
        // snapshot is queued.  Exercise every known late mutation/exit entry
        // through the production dispatcher, then hold the worker completion
        // at the existing controlled seam so the queued Ctrl+Z intent can be
        // observed before HandleRecipeSaveReady installs the disk boundary.
        const auto takeHeldEditSave = [&](std::unique_ptr<RecipeSaveAsyncResult>& completion) {
            const ULONGLONG deadline = GetTickCount64() + 15000u;
            while (!completion && GetTickCount64() < deadline) {
                if (controlledRestoreSaveResult_) {
                    completion = std::move(controlledRestoreSaveResult_);
                } else {
                    completion = recipeSaveMailbox_.TakeOldest();
                }
                if (!completion) Sleep(5u);
            }
            controlledRestoreCaptureSave_ = false;
            return static_cast<bool>(completion);
        };
        // The previous Chroma discard retains a preview that does not match
        // disk. Restore the real source via the existing handoff before a new
        // source-backed Quick entry; never relabel those preview pixels.
        OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
        check(!editWorkspaceRuntime_.Active() && !editWorkspaceRuntime_.Session().Active() &&
            !dirty_ && workspaceMode_ == WorkspaceMode::Normal &&
            SamePath(CurrentSourcePath(), sourcePath) && currentImage_ == sourceImage &&
            currentImageMatchesSource_ && displayedSourceIdentity_.valid &&
            SamePath(displayedSourceIdentityPath_, sourcePath),
            L"OneShot fixture restores source-backed browse identity");
        std::vector<BYTE> oneShotOriginalBytes;
        const bool oneShotOriginalRead = ReadImageFileBytes(sourcePath, oneShotOriginalBytes);
        const FileIdentityRecord oneShotOriginalIdentity = QueryFileIdentity(sourcePath);
        check(oneShotOriginalRead && oneShotOriginalIdentity.valid,
            L"OneShot disk-Undo fixture reads the isolated source bytes");

        EnterQuickCrop();
        const bool oneShotQuickEntered = editWorkspaceRuntime_.Active() &&
            editorPresentation_ == EditorPresentation::QuickOverlay &&
            editActiveTool_ == fasticc::EditTool::CropTransform && currentImage_;
        check(oneShotQuickEntered,
            L"OneShot regression enters Quick Crop through the production entry");
        if (oneShotQuickEntered) {
            HandleKey('F');
            check(editWorkspaceRuntime_.Active() && !ThumbnailInputActive(),
                L"Quick Crop keeps F inside the editor before confirmation");
            const float imageWidth = static_cast<float>(currentImage_->width);
            const float imageHeight = static_cast<float>(currentImage_->height);
            const float insetX = imageWidth >= 4.0f ? imageWidth * 0.1f : 0.0f;
            const float insetY = imageHeight >= 4.0f ? imageHeight * 0.1f : 0.0f;
            cropRectImage_ = D2D1::RectF(
                insetX, insetY,
                imageWidth >= 4.0f ? imageWidth - insetX : imageWidth,
                imageHeight >= 4.0f ? imageHeight - insetY : imageHeight);
            cropHasSelection_ = imageWidth >= 2.0f && imageHeight >= 2.0f;
            cropRotationDegrees_ = 0.0f;
            check(cropHasSelection_,
                L"OneShot regression supplies a production-valid crop selection");

            controlledRestoreSaveResult_.reset();
            controlledRestoreCaptureSave_ = true;
            int oneShotPromptCount = 0;
            const auto priorSaveWritePrompt = controlledSaveWritePrompt_;
            controlledSaveWritePrompt_ = [&](int& pressed, BOOL& remember) {
                ++oneShotPromptCount;
                pressed = kSavePromptOverwrite;
                remember = FALSE;
                return S_OK;
            };
            const bool oneShotConfirmed = cropHasSelection_ && ConfirmEditorCrop();
            controlledSaveWritePrompt_ = priorSaveWritePrompt;
            const bool oneShotQueued = oneShotConfirmed &&
                editCommitCoordinator_.Active() && editWorkspaceRuntime_.Active() &&
                editWorkspaceRuntime_.SaveBusy() &&
                recipeSave_.PendingCount() == 1u &&
                editCommitCoordinator_.ActiveRequest().presentation ==
                    fasticc::EditCommitPresentation::OneShot &&
                editCommitCoordinator_.ActiveRequest().writeMode ==
                    fasticc::EditCommitWriteMode::OverwriteOriginal &&
                editCommitCoordinator_.ActiveRequest().exitPolicy ==
                    fasticc::EditCommitExitPolicy::ExitOnSuccess &&
                editCommitCoordinator_.ActiveRequest().undoPolicy ==
                    fasticc::EditCommitUndoPolicy::InstallDiskBoundary;
            check(oneShotConfirmed && oneShotQueued,
                L"Quick Crop confirms and queues one immutable OneShot commit");
            check(oneShotPromptCount == 1,
                L"Quick Crop OneShot consumes one explicit overwrite prompt");

            if (oneShotQueued) {
                const auto queuedRequest = editCommitCoordinator_.ActiveRequest();
                const auto queuedState = editWorkspaceRuntime_.Session().State();
                const auto queuedRevision = editWorkspaceRuntime_.Session().Revision();
                const auto queuedHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
                const unsigned int queuedPending = recipeSave_.PendingCount();
                const std::size_t legacyUndoBefore = undoStack_.size();

                // Esc, C, the removed O shortcut, Ctrl+S and Full promotion all
                // arrive while the same SaveBusy owner is active.  Repeating
                // each action must leave the submitted request and live Session
                // unchanged; no second owner or queue entry is allowed.
                HandleKey(VK_ESCAPE);
                HandleKey(VK_ESCAPE);
                for (int repeat = 0; repeat != 2; ++repeat) {
                    HandleEditWorkspaceKeyRoute('C', false);
                    HandleEditWorkspaceKeyRoute('O', false);
                    HandleEditWorkspaceKeyRoute('S', true);
                }
                const bool fullPromotionFirst = EnterEditWorkspace();
                const bool fullPromotionSecond = EnterEditWorkspace();
                HandleEditWorkspaceKeyRoute('Z', true);
                HandleEditWorkspaceKeyRoute('Z', true);
                const auto& requestAfterQueuedInput = editCommitCoordinator_.ActiveRequest();
                check(!fullPromotionFirst && !fullPromotionSecond &&
                    recipeSave_.PendingCount() == queuedPending &&
                    editCommitCoordinator_.Active() && editWorkspaceRuntime_.Active() &&
                    editWorkspaceRuntime_.SaveBusy() &&
                    editWorkspaceRuntime_.Session().Revision() == queuedRevision &&
                    editWorkspaceRuntime_.Session().CurrentHistoryIndex() == queuedHistory &&
                    PersistentEquivalent(queuedState, editWorkspaceRuntime_.Session().State()) &&
                    editCommitCoordinator_.UndoRequested() &&
                    requestAfterQueuedInput.presentation == queuedRequest.presentation &&
                    requestAfterQueuedInput.writeMode == queuedRequest.writeMode &&
                    requestAfterQueuedInput.exitPolicy == queuedRequest.exitPolicy &&
                    requestAfterQueuedInput.undoPolicy == queuedRequest.undoPolicy &&
                    requestAfterQueuedInput.overwriteRule == queuedRequest.overwriteRule &&
                    requestAfterQueuedInput.postAction.kind == queuedRequest.postAction.kind &&
                    requestAfterQueuedInput.postAction.path == queuedRequest.postAction.path &&
                    requestAfterQueuedInput.postAction.index == queuedRequest.postAction.index,
                    L"queued OneShot swallows repeated Esc/C/O/Ctrl+S/Full without requeue or mutation");
                check(editCommitCoordinator_.UndoRequested(),
                    L"duplicate queued Ctrl+Z requests collapse to one disk-Undo intent");

                std::unique_ptr<RecipeSaveAsyncResult> oneShotCompletion;
                const bool completionHeld = takeHeldEditSave(oneShotCompletion);
                check(completionHeld && oneShotCompletion && oneShotCompletion->editSessionSave &&
                    oneShotCompletion->diskSaveAttempted && oneShotCompletion->diskSaved,
                    L"OneShot reaches the real save worker and yields a successful commit result");
                std::vector<BYTE> committedBytes;
                const bool committedRead = oneShotCompletion &&
                    ReadImageFileBytes(oneShotCompletion->outputPath.empty()
                        ? sourcePath : oneShotCompletion->outputPath, committedBytes);
                check(committedRead && committedBytes != oneShotOriginalBytes,
                    L"held OneShot result observes changed bytes on the isolated source file");
                if (oneShotCompletion) {
                    HandleRecipeSaveReady(oneShotCompletion.release());
                }

                std::vector<BYTE> restoredBytes;
                const bool restoredRead = ReadImageFileBytes(sourcePath, restoredBytes);
                check(restoredRead && restoredBytes == oneShotOriginalBytes &&
                    !editWorkspaceRuntime_.Active() && !editCommitCoordinator_.Active() &&
                    !recipeSave_.HasPending() && undoStack_.size() == legacyUndoBefore,
                    L"queued disk Undo restores isolated source bytes exactly once");
                check(oneShotOriginalIdentity.valid && QueryFileIdentity(sourcePath).valid,
                    L"queued disk Undo leaves a valid source identity");
                const bool diskRedoReady = restoredRead && restoredBytes == oneShotOriginalBytes &&
                    !editWorkspaceRuntime_.Session().Active() && !redoStack_.empty();
                check(diskRedoReady, L"disk Undo leaves a replayable browse edit");
                if (diskRedoReady) {
                    RedoLastEdit();
                    check(dirty_ && !currentImageMatchesSource_ && currentImage_ && bitmap_,
                        L"Redo after disk Undo restores an in-memory edit without a Session");
                    check(closeThumbnailWallOverCurrentCanvas(),
                        L"thumbnail close retains the Redo canvas after disk Undo");
                    std::vector<BYTE> bytesAfterRedo;
                    check(ReadImageFileBytes(sourcePath, bytesAfterRedo) &&
                        bytesAfterRedo == oneShotOriginalBytes,
                        L"Redo and thumbnail close leave the restored file bytes intact");
                    UndoLastEdit();
                }
                // Cleanup follows the assertion so a failed production exit
                // cannot be hidden by the controlled test's discard boundary.
                if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
            } else {
                controlledRestoreCaptureSave_ = false;
                if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
            }
        } else {
            controlledRestoreCaptureSave_ = false;
        }

        // Q09/Q10 opt-in production failure coverage.  The worker failure
        // cases deliberately live behind an environment switch because the
        // real edit-save error path owns a blocking MessageBox.  The default
        // unattended stage3 run therefore keeps its existing non-modal scope;
        // the parent controlled run enables this block and closes each dialog
        // through the normal UI automation path.
        const auto runOptInEditSaveFailureCases = [&]() {
            wchar_t enabledText[8]{};
            const DWORD enabledLength = GetEnvironmentVariableW(
                L"QIEWER_TEST_EDIT_SAVE_FAILURES", enabledText,
                static_cast<DWORD>(std::size(enabledText)));
            if (enabledLength == 0u || enabledLength >= std::size(enabledText) ||
                std::wcscmp(enabledText, L"1") != 0) {
                fasticc::AppendDiagnosticLog(
                    L"EDIT_SESSION_TEST", L"SKIP opt-in real edit-save failure cases");
                return;
            }

            wchar_t rootText[32768]{};
            const DWORD rootLength = GetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
                static_cast<DWORD>(std::size(rootText)));
            if (rootLength == 0u || rootLength >= std::size(rootText)) {
                check(false, L"opt-in edit-save failure cases have a controlled root");
                return;
            }

            const std::filesystem::path runRoot =
                std::filesystem::path(rootText) /
                (L"edit-save-failures-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                    std::to_wstring(GetTickCount64()));
            std::error_code runRootError;
            std::filesystem::create_directories(runRoot, runRootError);
            runRootError.clear();
            const bool runRootReady = std::filesystem::is_directory(runRoot, runRootError) &&
                !runRootError;
            check(runRootReady, L"opt-in edit-save failure cases create an isolated run root");
            if (!runRootReady) return;

            const auto sameHistoryItems = [](const auto& left, const auto& right) {
                if (left.size() != right.size()) return false;
                for (std::size_t index = 0u; index < left.size(); ++index) {
                    if (left[index].label != right[index].label ||
                        left[index].revision != right[index].revision ||
                        left[index].historyNodeId != right[index].historyNodeId) {
                        return false;
                    }
                }
                return true;
            };
            const auto snapshotSessionState = [&]() {
                const fasticc::DocumentSession& session = editWorkspaceRuntime_.Session();
                return session.State();
            };
            const auto snapshotSessionHistory = [&]() {
                const fasticc::DocumentSession& session = editWorkspaceRuntime_.Session();
                return session.History();
            };

            const auto runFailureCase = [&](bool requestUndo, const wchar_t* caseName) {
                const std::wstring prefix = std::wstring(caseName) + L": ";
                const auto caseCheck = [&](bool value, const wchar_t* detail) {
                    ++checks;
                    if (!value) ++failures;
                    fasticc::AppendDiagnosticLog(
                        L"EDIT_SESSION_TEST",
                        std::wstring(value ? L"PASS " : L"FAIL ") + prefix + detail);
                };

                const std::filesystem::path caseRoot = runRoot / std::filesystem::path(caseName);
                std::error_code caseError;
                std::filesystem::create_directories(caseRoot, caseError);
                caseError.clear();
                const bool caseRootReady = std::filesystem::is_directory(caseRoot, caseError) &&
                    !caseError;
                caseCheck(caseRootReady, L"creates an independent case directory");
                if (!caseRootReady) return;

                const std::wstring isolatedSource =
                    (caseRoot / L"source.png").wstring();
                const bool copiedSource = CopyFileW(
                    sourcePath.c_str(), isolatedSource.c_str(), TRUE) != FALSE;
                caseCheck(copiedSource, L"copies the source into the isolated case");
                if (!copiedSource) {
                    return;
                }

                // A regular file occupies the sibling backup directory name,
                // forcing CreateUndoCheckpoint() to use the controlled Undo
                // fallback copy.  The source handle below then tests only the
                // real ReplaceFileW/MoveFileExW publication failure.
                const std::filesystem::path undoSibling = caseRoot / L".qiewer_undo";
                HANDLE undoSiblingBlocker = CreateFileW(
                    undoSibling.c_str(), GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                const bool blockerReady = undoSiblingBlocker != INVALID_HANDLE_VALUE;
                caseCheck(blockerReady, L"occupies sibling undo name to force copy backup");
                if (blockerReady) CloseHandle(undoSiblingBlocker);
                if (!blockerReady) {
                    return;
                }

                // OpenResolvedPath is the existing source handoff.  It resets
                // any prior Session and binds the predecoded pixels to this
                // copied source identity; no original fixture is edited.
                OpenResolvedPath(isolatedSource, std::wstring{}, sourceImage);
                const bool caseBrowseReady = !editWorkspaceRuntime_.Active() &&
                    !editWorkspaceRuntime_.Session().Active() && !dirty_ &&
                    workspaceMode_ == WorkspaceMode::Normal &&
                    SamePath(CurrentSourcePath(), isolatedSource) &&
                    currentImage_ == sourceImage && currentImageMatchesSource_ &&
                    displayedSourceIdentity_.valid &&
                    SamePath(displayedSourceIdentityPath_, isolatedSource);
                caseCheck(caseBrowseReady, L"restores source-backed isolated browse identity");
                if (!caseBrowseReady) {
                    controlledRestoreCaptureSave_ = false;
                    if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
                    OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
                    return;
                }

                std::vector<BYTE> originalBytes;
                const FileIdentityRecord originalIdentity = QueryFileIdentity(isolatedSource);
                const bool originalRead = ReadImageFileBytes(isolatedSource, originalBytes);
                caseCheck(originalRead && originalIdentity.valid,
                    L"reads isolated source bytes and identity before failure");

                EnterQuickCrop();
                const bool entered = editWorkspaceRuntime_.Active() &&
                    editorPresentation_ == EditorPresentation::QuickOverlay &&
                    editActiveTool_ == fasticc::EditTool::CropTransform && currentImage_;
                caseCheck(entered, L"enters Quick Crop through the production entry");
                if (!entered) {
                    controlledRestoreCaptureSave_ = false;
                    if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
                    OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
                    return;
                }

                const auto preCommitState = snapshotSessionState();
                const auto preCommitRevision = editWorkspaceRuntime_.Session().Revision();
                const auto preCommitHistoryIndex =
                    editWorkspaceRuntime_.Session().CurrentHistoryIndex();

                const float imageWidth = static_cast<float>(currentImage_->width);
                const float imageHeight = static_cast<float>(currentImage_->height);
                const float insetX = imageWidth >= 4.0f ? imageWidth * 0.1f : 0.0f;
                const float insetY = imageHeight >= 4.0f ? imageHeight * 0.1f : 0.0f;
                cropRectImage_ = D2D1::RectF(
                    insetX, insetY,
                    imageWidth >= 4.0f ? imageWidth - insetX : imageWidth,
                    imageHeight >= 4.0f ? imageHeight - insetY : imageHeight);
                cropHasSelection_ = imageWidth >= 2.0f && imageHeight >= 2.0f;
                cropRotationDegrees_ = 0.0f;
                caseCheck(cropHasSelection_, L"supplies a production-valid crop selection");
                if (!cropHasSelection_) {
                    if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
                    OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
                    return;
                }

                // The handle intentionally shares READ|WRITE but omits DELETE.
                // Keep it alive until the worker result has been captured so the
                // physical publication cannot win between queueing and capture.
                HANDLE sourceLock = CreateFileW(
                    isolatedSource.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                const bool sourceLockReady = sourceLock != INVALID_HANDLE_VALUE;
                caseCheck(sourceLockReady, L"opens source lock with delete sharing denied");
                if (!sourceLockReady) {
                    controlledRestoreCaptureSave_ = false;
                    if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
                    OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
                    return;
                }

                controlledRestoreSaveResult_.reset();
                controlledRestoreCaptureSave_ = true;
                const bool confirmed = ConfirmEditorCrop();
                const bool queued = confirmed && editCommitCoordinator_.Active() &&
                    editWorkspaceRuntime_.Active() && editWorkspaceRuntime_.SaveBusy() &&
                    recipeSave_.PendingCount() == 1u &&
                    editCommitCoordinator_.ActiveRequest().presentation ==
                        fasticc::EditCommitPresentation::OneShot &&
                    editCommitCoordinator_.ActiveRequest().writeMode ==
                        fasticc::EditCommitWriteMode::OverwriteOriginal &&
                    editCommitCoordinator_.ActiveRequest().exitPolicy ==
                        fasticc::EditCommitExitPolicy::ExitOnSuccess &&
                    editCommitCoordinator_.ActiveRequest().undoPolicy ==
                        fasticc::EditCommitUndoPolicy::InstallDiskBoundary;
                caseCheck(confirmed && queued,
                    L"queues OneShot through ConfirmEditorCrop and ActiveRequest");
                if (!queued) {
                    controlledRestoreCaptureSave_ = false;
                    CloseHandle(sourceLock);
                    if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
                    OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
                    return;
                }

                const auto queuedState = snapshotSessionState();
                const auto queuedHistory = snapshotSessionHistory();
                const auto queuedRevision = editWorkspaceRuntime_.Session().Revision();
                const auto queuedHistoryIndex =
                    editWorkspaceRuntime_.Session().CurrentHistoryIndex();
                const auto queuedStateVersion = editWorkspaceRuntime_.Session().StateVersion();

                if (requestUndo) {
                    HandleEditWorkspaceKeyRoute('Z', true);
                    HandleEditWorkspaceKeyRoute('Z', true);
                    const fasticc::DocumentSession& session = editWorkspaceRuntime_.Session();
                    caseCheck(editCommitCoordinator_.UndoRequested() &&
                        session.Revision() == queuedRevision &&
                        session.CurrentHistoryIndex() == queuedHistoryIndex &&
                        session.StateVersion() == queuedStateVersion &&
                        PersistentEquivalent(queuedState, session.State()),
                        L"duplicate queued Ctrl+Z requests retain one intent without Session mutation");
                }

                std::unique_ptr<RecipeSaveAsyncResult> completion;
                const bool completionHeld = takeHeldEditSave(completion);
                const bool replacementFailure = completion && completion->editSessionSave &&
                    completion->diskSaveAttempted && !completion->diskSaved &&
                    completion->rendered &&
                    completion->error.find(L"无法覆盖源文件") != std::wstring::npos &&
                    (completion->error.find(L"Windows 错误代码：32") != std::wstring::npos ||
                        completion->error.find(L"Windows 错误代码：5") != std::wstring::npos) &&
                    completion->error.find(L"撤销备份") == std::wstring::npos;
                caseCheck(completionHeld && completion,
                    L"captures the real RecipeSaveWorker completion");
                caseCheck(replacementFailure,
                    L"worker result proves atomic replacement failure after backup");

                const std::wstring completionError = completion ? completion->error : std::wstring{};
                if (sourceLock != INVALID_HANDLE_VALUE) {
                    CloseHandle(sourceLock);
                    sourceLock = INVALID_HANDLE_VALUE;
                }
                controlledRestoreCaptureSave_ = false;
                if (completion) {
                    // This is the real completion path.  It deliberately opens
                    // the Qiewer error MessageBox; the parent controlled runner
                    // must close its IDOK before post-handler assertions run.
                    HandleRecipeSaveReady(completion.release());
                }

                std::vector<BYTE> afterBytes;
                const FileIdentityRecord afterIdentity = QueryFileIdentity(isolatedSource);
                const bool sourceUnchanged =
                    ReadImageFileBytes(isolatedSource, afterBytes) &&
                    afterBytes == originalBytes &&
                    SameFileIdentity(originalIdentity, afterIdentity);
                caseCheck(sourceUnchanged,
                    L"failed commit preserves isolated source bytes and identity");
                caseCheck(saveStatusWarning_ == L"编辑工作区保存失败，原文件未被替换",
                    L"failed completion exposes the production retained-source warning");
                caseCheck(completionHeld && !completionError.empty(),
                    L"captured failure retains a diagnostic error");
                caseCheck(!editWorkspaceRuntime_.SaveBusy() &&
                    !editCommitCoordinator_.Active() && recipeSave_.PendingCount() == 0u,
                    L"failed completion retires the exact save owner once");
                caseCheck(!recipeSave_.HasFailedSaves(),
                    L"EditSession failure does not enter legacy failed-save retry state");

                const fasticc::DocumentSession& sessionAfter = editWorkspaceRuntime_.Session();
                const auto afterState = sessionAfter.State();
                const auto afterHistory = sessionAfter.History();
                if (requestUndo) {
                    caseCheck(editWorkspaceRuntime_.Active() &&
                        editorPresentation_ == EditorPresentation::QuickOverlay &&
                        PersistentEquivalent(preCommitState, afterState) &&
                        sessionAfter.Revision() == preCommitRevision &&
                        sessionAfter.CurrentHistoryIndex() == preCommitHistoryIndex &&
                        sameHistoryItems(queuedHistory, afterHistory) &&
                        !sessionAfter.HasUnsavedChanges() && !dirty_,
                        L"failed queued Undo falls back to the initial Session exactly once");
                    const auto fallbackState = afterState;
                    const auto fallbackHistory = afterHistory;
                    const auto fallbackRevision = sessionAfter.Revision();
                    const auto fallbackHistoryIndex = sessionAfter.CurrentHistoryIndex();
                    const auto fallbackStateVersion = sessionAfter.StateVersion();
                    HandleEditWorkspaceKeyRoute('Z', true);
                    const fasticc::DocumentSession& afterDuplicateUndo = editWorkspaceRuntime_.Session();
                    caseCheck(PersistentEquivalent(fallbackState, afterDuplicateUndo.State()) &&
                        sameHistoryItems(fallbackHistory, afterDuplicateUndo.History()) &&
                        afterDuplicateUndo.Revision() == fallbackRevision &&
                        afterDuplicateUndo.CurrentHistoryIndex() == fallbackHistoryIndex &&
                        afterDuplicateUndo.StateVersion() == fallbackStateVersion,
                        L"post-fallback Ctrl+Z cannot consume another history entry");
                } else {
                    caseCheck(editWorkspaceRuntime_.Active() &&
                        editorPresentation_ == EditorPresentation::QuickOverlay &&
                        PersistentEquivalent(queuedState, afterState) &&
                        sessionAfter.Revision() == queuedRevision &&
                        sessionAfter.CurrentHistoryIndex() == queuedHistoryIndex &&
                        sessionAfter.StateVersion() == queuedStateVersion &&
                        sameHistoryItems(queuedHistory, afterHistory) &&
                        sessionAfter.HasUnsavedChanges() && dirty_ &&
                        quickEditAction_ == QuickEditAction::None,
                        L"failed OneShot without Undo retains dirty Session and Quick presentation");
                }

                // Restore the next fixture after all assertions; retain isolated
                // failure sources and backup evidence in the controlled root.
                if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
                OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
                caseCheck(!editWorkspaceRuntime_.Active() && !dirty_ &&
                    SamePath(CurrentSourcePath(), sourcePath) && currentImage_ == sourceImage &&
                    currentImageMatchesSource_ && displayedSourceIdentity_.valid &&
                    SamePath(displayedSourceIdentityPath_, sourcePath),
                    L"restores original source handoff for following tests");
            };

            runFailureCase(false, L"Q10-no-undo");
            runFailureCase(true, L"Q09-queued-undo");
        };
        runOptInEditSaveFailureCases();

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
        const auto clipboardLoadGeneration = imageLoad_.CurrentGeneration();
        HandleKey('F');
        check(!ThumbnailInputActive() && currentImage_ == clipboardImage &&
            imageLoad_.CurrentGeneration() == clipboardLoadGeneration,
            L"F leaves the transient clipboard canvas in ordinary view without a wall");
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
        check(waitRestoreIdleForEditTest(10000u) && chromaWorkingImage_ && !chromaBusy_,
            L"clipboard chroma waits for its exact transient Session input");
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

        // The memory-only source has neither a path nor a file identity. It
        // still uses the same Session snapshot renderer and currentness check,
        // entirely from the controlled fixture (no system clipboard access).
        ClipboardAsyncResult transientClipboardCopy{};
        transientClipboardCopy.generation = clipboardGeneration_.load();
        CaptureClipboardCopyCurrentness(transientClipboardCopy, CurrentSourcePath());
        const auto transientSnapshot =
            static_cast<const fasticc::EditWorkspaceRuntime&>(editWorkspaceRuntime_).Session().State();
        const auto transientSource = editWorkspaceRuntime_.OriginalPreview();
        std::shared_ptr<DecodedImage> transientFullSource;
        std::wstring transientCopyError;
        const HRESULT transientSourceHr = LoadClipboardCopySource(
            wicFactory_, {}, currentClipboardEncodedBytes_, transientSource, {},
            [] { return false; }, transientFullSource, &transientCopyError);
        const auto transientCopy = transientSourceHr == S_OK && transientFullSource
            ? PrepareClipboardCopyImage(transientFullSource, true, transientSnapshot,
                editWorkspaceRuntime_.Recipe(), [] { return false; }, &transientCopyError)
            : std::shared_ptr<DecodedImage>{};
        const auto expectedTransientRecipeSource = transientSource &&
            !editWorkspaceRuntime_.Recipe().Empty()
                ? fasticc::ApplyEditRecipe(*transientSource, editWorkspaceRuntime_.Recipe(),
                    [] { return false; }, &transientCopyError, &restoreExecutionService_)
                : transientSource;
        fasticc::EditSessionRenderResult transientRenderExecution{};
        const auto expectedTransientCopy = expectedTransientRecipeSource
            ? fasticc::RenderEditSession(*expectedTransientRecipeSource, transientSnapshot, {}, {},
                &transientCopyError, &restoreExecutionService_, &transientRenderExecution)
            : std::shared_ptr<DecodedImage>{};
        check(transientClipboardCopy.path.empty() && !transientClipboardCopy.sourceIdentity.valid &&
            transientClipboardCopy.sessionBacked && transientSourceHr == S_OK &&
            transientCopy && expectedTransientCopy &&
            transientCopy->srgbPixels == expectedTransientCopy->srgbPixels &&
            transientCopy->width == expectedTransientCopy->width &&
            transientCopy->height == expectedTransientCopy->height &&
            !transientRenderExecution.restoreDegraded &&
            (!transientRenderExecution.restoreRequested ||
                transientRenderExecution.restoreStatus == fasticc::RestoreSdkRunStatus::Success) &&
            IsClipboardCopyResultCurrent(transientClipboardCopy),
            L"transient clipboard source copies its current DocumentSession without a file identity");

        // Exercise the real queue admission too. Consume the retained result
        // inside this controlled handler before normal message dispatch, so
        // these tests never replace the system clipboard.
        const auto beforeCopyStateVersion = editWorkspaceRuntime_.Session().StateVersion();
        QueueClipboardCopy();
        const auto queuedClipboardGeneration = clipboardGeneration_.load();
        check(clipboardCopyBusy_ && editWorkspaceRuntime_.Session().StateVersion() == beforeCopyStateVersion,
            L"clipboard queue captures a read-only Session snapshot without invalidating its proof");
        std::unique_ptr<ClipboardAsyncResult> queuedClipboardResult;
        const auto clipboardDeadline = GetTickCount64() + 5000u;
        while (!queuedClipboardResult && GetTickCount64() < clipboardDeadline) {
            queuedClipboardResult = clipboardMailbox_.TakeOldest();
            if (!queuedClipboardResult) Sleep(2u);
        }
        check(queuedClipboardResult && queuedClipboardResult->image &&
            IsClipboardCopyResultCurrent(*queuedClipboardResult),
            L"production clipboard worker delivers the current Session rendition through its mailbox");
        unsigned clipboardPublications = 0u;
        controlledClipboardPublish_ = [&]() { ++clipboardPublications; return true; };
        controlledClipboardReadyBeforePublish_ = [&]() {
            ++clipboardGeneration_;
            clipboardCopyBusy_ = true;
        };
        HandleClipboardReady(queuedClipboardResult.release());
        controlledClipboardReadyBeforePublish_ = {};
        controlledClipboardPublish_ = {};
        check(clipboardPublications == 0u && clipboardCopyBusy_ &&
            clipboardGeneration_.load() != queuedClipboardGeneration,
            L"reentrant clipboard completion refuses old publication and preserves the replacement request");
        HandleClipboardTerminal(clipboardGeneration_.load());

        // Restore the original file-backed fixture before leaving this
        // controlled suite so later handlers observe the same source contract.
        ResetEditSession();
        SetWorkspaceMode(WorkspaceMode::Normal);
        OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
        check(!files_.empty() && currentIndex_ < files_.size() &&
            SamePath(CurrentSourcePath(), sourcePath) && currentImage_ == sourceImage &&
            transientSourceDisplayName_.empty() && !currentClipboardEncodedBytes_,
            L"controlled clipboard regression restores the file-backed fixture");
        const bool reopenedSession = editWorkspaceRuntime_.EnsureRasterEditSession(
            sourceImage, sourcePath, QueryFileIdentity(sourcePath));
        ClipboardAsyncResult sourceReplacementProbe = clipboardCopyAtFirstInvert;
        sourceReplacementProbe.generation = clipboardGeneration_.load();
        sourceReplacementProbe.loadGeneration = imageLoad_.CurrentGeneration();
        sourceReplacementProbe.recipeRevision = editWorkspaceRuntime_.Recipe().revision;
        sourceReplacementProbe.path = CurrentSourcePath();
        sourceReplacementProbe.previewGeneration = editWorkspaceRuntime_.CurrentPreviewGeneration();
        sourceReplacementProbe.sessionStateVersion = editWorkspaceRuntime_.Session().StateVersion();
        sourceReplacementProbe.sourceIdentity = editWorkspaceRuntime_.SourceIdentity();
        check(reopenedSession && sourceReplacementProbe.sessionBacked &&
            sourceReplacementProbe.documentId.value != editWorkspaceRuntime_.Document().Id().value &&
            sourceReplacementProbe.contextEpoch != editWorkspaceRuntime_.ContextEpoch() &&
            !IsClipboardCopyResultCurrent(sourceReplacementProbe),
            L"clipboard result is rejected after replacing its source Session even at the same path");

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

        editWorkspaceRuntime_.ResetWorkspace();
        ResetEditSession();
        currentImage_ = sourceImage;
        currentImageMatchesSource_ = true;
        dirty_ = false;
        InvertCurrentImage();
        const auto dirtyQuickState = CurrentEditSessionState();
        const auto dirtyQuickHistory = editWorkspaceRuntime_.Session().History().size();
        EnterQuickCrop();
        controlledEditExitChoice_ = 2253;
        HandleKey(VK_ESCAPE);
        controlledEditExitChoice_ = 0;
        check(editWorkspaceRuntime_.Active() && !FullEditorVisible() &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges() &&
            PersistentEquivalent(dirtyQuickState, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().History().size() == dirtyQuickHistory,
            L"dirty Quick C Esc cancel-exit preserves prior Session history and edits");

        // Exercise the native parameter label, EDIT and trackbar production routes.
        EndEditorParameterScrub();
        editWorkspaceRuntime_.ResetWorkspace();
        ResetEditSession();
        currentImage_ = sourceImage;
        currentImageMatchesSource_ = true;
        dirty_ = false;
        editorPresentation_ = EditorPresentation::Browse;
        check(EnterEditWorkspace(), L"parameter widgets enter the existing Full workspace");
        SelectEditTool(fasticc::EditTool::ColorAdjustment);
        editorInspectorScrollOffset_ = 0.0f;
        auto& exposureWidgets = editorParameterWidgets_[static_cast<std::size_t>(EditorParameterKind::Exposure)];
        auto& contrastWidgets = editorParameterWidgets_[static_cast<std::size_t>(EditorParameterKind::Contrast)];
        exposureWidgets.expanded = contrastWidgets.expanded = false;
        LayoutToolbarButtons();
        // A new same-gesture request cancels old work, while complete old
        // frames remain admissible until a newer frame is actually presented.
        // An empty old result must never use that frame allowance to toast.
        editWorkspaceRuntime_.CancelRestoreRequest();
        const auto cancelledEpoch = editWorkspaceRuntime_.BeginPreviewInteraction();
        const auto retiredToken = editWorkspaceRuntime_.BeginRestoreRequest();
        const auto newestToken = editWorkspaceRuntime_.BeginRestoreRequest();
        pendingRestorePreviewToken_ = newestToken;
        const auto errorResult = [&](auto token, fasticc::RestoreSdkRunStatus status) {
            auto result = std::make_unique<RestorePreviewAsyncResult>();
            result->token = token;
            result->interactionEpoch = cancelledEpoch;
            result->sourceVerified = true;
            result->sourcePath = editWorkspaceRuntime_.SourcePath();
            result->sourceIdentity = editWorkspaceRuntime_.SourceIdentity();
            result->documentId = editWorkspaceRuntime_.Document().Id();
            result->contextEpoch = editWorkspaceRuntime_.ContextEpoch();
            result->monitorProfile = monitorProfilePath_;
            result->execution.restoreStatus = status;
            result->error = L"无法生成颜色调整状态。";
            return result;
        };
        const auto toastBeforeCancellation = toastText_;
        HandleRestorePreviewReady(errorResult(retiredToken, fasticc::RestoreSdkRunStatus::Success));
        HandleRestorePreviewReady(errorResult(retiredToken, fasticc::RestoreSdkRunStatus::Cancelled));
        check(toastText_ == toastBeforeCancellation &&
            editWorkspaceRuntime_.IsRestoreRequestCurrent(newestToken),
            L"superseded empty colour results neither toast nor settle the newer request");
        HandleRestorePreviewReady(errorResult(newestToken, fasticc::RestoreSdkRunStatus::Failed));
        check(toastText_ == L"无法生成颜色调整状态。" &&
            !editWorkspaceRuntime_.RestoreRequestActive(),
            L"genuine current colour failure still reports its error and settles its request");
        toastText_ = toastBeforeCancellation;
        editWorkspaceRuntime_.EndPreviewInteraction();
        RefreshEditSessionPreview();
        const auto widgetHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto currentHistoryLabel = [&]() {
            const auto entries = editWorkspaceRuntime_.Session().History();
            return entries[editWorkspaceRuntime_.Session().CurrentHistoryIndex()].label;
        };
        // Exercise the native parameter label, EDIT scrub/insert/reset and trackbar production routes.
        const auto parameterValueText = [&](const EditorParameterWidgets& widgets) {
            wchar_t text[64]{};
            GetWindowTextW(widgets.value, text, static_cast<int>(std::size(text)));
            return std::wstring(text);
        };
        const auto parameterTitleText = [&](EditorParameterKind kind) {
            wchar_t text[64]{};
            const HWND control = EditorControlForParameter(kind);
            GetWindowTextW(control, text, static_cast<int>(std::size(text)));
            return std::wstring(text);
        };
        // Unfocused EDIT drag scrubs live (Normal), commits one checkpoint on mouse-up,
        // and does not alter title expand state.
        SetFocus(hwnd_);
        const double testDpiScale = static_cast<double>(currentDpi_ > 0u ? currentDpi_ : 96u) / 96.0;
        const int scrubDeadzonePx = std::max(3, static_cast<int>(std::lround(4.0 * testDpiScale)));
        SendMessageW(exposureWidgets.value, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        const int exposureScrubStepPixels = static_cast<int>(std::lround(20.0 * std::max(1.0, 3.0 * testDpiScale)));
        std::array<std::wstring, 3> exposureScrubValues{};
        std::array<std::wstring, 3> exposureScrubTitles{};
        for (int step = 1; step <= 3; ++step) {
            SendMessageW(exposureWidgets.value, WM_MOUSEMOVE, MK_LBUTTON,
                MAKELPARAM(10 + scrubDeadzonePx + step * exposureScrubStepPixels, 10));
            exposureScrubValues[static_cast<std::size_t>(step - 1)] = parameterValueText(exposureWidgets);
            exposureScrubTitles[static_cast<std::size_t>(step - 1)] = parameterTitleText(EditorParameterKind::Exposure);
        }
        const bool scrubFramesCorrect = (!exposureWidgets.expanded &&
            GetFocus() == hwnd_ && exposureScrubValues[0] == L"1.0" &&
            exposureScrubValues[1] == L"2.0" && exposureScrubValues[2] == L"3.0" &&
            exposureScrubTitles[0] == L"曝光 +1.0" && exposureScrubTitles[1] == L"曝光 +2.0" &&
            exposureScrubTitles[2] == L"曝光 +3.0" &&
            std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 3.0f) < 0.00001f &&
            editorParameterPreviewTimerArmed_ &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == widgetHistory);
        if (!scrubFramesCorrect) {
            fasticc::AppendDiagnosticLog(L"EDIT_SESSION_TEST", L"scrub-frame-detail values=" +
                exposureScrubValues[0] + L"," + exposureScrubValues[1] + L"," + exposureScrubValues[2] +
                L" titles=" + exposureScrubTitles[0] + L"," + exposureScrubTitles[1] + L"," + exposureScrubTitles[2] +
                L" focus=" + std::to_wstring(GetFocus() == hwnd_) +
                L" value=" + std::to_wstring(EditorParameterValue(EditorParameterKind::Exposure)) +
                L" previewTimer=" + std::to_wstring(editorParameterPreviewTimerArmed_) +
                L" history=" + std::to_wstring(editWorkspaceRuntime_.Session().CurrentHistoryIndex()) +
                L" expectedHistory=" + std::to_wstring(widgetHistory));
        }
        check(scrubFramesCorrect,
            L"each value-EDIT drag frame updates rounded text without stealing focus, with preview throttling");
        SendMessageW(exposureWidgets.value, WM_LBUTTONUP, 0,
            MAKELPARAM(10 + scrubDeadzonePx + 3 * exposureScrubStepPixels, 10));
        check(!exposureWidgets.expanded &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == widgetHistory + 1u,
            L"value-EDIT release preserves collapsed layout and creates one scrub checkpoint");
        check(currentHistoryLabel() == EditorParameterHistoryLabel(EditorParameterKind::Exposure),
            L"scrub history names its exact parameter and committed value");

        // Esc mid-drag cancels the scrub and restores pre-drag value without adding history.
        const auto beforeCancelScrubHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SendMessageW(exposureWidgets.value, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(exposureWidgets.value, WM_MOUSEMOVE, MK_LBUTTON,
            MAKELPARAM(10 - scrubDeadzonePx - exposureScrubStepPixels, 10));
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 2.0f) < 0.01f,
            L"dragging value-EDIT left decrements exposure live");
        HandleKey(VK_ESCAPE);
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 3.0f) < 0.0001f &&
            GetCapture() != exposureWidgets.value &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeCancelScrubHistory,
            L"Esc during value-EDIT scrub cancels drag and restores start value without history");

        // Alt+click explicitly resets; double-click is text selection only.
        const auto altReset = [&](HWND field) {
            BYTE saved[256]{}, keys[256]{};
            if (!GetKeyboardState(saved)) return;
            std::copy(std::begin(saved), std::end(saved), std::begin(keys));
            keys[VK_MENU] |= 0x80;
            SetKeyboardState(keys);
            SendMessageW(field, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
            SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
            SetKeyboardState(saved);
        };
        const auto beforeEditResetHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SendMessageW(exposureWidgets.value, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(exposureWidgets.value, WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
        check(GetFocus() == exposureWidgets.value &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeEditResetHistory,
            L"single click on value-EDIT enters insert mode immediately without adding history");
        SendMessageW(exposureWidgets.value, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(exposureWidgets.value, WM_LBUTTONUP, 0, MAKELPARAM(10, 10));
        DWORD selectionStart = 0, selectionEnd = 0;
        SendMessageW(exposureWidgets.value, EM_GETSEL,
            reinterpret_cast<WPARAM>(&selectionStart), reinterpret_cast<LPARAM>(&selectionEnd));
        check(GetFocus() == exposureWidgets.value && selectionStart == 0 &&
            selectionEnd == static_cast<DWORD>(GetWindowTextLengthW(exposureWidgets.value)) &&
            EditorParameterValue(EditorParameterKind::Exposure) == 3.0f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeEditResetHistory,
            L"double-click selects the entire value without resetting or adding history");
        SetWindowTextW(exposureWidgets.value, L"5");
        SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_ESCAPE, 0);
        check(GetFocus() == hwnd_ && EditorParameterValue(EditorParameterKind::Exposure) == 3.0f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeEditResetHistory,
            L"Escape cancels text edit without changing parameter history");
        altReset(exposureWidgets.value);
        check(!exposureWidgets.expanded && GetFocus() == hwnd_ &&
            EditorParameterValue(EditorParameterKind::Exposure) == 0.0f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeEditResetHistory + 1u,
            L"value-EDIT Alt+click resets once, unfocuses and preserves collapsed state");
        const float afterLabel = EditorParameterValue(EditorParameterKind::Exposure);

        // Title buttons ONLY toggle slider expansion on click; title drag and title double-click
        // never scrub or reset values.
        editWorkspaceRuntime_.Session().State().color.exposureEv = 0.75f;
        editWorkspaceRuntime_.Session().Checkpoint(L"标题仅展开测试");
        SyncEditorParameterWidgets(EditorParameterKind::Exposure, true);
        const auto titleBaselineHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SendMessageW(editorColorExposureButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorExposureButton_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(80, 10));
        SendMessageW(editorColorExposureButton_, WM_LBUTTONUP, 0, MAKELPARAM(80, 10));
        check(EditorParameterValue(EditorParameterKind::Exposure) == 0.75f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == titleBaselineHistory,
            L"dragging parameter title no longer scrubs value or adds history");
        SendMessageW(editorColorExposureButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorExposureButton_, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        check(exposureWidgets.expanded &&
            EditorParameterValue(EditorParameterKind::Exposure) == 0.75f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == titleBaselineHistory,
            L"single click on parameter title expands slider immediately");
        SendMessageW(editorColorExposureButton_, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorExposureButton_, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        check(!exposureWidgets.expanded &&
            EditorParameterValue(EditorParameterKind::Exposure) == 0.75f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == titleBaselineHistory,
            L"double click on parameter title does not reset value");
        // Explicit reset on expanded value-EDIT preserves expanded layout.
        SendMessageW(editorColorExposureButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorExposureButton_, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        check(exposureWidgets.expanded, L"title click re-expands slider");
        altReset(exposureWidgets.value);
        check(exposureWidgets.expanded && EditorParameterValue(EditorParameterKind::Exposure) == 0.0f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == titleBaselineHistory + 1u,
            L"value-EDIT Alt+click resets value while preserving expanded layout");

        const auto beforeToolSwitchHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SendMessageW(editorColorExposureButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorExposureButton_, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        check(!exposureWidgets.expanded, L"second single click collapses again before tool switch");
        SelectEditTool(fasticc::EditTool::CropTransform);
        HandleKey('F');
        check(editWorkspaceRuntime_.Active() && !ThumbnailInputActive(),
            L"Full Crop keeps F inside the editor");
        SelectEditTool(fasticc::EditTool::ColorAdjustment);
        check(!exposureWidgets.expanded &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeToolSwitchHistory,
            L"switching tools preserves collapsed layout without spurious history");

        SendMessageW(editorColorExposureButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorExposureButton_, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        SendMessageW(editorColorContrastButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
        SendMessageW(editorColorContrastButton_, WM_LBUTTONUP, 0, MAKELPARAM(20, 10));
        check(exposureWidgets.expanded && contrastWidgets.expanded,
            L"single clicks expand multiple parameters immediately without delay");
        wchar_t minimumText[32]{}, maximumText[32]{}, collapseText[32]{};
        GetWindowTextW(exposureWidgets.minimum, minimumText, static_cast<int>(std::size(minimumText)));
        GetWindowTextW(exposureWidgets.maximum, maximumText, static_cast<int>(std::size(maximumText)));
        GetWindowTextW(exposureWidgets.collapse, collapseText, static_cast<int>(std::size(collapseText)));
        check(exposureWidgets.expanded && std::wstring(minimumText) == L"-5" &&
            std::wstring(maximumText) == L"5" && collapseText[0] == L'\0',
            L"slider displays both numeric bounds and an unlabeled collapse glyph");
        SetFocus(exposureWidgets.value);
        check(GetFocus() == exposureWidgets.value,
            L"parameter numeric field retains native typing focus after EN_SETFOCUS");
        const auto numericInputHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SetWindowTextW(exposureWidgets.value, L"0.37");
        SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_RETURN, 0);
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 0.37f) < 0.0001f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == numericInputHistory + 1u && GetFocus() == hwnd_ &&
            parameterValueText(exposureWidgets) == L"0.37",
            L"parameter native numeric input commits exact decimals once on Enter");
        check(currentHistoryLabel() == L"曝光 0.37",
            L"numeric history records the decimal exposure alongside the exact Session value");
        const auto preciseValueHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SetFocus(exposureWidgets.value);
        SetFocus(hwnd_);
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 0.37f) < 0.0001f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == preciseValueHistory &&
            parameterValueText(exposureWidgets) == L"0.37",
            L"focusing and blurring an unchanged exposure display cannot quantize Session precision");
        UndoEditSessionState();
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - afterLabel) < 0.0001f,
            L"parameter numeric input shares normal Session Undo");
        RedoEditSessionState();
        const auto typedHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        for (const wchar_t* invalid : {L"", L"-", L"nan", L"1oops", L"inf"}) {
            SetFocus(exposureWidgets.value);
            SetWindowTextW(exposureWidgets.value, invalid);
            SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_RETURN, 0);
        }
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 0.37f) < 0.0001f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == typedHistory,
            L"parameter invalid and nonfinite numeric drafts preserve value and history");
        SetFocus(exposureWidgets.value);
        SetWindowTextW(exposureWidgets.value, L"4.2");
        SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_ESCAPE, 0);
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 0.37f) < 0.0001f && FullEditorVisible(),
            L"parameter numeric Escape cancels only its native draft");
        SendMessageW(exposureWidgets.slider, TBM_SETPOS, TRUE, 125);
        SendMessageW(hwnd_, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 125), reinterpret_cast<LPARAM>(exposureWidgets.slider));
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 1.25f) < 0.0001f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == typedHistory,
            L"parameter trackbar updates precise value without checkpointing each movement");
        SendMessageW(exposureWidgets.slider, TBM_SETPOS, TRUE, 175);
        SendMessageW(hwnd_, WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 175), reinterpret_cast<LPARAM>(exposureWidgets.slider));
        SendMessageW(hwnd_, WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 0), reinterpret_cast<LPARAM>(exposureWidgets.slider));
        check(std::fabs(EditorParameterValue(EditorParameterKind::Exposure) - 1.75f) < 0.0001f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == typedHistory + 1u && exposureWidgets.expanded &&
            editorParameterScrubKind_ == EditorParameterKind::None && !editorParameterPreviewTimerArmed_,
            L"parameter trackbar release retains slider and settles one normal preview/history interaction");
        check(currentHistoryLabel() == L"曝光 1.75",
            L"trackbar history records the decimal exposure while Session retains the precise value");
        SetFocus(exposureWidgets.value);
        SetWindowTextW(exposureWidgets.value, L"100");
        SetFocus(hwnd_);
        check(EditorParameterValue(EditorParameterKind::Exposure) == 5.0f,
            L"parameter numeric blur commits using the existing parameter bounds");
        SetFocus(exposureWidgets.value);
        SetWindowTextW(exposureWidgets.value, L"0.0001");
        SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_RETURN, 0);
        const auto preciseHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        SetFocus(exposureWidgets.value);
        SetFocus(hwnd_);
        check(EditorParameterValue(EditorParameterKind::Exposure) == 0.0001f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == preciseHistory &&
            parameterValueText(exposureWidgets) == L"0.0",
            L"rounded exposure display survives focus and blur without quantizing the precise Session value or adding history");
        SetFocus(exposureWidgets.value);
        SetWindowTextW(exposureWidgets.value, L"5");
        SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_RETURN, 0);
        editWorkspaceRuntime_.MarkSaveQueued();
        SetWindowTextW(exposureWidgets.value, L"-2");
        SendMessageW(exposureWidgets.value, WM_KEYDOWN, VK_RETURN, 0);
        SetFocus(hwnd_);
        SendMessageW(exposureWidgets.value, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(exposureWidgets.value, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(40, 10));
        SendMessageW(exposureWidgets.value, WM_LBUTTONUP, 0, MAKELPARAM(40, 10));
        check(EditorParameterValue(EditorParameterKind::Exposure) == 5.0f &&
            editorParameterScrubKind_ == EditorParameterKind::None,
            L"parameter input and value-EDIT drag cannot edit while save owns the workspace");
        editWorkspaceRuntime_.MarkSaveFailed();
        UpdateToolbarState();
        SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditorParameterCollapseBase +
            static_cast<UINT>(EditorParameterKind::Exposure), BN_CLICKED), reinterpret_cast<LPARAM>(exposureWidgets.collapse));
        const auto collapsedInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
        const auto collapsedExposure = std::find_if(collapsedInspector.parameters.begin(), collapsedInspector.parameters.end(),
            [](const auto& row) { return row.kind == EditorParameterKind::Exposure; });
        const bool exposureInline = collapsedExposure != collapsedInspector.parameters.end() &&
            collapsedExposure->sliderInline && collapsedExposure->sliderVisible;
        check(!exposureWidgets.expanded && (IsWindowVisible(exposureWidgets.slider) != FALSE) == exposureInline &&
            !IsWindowVisible(exposureWidgets.collapse) && !IsWindowVisible(exposureWidgets.minimum) &&
            !IsWindowVisible(exposureWidgets.maximum) && contrastWidgets.expanded &&
            EditorParameterValue(EditorParameterKind::Exposure) == 5.0f,
            L"collapse hides parameter details, preserves an inline slider and leaves the value unchanged");

        // Both panes retain independent offsets and reserve a dedicated gutter.
        const auto beforePaneScrollHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        for (std::size_t i = static_cast<std::size_t>(EditorParameterKind::Exposure); i < kEditorParameterCount; ++i)
            editorParameterWidgets_[i].expanded = true;
        LayoutToolbarButtons();
        check(IsWindowVisible(editorInspectorScrollBar_),
            L"overflowing expanded parameters expose their own scrollbar above history");
        const auto reservedShell = CurrentEditorShellLayout();
        const auto reservedInspector = CurrentEditorInspectorLayout(reservedShell);
        check(std::fabs(reservedShell.historyHeader.bottom - reservedShell.historyHeader.top -
                UiF(38.0f)) <= UiF(1.0f),
            L"history title uses compact 38-DIP height with DPI pixel rounding");
        check(reservedInspector.scrollbarVisible &&
            reservedInspector.content.right <= reservedInspector.scrollbar.left &&
            reservedInspector.scrollbar.right <= reservedInspector.viewport.right,
            L"parameter content reserves the scrollbar gutter before controls and cards are laid out");
        SendMessageW(hwnd_, WM_VSCROLL, MAKEWPARAM(SB_BOTTOM, 0), reinterpret_cast<LPARAM>(editorInspectorScrollBar_));
        const auto bottomInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
        const auto bottomGrainSize = std::find_if(bottomInspector.parameters.begin(), bottomInspector.parameters.end(),
            [](const auto& row) { return row.kind == EditorParameterKind::GrainSize; });
        const auto bottomColorReset = std::find_if(bottomInspector.actions.begin(), bottomInspector.actions.end(),
            [](const auto& action) { return action.id == fasticc::EditorInspectorActionId::ColorReset; });
        check(std::fabs(editorInspectorScrollOffset_ - bottomInspector.maximumScrollOffsetPx) < 0.01f &&
            bottomGrainSize != bottomInspector.parameters.end() && bottomGrainSize->visible &&
            bottomColorReset != bottomInspector.actions.end() && bottomColorReset->visible &&
            IsWindowVisible(editorEffectsGrainSizeButton_) && IsWindowVisible(editorColorResetButton_) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforePaneScrollHistory,
            L"parameter scrollbar reaches the final grain-size and action rows without changing history");
        auto& grainSizeWidgets = editorParameterWidgets_[static_cast<std::size_t>(EditorParameterKind::GrainSize)];
        SetFocus(grainSizeWidgets.value);
        SetWindowTextW(grainSizeWidgets.value, L"77");
        CommitEditorParameterInput(EditorParameterKind::GrainSize);
        ResetEditorParameter(editorEffectsGrainSizeButton_);
        check(EditorParameterValue(EditorParameterKind::GrainSize) == fasticc::kGrainSizeDefault,
            L"grain size uses the Session default when reset through the production handler");
        check(currentHistoryLabel() == L"重置颗粒大小 25",
            L"reset history names the parameter and restored value");
        // Mouse wheel over sidebar titles, value edits, and sliders scrolls the inspector
        // instead of changing parameter values.
        const float scrollBeforeWheel = editorInspectorScrollOffset_;
        const float grainBeforeWheel = EditorParameterValue(EditorParameterKind::GrainSize);
        const auto historyBeforeWheel = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        RECT grainValueRect{};
        GetWindowRect(grainSizeWidgets.value, &grainValueRect);
        const LPARAM wheelPt = MAKELPARAM((grainValueRect.left + grainValueRect.right) / 2,
            (grainValueRect.top + grainValueRect.bottom) / 2);
        SendMessageW(grainSizeWidgets.value, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), wheelPt);
        SendMessageW(editorEffectsGrainSizeButton_, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), wheelPt);
        SendMessageW(grainSizeWidgets.slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), wheelPt);
        check(editorInspectorScrollOffset_ < scrollBeforeWheel &&
            EditorParameterValue(EditorParameterKind::GrainSize) == grainBeforeWheel &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == historyBeforeWheel,
            L"sidebar mouse wheel only scrolls inspector and never modifies parameters");
        for (const auto& entry : {
                std::pair{EditorParameterKind::Vibrance, L"自然饱和"},
                std::pair{EditorParameterKind::Lightness, L"明度"},
                std::pair{EditorParameterKind::Shadows, L"阴影"},
                std::pair{EditorParameterKind::Hue, L"色相"}}) {
            const auto oldValue = EditorParameterValue(entry.first);
            auto& widgets = editorParameterWidgets_[static_cast<std::size_t>(entry.first)];
            SetFocus(hwnd_);
            const int dragDelta = (oldValue > 0.0f ? -1 : 1) * std::max(6, Ui(10));
            SendMessageW(widgets.value, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 10));
            SendMessageW(widgets.value, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(20 + dragDelta, 10));
            SendMessageW(widgets.value, WM_LBUTTONUP, 0, MAKELPARAM(20 + dragDelta, 10));
            const auto label = currentHistoryLabel();
            check(label == EditorParameterHistoryLabel(entry.first) && label.find(entry.second) == 0u,
                L"value-EDIT scrub history identifies the actual colour parameter and value");
            UndoEditSessionState();
            check(EditorParameterValue(entry.first) == oldValue,
                L"parameter-specific history retains the existing Undo state semantics");
        }
        // Transform expand edit supports scrub and Alt+click reset inside CropTransform.
        SelectEditTool(fasticc::EditTool::CropTransform);
        SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::ExpandMargins);
        SetFocus(hwnd_);
        const auto expandDragStartVersion = editWorkspaceRuntime_.Session().StateVersion();
        const auto expandDragStartCrop = CurrentEditSessionState().crop;
        const int expandDragPx = std::max(8, Ui(16));
        SendMessageW(transformExpandTopEdit_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(transformExpandTopEdit_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(10 + expandDragPx, 10));
        SendMessageW(transformExpandTopEdit_, WM_LBUTTONUP, 0, MAKELPARAM(10 + expandDragPx, 10));
        check(editorTransformExpandTopPx_ > 0u && editorCanvasTransformDraft_ &&
            fasticc::CropStateEqual(expandDragStartCrop, CurrentEditSessionState().crop) &&
            editWorkspaceRuntime_.Session().StateVersion() == expandDragStartVersion,
            L"transform expand top EDIT horizontal drag updates only the draft");
        altReset(transformExpandTopEdit_);
        check(editorTransformExpandTopPx_ == 0u && GetFocus() == hwnd_,
            L"transform expand top EDIT Alt+click resets margin to zero");
        // Mask tolerance EDIT in Full Editor supports scrub and Alt+click reset to 30.
        const DWORD savedMaskDispatchDelay = controlledRestoreDelayMs_.exchange(220u);
        const ULONGLONG ordinaryMaskDispatchStarted = GetTickCount64();
        SelectEditTool(fasticc::EditTool::Mask);
        const ULONGLONG ordinaryMaskDispatchMs = GetTickCount64() - ordinaryMaskDispatchStarted;
        check(ordinaryMaskDispatchMs < 150u && pendingRestorePreviewToken_.Valid() &&
            !chromaWorkingImage_ && editWorkspaceRuntime_.RestoreRequestActive(),
            L"Mask selection dispatches preparation without synchronous input rendering");
        controlledRestoreDelayMs_.store(savedMaskDispatchDelay);
        check(waitRestoreIdleForEditTest(10000u) && chromaWorkingImage_ && chromaSessionBaseline_,
            L"Mask inputs become available through the owner-qualified worker");
        LayoutToolbarButtons();
        SetFocus(hwnd_);
        const int chromaDragPx = scrubDeadzonePx + 3 * std::max(1, Ui(3));
        SendMessageW(chromaToleranceEdit_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(10, 10));
        SendMessageW(chromaToleranceEdit_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(10 + chromaDragPx, 10));
        SendMessageW(chromaToleranceEdit_, WM_LBUTTONUP, 0, MAKELPARAM(10 + chromaDragPx, 10));
        check(chromaTolerance_ > 30 && IsWindowVisible(chromaToleranceEdit_),
            L"mask tolerance EDIT horizontal drag adjusts tolerance live inside Full Editor");
        altReset(chromaToleranceEdit_);
        check(chromaTolerance_ == 30 && GetFocus() == hwnd_,
            L"mask tolerance EDIT Alt+click resets tolerance to default 30");
        SelectEditTool(fasticc::EditTool::ColorAdjustment);
        // The history panel auto-collapses in short Full Editor windows. This
        // fixture verifies tail-follow while the panel is visible; make that
        // presentation precondition explicit so the check is independent of
        // the current window height/DPI.
        editorHistoryVisible_ = true;
        const auto historyBeforeFixture = editWorkspaceRuntime_.Session().History();
        FollowEditorHistoryTailIfAdded(historyBeforeFixture.empty() ? 0u : historyBeforeFixture.back().historyNodeId,
            historyBeforeFixture.size(), EditorHistoryPanelRect());
        editHistoryScrollOffset_ = 0.0f;
        const float contrastBeforeAppend = EditorParameterValue(EditorParameterKind::Contrast);
        const float contrastForAppend = contrastBeforeAppend < 99.0f
            ? contrastBeforeAppend + 1.0f : contrastBeforeAppend - 1.0f;
        SetEditorParameterValue(EditorParameterKind::Contrast, contrastForAppend, false);
        editWorkspaceRuntime_.Session().Checkpoint(L"scrollable history fixture");
        auto appendedHistory = editWorkspaceRuntime_.Session().History();
        FollowEditorHistoryTailIfAdded(appendedHistory.back().historyNodeId, appendedHistory.size(),
            EditorHistoryPanelRect());
        check(editWorkspaceRuntime_.Session().CurrentHistoryIndex() == appendedHistory.size() - 1u &&
            std::fabs(editHistoryScrollOffset_ - EditHistoryMaximumScroll(EditorHistoryPanelRect(), appendedHistory.size())) < 0.01f,
            L"new history entries follow the Session tail to the bottom and keep its cursor row current");
        for (int i = 0; i < 23; ++i) {
            SetEditorParameterValue(EditorParameterKind::Contrast, static_cast<float>((i % 2) * 10), false);
            editWorkspaceRuntime_.Session().Checkpoint(L"scrollable history fixture");
            appendedHistory = editWorkspaceRuntime_.Session().History();
            FollowEditorHistoryTailIfAdded(appendedHistory.back().historyNodeId, appendedHistory.size(),
                EditorHistoryPanelRect());
        }
        editorHistoryVisible_ = true;
        LayoutToolbarButtons();
        const auto paneScrollHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        check(IsWindowVisible(editorHistoryScrollBar_),
            L"history exposes a separate scrollbar when rows exceed its own viewport");
        SendMessageW(hwnd_, WM_VSCROLL, MAKEWPARAM(SB_BOTTOM, 0), reinterpret_cast<LPARAM>(editorHistoryScrollBar_));
        check(std::fabs(editHistoryScrollOffset_ - EditHistoryMaximumScroll(EditorHistoryPanelRect(),
                editWorkspaceRuntime_.Session().History().size())) < 0.01f &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == paneScrollHistory,
            L"history scrollbar reaches the final rows without jumping to another history entry");
        SendMessageW(hwnd_, WM_VSCROLL, MAKEWPARAM(SB_TOP, 0), reinterpret_cast<LPARAM>(editorHistoryScrollBar_));
        check(editHistoryScrollOffset_ == 0.0f,
            L"history scrollbar independently returns to the first rows");
        const auto historyBeforeJump = editWorkspaceRuntime_.Session().History();
        const std::size_t branchIndex = 2u;
        const auto historyPanel = EditorHistoryPanelRect();
        const int historyClickX = static_cast<int>(std::lround(historyPanel.left + UiF(20.0f)));
        const int historyClickY = static_cast<int>(std::lround(historyPanel.top + UiF(6.0f) +
            static_cast<float>(branchIndex) * UiF(30.0f) + UiF(15.0f)));
        const bool selectedEarlierHistory = HandleEditHistoryClick(historyClickX, historyClickY);
        check(selectedEarlierHistory && editWorkspaceRuntime_.Session().CurrentHistoryIndex() == branchIndex &&
            editWorkspaceRuntime_.Session().CanRedo() && editHistoryScrollOffset_ == 0.0f,
            L"clicking an earlier row moves the Session cursor and keeps the user's history scroll position");
        const auto previousTailNodeId = historyBeforeJump.back().historyNodeId;
        const float branchStartValue = EditorParameterValue(EditorParameterKind::Contrast);
        SetEditorParameterValue(EditorParameterKind::Contrast,
            branchStartValue < 99.0f ? branchStartValue + 1.0f : branchStartValue - 1.0f, false);
        editWorkspaceRuntime_.Session().Checkpoint(L"branch at selected history cursor");
        auto branchedHistory = editWorkspaceRuntime_.Session().History();
        check(branchedHistory.size() == branchIndex + 2u &&
            branchedHistory.back().historyNodeId != previousTailNodeId &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == branchedHistory.size() - 1u &&
            !editWorkspaceRuntime_.Session().CanRedo(),
            L"a new edit from the selected old row discards its former future and appends a fresh branch");
        FollowEditorHistoryTailIfAdded(branchedHistory.back().historyNodeId, branchedHistory.size(),
            EditorHistoryPanelRect());
        for (int i = 0; i < 24; ++i) {
            const float currentContrast = EditorParameterValue(EditorParameterKind::Contrast);
            SetEditorParameterValue(EditorParameterKind::Contrast,
                currentContrast < 99.0f ? currentContrast + 1.0f : currentContrast - 1.0f, false);
            editWorkspaceRuntime_.Session().Checkpoint(L"continued history branch");
            branchedHistory = editWorkspaceRuntime_.Session().History();
            FollowEditorHistoryTailIfAdded(branchedHistory.back().historyNodeId, branchedHistory.size(),
                EditorHistoryPanelRect());
        }
        check(editWorkspaceRuntime_.Session().CurrentHistoryIndex() == branchedHistory.size() - 1u &&
            std::fabs(editHistoryScrollOffset_ - EditHistoryMaximumScroll(EditorHistoryPanelRect(), branchedHistory.size())) < 0.01f,
            L"appending on the new branch continues following its tail to the bottom");
        const float previousHistoryHeight = editorHistoryHeightDip_;
        const float previousParameterMaximum =
            CurrentEditorInspectorLayout(CurrentEditorShellLayout()).maximumScrollOffsetPx;
        editorHistoryHeightDip_ += 60.0f;
        LayoutToolbarButtons();
        check(CurrentEditorInspectorLayout(CurrentEditorShellLayout()).maximumScrollOffsetPx >= previousParameterMaximum,
            L"enlarging history recomputes the parameter scrollbar from the remaining upper viewport");
        editorHistoryVisible_ = false;
        LayoutToolbarButtons();
        check(!IsWindowVisible(editorHistoryScrollBar_) &&
            CurrentEditorInspectorLayout(CurrentEditorShellLayout()).maximumScrollOffsetPx <= previousParameterMaximum,
            L"collapsed history retires its scrollbar and restores upper scrolling space");
        editorHistoryVisible_ = true;
        editorHistoryHeightDip_ = previousHistoryHeight;

        // Live quality audit for UI/Editor optimizations 1..5 in a running Viewer window.
        {
            // Item 1a: DirectWrite single-line formats enforce NO_WRAP + text measurement.
            check(timelineTextFormat_ &&
                timelineTextFormat_->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP &&
                editorInspectorTitleFormat_ &&
                editorInspectorTitleFormat_->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP &&
                editorInspectorHintFormat_ &&
                editorInspectorHintFormat_->GetWordWrapping() == DWRITE_WORD_WRAPPING_NO_WRAP,
                L"quality item1: single-line DWrite text formats enforce NO_WRAP");
            check(MeasureSingleLineTextWidth(L"包括子目录") >= UiF(50.0f) &&
                MeasureSingleLineTextWidth(L"排序 · 文件夹") >= UiF(60.0f),
                L"quality item1: MeasureSingleLineTextWidth measures Chinese single-line widths cleanly");

            // Item 2: Inspector & History reserve scrollbar gutter unconditionally (zero horizontal reflow).
            editorHistoryVisible_ = false;
            SelectEditTool(fasticc::EditTool::ColorAdjustment);
            for (std::size_t i = static_cast<std::size_t>(EditorParameterKind::Exposure); i < kEditorParameterCount; ++i)
                editorParameterWidgets_[i].expanded = true;
            LayoutToolbarButtons();
            const auto overflowShell = CurrentEditorShellLayout();
            const auto overflowInspector = CurrentEditorInspectorLayout(overflowShell);
            SelectEditTool(fasticc::EditTool::CropTransform);
            LayoutToolbarButtons();
            auto nonOverflowShell = CurrentEditorShellLayout();
            // The shared image parameters can make even Crop scroll on a short desktop.
            // Use the same width and enough height to exercise the non-scrolling layout.
            nonOverflowShell.inspectorViewport.bottom += UiF(overflowInspector.contentHeightDip);
            const auto nonOverflowInspector = CurrentEditorInspectorLayout(nonOverflowShell);
            check(overflowInspector.maximumScrollOffsetPx > 0.0f &&
                nonOverflowInspector.maximumScrollOffsetPx == 0.0f &&
                std::fabs(overflowInspector.content.right - (overflowShell.inspectorViewport.right - UiF(kEditorScrollbarReserveDip))) < 0.01f &&
                std::fabs(nonOverflowInspector.content.right - (nonOverflowShell.inspectorViewport.right - UiF(kEditorScrollbarReserveDip))) < 0.01f &&
                std::fabs(overflowInspector.content.right - nonOverflowInspector.content.right) < 0.01f,
                L"quality item2: Inspector reserves 20 DIP scrollbar gutter regardless of scroll overflow");
            editorHistoryVisible_ = true;
            LayoutToolbarButtons();
            const auto histPanel = EditorHistoryPanelRect();
            const float expectedHistRight = std::max(histPanel.left + UiF(14.0f), histPanel.right - UiF(kEditorScrollbarReserveDip));
            check(expectedHistRight <= histPanel.right - UiF(19.5f) &&
                EditHistoryMaximumScroll(histPanel, 1u) == 0.0f &&
                EditHistoryMaximumScroll(histPanel, 64u) > 0.0f,
                L"quality item2: History list reserves constant scrollbar gutter before and after overflow");

            // Item 3: Crop & 20 Inspector parameter value EDIT boxes remove WS_BORDER, match lock height,
            // center vertically, keep white interior in both WM_CTLCOLOREDIT and disabled WM_CTLCOLORSTATIC,
            // and render smooth rounded non-black borders.
            bool allEditsBorderlessCentered = cropPixelWidthEdit_ && cropPixelHeightEdit_ && cropAspectLockButton_;
            std::vector<HWND> roundedEdits;
            if (cropPixelWidthEdit_) roundedEdits.push_back(cropPixelWidthEdit_);
            if (cropPixelHeightEdit_) roundedEdits.push_back(cropPixelHeightEdit_);
            for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
                if (editorParameterWidgets_[i].value) roundedEdits.push_back(editorParameterWidgets_[i].value);
                else allEditsBorderlessCentered = false;
            }
            for (HWND edit : roundedEdits) {
                const LONG style = GetWindowLongW(edit, GWL_STYLE);
                const LONG exStyle = GetWindowLongW(edit, GWL_EXSTYLE);
                if (!IsWindow(edit) || (style & WS_BORDER) != 0 || (exStyle & WS_EX_CLIENTEDGE) != 0 ||
                    fasticc::GetCenteredEditFocusedFrameDip(edit) != 1 ||
                    !GetPropW(edit, fasticc::kCenteredEditBaseColorProp)) {
                    allEditsBorderlessCentered = false;
                    break;
                }
            }
            check(allEditsBorderlessCentered && roundedEdits.size() == 22u,
                L"quality item3: all 2 crop + 20 parameter edits use borderless rounded centering");

            const auto revealInspectorBounds = [&](const fasticc::ToolbarRectF& bounds,
                    const fasticc::ToolbarRectF& clip) {
                if (bounds.top < clip.top) {
                    ScrollEditorInspector(bounds.top - clip.top - 1.0f);
                } else if (bounds.bottom > clip.bottom) {
                    ScrollEditorInspector(bounds.bottom - clip.bottom + 1.0f);
                }
            };
            const auto revealInspectorAction = [&](fasticc::EditorInspectorActionId id) {
                const auto inspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
                const auto action = std::find_if(inspector.actions.begin(), inspector.actions.end(),
                    [id](const auto& item) { return item.id == id; });
                if (action != inspector.actions.end()) revealInspectorBounds(action->bounds, inspector.controlClip);
            };
            revealInspectorAction(fasticc::EditorInspectorActionId::CropWidth);
            RECT widthWin{}, heightWin{}, lockWin{}, widthClient{};
            GetWindowRect(cropPixelWidthEdit_, &widthWin);
            GetWindowRect(cropPixelHeightEdit_, &heightWin);
            GetWindowRect(cropAspectLockButton_, &lockWin);
            GetClientRect(cropPixelWidthEdit_, &widthClient);
            POINT widthClientOrigin{0, 0};
            ClientToScreen(cropPixelWidthEdit_, &widthClientOrigin);
            const int widthH = widthWin.bottom - widthWin.top;
            const int heightH = heightWin.bottom - heightWin.top;
            const int lockH = lockWin.bottom - lockWin.top;
            const int topPad = widthClientOrigin.y - widthWin.top;
            const int bottomPad = widthWin.bottom - (widthClientOrigin.y + (widthClient.bottom - widthClient.top));
            check(IsWindowVisible(cropPixelWidthEdit_) && IsWindowVisible(cropPixelHeightEdit_) &&
                IsWindowVisible(cropAspectLockButton_) && widthH == lockH && heightH == lockH &&
                topPad >= 3 && bottomPad >= 3 && std::abs(topPad - bottomPad) <= 1,
                L"quality item3: crop pixel edits match lock button height and vertically center client text");

            // Check disabled EDIT WM_CTLCOLORSTATIC + PaintSmoothRoundRect white/accent pixels.
            SelectEditTool(fasticc::EditTool::AutoOptimize);
            editWorkspaceRuntime_.Session().State().autoOptimize.enabled = false;
            UpdateToolbarState();
            LayoutToolbarButtons();
            const HWND disabledAutoEdit = editorParameterWidgets_[static_cast<std::size_t>(EditorParameterKind::AutoStrength)].value;
            const HWND enabledExposureEdit = editorParameterWidgets_[static_cast<std::size_t>(EditorParameterKind::Exposure)].value;
            bool ctColorWhiteValid = false;
            bool roundedSurfaceNonBlack = false;
            if (HDC screenDc = GetDC(hwnd_)) {
                HDC memDc = CreateCompatibleDC(screenDc);
                HBITMAP memBmp = memDc ? CreateCompatibleBitmap(screenDc, 80, 36) : nullptr;
                if (memDc && memBmp) {
                    HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
                    if (disabledAutoEdit && !IsWindowEnabled(disabledAutoEdit)) {
                        HBRUSH staticBrush = reinterpret_cast<HBRUSH>(SendMessageW(
                            hwnd_, WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(memDc), reinterpret_cast<LPARAM>(disabledAutoEdit)));
                        const COLORREF staticBk = GetBkColor(memDc);
                        const COLORREF staticFg = GetTextColor(memDc);
                        RECT r{0, 0, 16, 16};
                        if (staticBrush) FillRect(memDc, &r, staticBrush);
                        const COLORREF staticPx = GetPixel(memDc, 8, 8);
                        HBRUSH editBrush = reinterpret_cast<HBRUSH>(SendMessageW(
                            hwnd_, WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(memDc), reinterpret_cast<LPARAM>(enabledExposureEdit)));
                        const COLORREF editBk = GetBkColor(memDc);
                        if (editBrush) FillRect(memDc, &r, editBrush);
                        const COLORREF editPx = GetPixel(memDc, 8, 8);
                        ctColorWhiteValid = staticBk == RGB(255, 255, 255) &&
                            staticFg == RGB(0xA1, 0xA1, 0xAA) && staticPx == RGB(255, 255, 255) &&
                            editBk == RGB(255, 255, 255) && editPx == RGB(255, 255, 255);
                    }
                    const RECT b{0, 0, 80, 36};
                    qiewer::editorshell::PaintSmoothRoundRect(memDc, b, UiF(5.0f), RGB(246, 246, 246),
                        true, RGB(255, 255, 255), true, RGB(218, 222, 228), std::max(1.0f, UiF(1.0f)));
                    const COLORREF unfocusedEdge = GetPixel(memDc, 40, 0);
                    const COLORREF interiorPad = GetPixel(memDc, 40, 4);
                    bool anyBlackBorder = false;
                    for (int bx = 0; bx < 80 && !anyBlackBorder; ++bx) {
                        if (GetPixel(memDc, bx, 0) == RGB(0, 0, 0) || GetPixel(memDc, bx, 35) == RGB(0, 0, 0))
                            anyBlackBorder = true;
                    }
                    qiewer::editorshell::PaintSmoothRoundRect(memDc, b, UiF(5.0f), RGB(246, 246, 246),
                        true, RGB(255, 255, 255), true, RGB(181, 115, 53), std::max(1.0f, UiF(1.0f)));
                    const COLORREF focusedEdge = GetPixel(memDc, 40, 0);
                    roundedSurfaceNonBlack = !anyBlackBorder && interiorPad == RGB(255, 255, 255) &&
                        unfocusedEdge != focusedEdge && GetRValue(focusedEdge) > GetBValue(focusedEdge);
                    SelectObject(memDc, oldBmp);
                }
                if (memBmp) DeleteObject(memBmp);
                if (memDc) DeleteDC(memDc);
                ReleaseDC(hwnd_, screenDc);
            }
            check(ctColorWhiteValid && roundedSurfaceNonBlack,
                L"quality item3: disabled WM_CTLCOLORSTATIC & rounded border keep pure white fill with zero black border");

            // Item 4 & Item 5 inside EditTool::CropTransform:
            if (!editWorkspaceRuntime_.Session().State().crop.IsIdentity()) {
                editWorkspaceRuntime_.Session().State().crop = fasticc::CropTransformState{};
                editWorkspaceRuntime_.Session().Checkpoint(L"clean crop baseline");
            }
            editorHistoryVisible_ = false;
            SelectEditTool(fasticc::EditTool::CropTransform);
            waitRestoreIdleForEditTest(10000u);
            LayoutToolbarButtons();
            check(editorCropFlipHorizontalButton_ && editorCropFlipVerticalButton_ &&
                IsWindowVisible(editorCropFlipHorizontalButton_) && IsWindowVisible(editorCropFlipVerticalButton_),
                L"quality item4: CropTransform shows horizontal and vertical flip buttons");

            if (currentImage_ && currentImage_->width >= 20u && currentImage_->height >= 20u) {
                const float imgW = static_cast<float>(currentImage_->width);
                const float imgH = static_cast<float>(currentImage_->height);
                const D2D1_RECT_F initialSelection = D2D1::RectF(
                    imgW * 0.10f, imgH * 0.20f, imgW * 0.80f, imgH * 0.70f);
                const auto cropHistoryIndex = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
                const auto cropStateVersion = editWorkspaceRuntime_.Session().StateVersion();
                const auto committedBaseline = CurrentEditSessionState().crop;
                const auto cropUncommitted = [&] {
                    return editWorkspaceRuntime_.Session().CurrentHistoryIndex() == cropHistoryIndex &&
                        editWorkspaceRuntime_.Session().StateVersion() == cropStateVersion &&
                        fasticc::CropStateEqual(CurrentEditSessionState().crop, committedBaseline);
                };
                cropHasSelection_ = true;
                cropRectImage_ = initialSelection;
                cropRotationDegrees_ = 12.0f;

                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditorCropFlipHorizontal, BN_CLICKED),
                    reinterpret_cast<LPARAM>(editorCropFlipHorizontalButton_));
                const auto nearF = [](float a, float b) { return std::fabs(a - b) <= 0.05f; };
                const bool mirroredHImmediate = cropUncommitted() && EditorCropOrientation().flipHorizontal &&
                    !EditorCropOrientation().flipVertical &&
                    nearF(cropRectImage_.left, imgW * 0.20f) &&
                    nearF(cropRectImage_.right, imgW * 0.90f) &&
                    nearF(cropRectImage_.top, imgH * 0.20f) &&
                    nearF(cropRectImage_.bottom, imgH * 0.70f) &&
                    nearF(cropRotationDegrees_, -12.0f);
                waitRestoreIdleForEditTest(10000u);
                auto stagedState = CurrentEditSessionState();
                stagedState.crop = EditorCropOrientation();
                fasticc::EditSessionRenderOptions cropPreviewOptions{};
                cropPreviewOptions.applyCropTransform = false;
                const auto expectedFlipHPreview = editWorkspaceRuntime_.OriginalPreview()
                    ? fasticc::RenderEditSession(*editWorkspaceRuntime_.OriginalPreview(), stagedState, cropPreviewOptions)
                    : std::shared_ptr<DecodedImage>{};
                const bool flipHPreviewSynced = mirroredHImmediate && currentImage_ && expectedFlipHPreview &&
                    currentImage_->width == expectedFlipHPreview->width &&
                    currentImage_->height == expectedFlipHPreview->height &&
                    currentImage_->srgbPixels == expectedFlipHPreview->srgbPixels &&
                    cropHasSelection_ && nearF(cropRectImage_.left, imgW * 0.20f) &&
                    nearF(cropRotationDegrees_, -12.0f);
                check(flipHPreviewSynced,
                    L"quality item4: horizontal flip updates preview live and mirrors crop rect & rotation");

                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditorCropFlipVertical, BN_CLICKED),
                    reinterpret_cast<LPARAM>(editorCropFlipVerticalButton_));
                waitRestoreIdleForEditTest(10000u);
                check(cropUncommitted() && EditorCropOrientation().flipHorizontal &&
                    EditorCropOrientation().flipVertical &&
                    nearF(cropRectImage_.top, imgH * 0.30f) &&
                    nearF(cropRectImage_.bottom, imgH * 0.80f) &&
                    nearF(cropRotationDegrees_, 12.0f),
                    L"quality item4: vertical flip toggles live and mirrors crop rect & rotation");

                // Double-click CropModule card header to reset crop rect, rotation, and flips.
                auto cropInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
                const auto findCropModule = [](const auto& inspector) {
                    return std::find_if(inspector.cards.begin(), inspector.cards.end(),
                        [](const auto& card) { return card.id == fasticc::EditorCardId::CropModule; });
                };
                const auto initialCropModule = findCropModule(cropInspector);
                if (initialCropModule != cropInspector.cards.end()) {
                    revealInspectorBounds(initialCropModule->headerHit, cropInspector.clip);
                    cropInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
                }
                const auto cropModuleCard = findCropModule(cropInspector);
                bool cropModuleHeaderResetOk = false;
                if (cropModuleCard != cropInspector.cards.end() && cropModuleCard->canReset &&
                    cropModuleCard->headerHit.bottom > cropModuleCard->headerHit.top) {
                    const int hx = static_cast<int>(std::lround((cropModuleCard->headerHit.left + cropModuleCard->headerHit.right) * 0.5f));
                    const int hy = static_cast<int>(std::lround((cropModuleCard->headerHit.top + cropModuleCard->headerHit.bottom) * 0.5f));
                    if (HitTestEditorCardHeader(static_cast<float>(hx), static_cast<float>(hy)) == fasticc::EditorCardId::CropModule) {
                        const ULONGLONG now = GetTickCount64();
                        if (now <= suppressViewportDoubleClickUntil_) {
                            Sleep(static_cast<DWORD>(suppressViewportDoubleClickUntil_ - now + 1u));
                            while (GetTickCount64() <= suppressViewportDoubleClickUntil_) Sleep(1u);
                        }
                        SendMessageW(hwnd_, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(hx, hy));
                        waitRestoreIdleForEditTest(10000u);
                        cropModuleHeaderResetOk = !EditorCropOrientation().flipHorizontal &&
                            !EditorCropOrientation().flipVertical &&
                            nearF(cropRectImage_.left, 0.0f) &&
                            nearF(cropRectImage_.top, 0.0f) &&
                            nearF(cropRectImage_.right, imgW) &&
                            nearF(cropRectImage_.bottom, imgH) &&
                            nearF(cropRotationDegrees_, 0.0f) &&
                            cropUncommitted() && !editorCanvasTransformDraft_;
                    }
                }
                check(cropModuleHeaderResetOk,
                    L"quality item4: CropModule card header double-click resets crop and flips cleanly");

                // Restore initial selection & fine angle, flip horizontal once, and confirm crop ->
                // committed Session maps back to pre-flip space cleanly.
                cropRectImage_ = initialSelection;
                cropHasSelection_ = true;
                cropRotationDegrees_ = 12.0f;
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditorCropFlipHorizontal, BN_CLICKED),
                    reinterpret_cast<LPARAM>(editorCropFlipHorizontalButton_));
                waitRestoreIdleForEditTest(10000u);
                const bool confirmedCrop = ConfirmEditorCrop();
                waitRestoreIdleForEditTest(10000u);
                const auto& committedCrop = CurrentEditSessionState().crop;
                check(confirmedCrop && editWorkspaceRuntime_.Session().CurrentHistoryIndex() == cropHistoryIndex + 1u &&
                    editWorkspaceRuntime_.Session().StateVersion() == cropStateVersion + 1u &&
                    !editorCanvasTransformDraft_ && committedCrop.enabled && committedCrop.flipHorizontal &&
                    !committedCrop.flipVertical &&
                    std::fabs(committedCrop.left - 0.10) < 0.005 &&
                    std::fabs(committedCrop.top - 0.20) < 0.005 &&
                    std::fabs(committedCrop.right - 0.80) < 0.005 &&
                    std::fabs(committedCrop.bottom - 0.70) < 0.005 &&
                    std::fabs(committedCrop.rotationDegrees - 12.0) < 0.05,
                    L"quality item4: ConfirmEditorCrop maps flipped selection back to Session space 1:1");

                // Undo the single crop + flip checkpoint so Item 5 runs on the clean image.
                while (editWorkspaceRuntime_.Session().CanUndo() &&
                       !CurrentEditSessionState().crop.IsIdentity()) {
                    UndoEditSessionState();
                }
                waitRestoreIdleForEditTest(10000u);
                SelectEditTool(fasticc::EditTool::CropTransform);
                waitRestoreIdleForEditTest(10000u);
                const float cleanW = static_cast<float>(currentImage_->width);
                const float cleanH = static_cast<float>(currentImage_->height);
                cropHasSelection_ = true;
                cropRotationDegrees_ = 0.0f;
                cropRectImage_ = D2D1::RectF(cleanW * 0.20f, cleanH * 0.20f, cleanW * 0.80f, cleanH * 0.80f);
                LayoutToolbarButtons();

                // Item 5: rotation triggers anywhere outside the crop box, 4 curved cursors, upright crop frame & rotation fit.
                const D2D1_RECT_F scr = CropRectToScreen();
                const float diag = UiF(15.0f);
                const float farOut = UiF(72.0f);
                const float midX = (scr.left + scr.right) * 0.5f;
                const float midY = (scr.top + scr.bottom) * 0.5f;
                check(HitTestCrop(static_cast<int>(std::lround(scr.left - diag)), static_cast<int>(std::lround(scr.top - diag))) == CropDragMode::RotateTopLeft &&
                    HitTestCrop(static_cast<int>(std::lround(scr.right + diag)), static_cast<int>(std::lround(scr.top - diag))) == CropDragMode::RotateTopRight &&
                    HitTestCrop(static_cast<int>(std::lround(scr.right + diag)), static_cast<int>(std::lround(scr.bottom + diag))) == CropDragMode::RotateBottomRight &&
                    HitTestCrop(static_cast<int>(std::lround(scr.left - diag)), static_cast<int>(std::lround(scr.bottom + diag))) == CropDragMode::RotateBottomLeft &&
                    IsCropRotateDragMode(HitTestCrop(static_cast<int>(std::lround(midX)), static_cast<int>(std::lround(scr.top - diag)))) &&
                    IsCropRotateDragMode(HitTestCrop(static_cast<int>(std::lround(midX)), static_cast<int>(std::lround(scr.bottom + diag)))) &&
                    IsCropRotateDragMode(HitTestCrop(static_cast<int>(std::lround(scr.left - diag)), static_cast<int>(std::lround(midY)))) &&
                    IsCropRotateDragMode(HitTestCrop(static_cast<int>(std::lround(scr.right + diag)), static_cast<int>(std::lround(midY)))) &&
                    IsCropRotateDragMode(HitTestCrop(static_cast<int>(std::lround(scr.right + farOut)), static_cast<int>(std::lround(midY)))),
                    L"quality item5: HitTestCrop detects rotation anywhere outside the crop box");
                const HCURSOR handCursor = LoadCursorW(nullptr, IDC_HAND);
                const HCURSOR rotTL = GetCropRotateCursor(CropDragMode::RotateTopLeft);
                const HCURSOR rotTR = GetCropRotateCursor(CropDragMode::RotateTopRight);
                const HCURSOR rotBR = GetCropRotateCursor(CropDragMode::RotateBottomRight);
                const HCURSOR rotBL = GetCropRotateCursor(CropDragMode::RotateBottomLeft);
                check(rotTL && rotTR && rotBR && rotBL &&
                    rotTL != handCursor && rotTR != handCursor && rotBR != handCursor && rotBL != handCursor &&
                    rotTL != rotTR && rotTL != rotBR && rotTL != rotBL &&
                    rotTR != rotBR && rotTR != rotBL && rotBR != rotBL,
                    L"quality item5: GetCropRotateCursor builds 4 distinct custom curved rotation cursors");

                // Dragging from outside the right edge rotates the crop box through the production pointer path.
                const int rotStartX = static_cast<int>(std::lround(scr.right + diag));
                const int rotStartY = static_cast<int>(std::lround(midY));
                const int rotEndY = static_cast<int>(std::lround(midY + UiF(32.0f)));
                SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(rotStartX, rotStartY));
                SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(rotStartX, rotEndY));
                SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(rotStartX, rotEndY));
                check(std::fabs(cropRotationDegrees_) > 0.5f && cropHasSelection_,
                    L"quality item5: dragging outside a crop edge rotates the selection");

                // Full Editor Crop Esc clears the selection while staying in CropTransform so
                // a subsequent click summons full-image crop and dragging marquee-selects.
                const auto editCropMouse = [&](UINT message, float u, float v) {
                    const auto image = DestinationRect();
                    const int mx = static_cast<int>(std::lround(image.left + (image.right - image.left) * u));
                    const int my = static_cast<int>(std::lround(image.top + (image.bottom - image.top) * v));
                    SendMessageW(hwnd_, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(mx, my));
                };
                HandleKey(VK_ESCAPE);
                check(editWorkspaceRuntime_.Active() && FullEditorVisible() &&
                    editActiveTool_ == fasticc::EditTool::CropTransform && !cropHasSelection_,
                    L"full editor crop first Esc clears crop box while keeping CropTransform active");
                editCropMouse(WM_LBUTTONDOWN, 0.5f, 0.5f);
                editCropMouse(WM_LBUTTONUP, 0.5f, 0.5f);
                check(editActiveTool_ == fasticc::EditTool::CropTransform && cropHasSelection_ &&
                    cropRectImage_.left == 0.0f && cropRectImage_.top == 0.0f &&
                    cropRectImage_.right == cleanW && cropRectImage_.bottom == cleanH,
                    L"full editor crop click after Esc summons full-image crop box again");
                HandleKey(VK_ESCAPE);
                check(editActiveTool_ == fasticc::EditTool::CropTransform && !cropHasSelection_,
                    L"full editor crop Esc after re-click clears box again");
                cropAspectSelection_ = CropAspectPreset::Free;
                editCropMouse(WM_LBUTTONDOWN, 0.20f, 0.20f);
                editCropMouse(WM_MOUSEMOVE, 0.65f, 0.65f);
                editCropMouse(WM_LBUTTONUP, 0.65f, 0.65f);
                check(editActiveTool_ == fasticc::EditTool::CropTransform && cropHasSelection_ &&
                    cropRectImage_.left > 0.0f && cropRectImage_.right < cleanW &&
                    cropRectImage_.top > 0.0f && cropRectImage_.bottom < cleanH,
                    L"full editor crop drag after Esc marquee-selects a new sub-crop");
                HandleKey(VK_ESCAPE);
                HandleKey(VK_ESCAPE);
                check(editWorkspaceRuntime_.Active() && FullEditorVisible() &&
                    editActiveTool_ == fasticc::EditTool::None && !cropHasSelection_,
                    L"full editor crop second Esc exits CropTransform tool");
                SelectEditTool(fasticc::EditTool::CropTransform);
                cropHasSelection_ = true;
                cropRectImage_ = D2D1::RectF(cleanW * 0.20f, cleanH * 0.20f, cleanW * 0.80f, cleanH * 0.80f);

                cropRotationDegrees_ = 18.0f;
                const auto uprightCorners = CropScreenCorners();
                const D2D1_RECT_F fittedRotated = CropRectFittedToRotation(18.0f, D2D1::RectF(0.0f, 0.0f, cleanW, cleanH));
                check(std::fabs(uprightCorners[0].y - uprightCorners[1].y) < 0.01f &&
                    std::fabs(uprightCorners[1].x - uprightCorners[2].x) < 0.01f &&
                    (fittedRotated.right - fittedRotated.left) < cleanW &&
                    CropRotationFitsImage(18.0f, fittedRotated),
                    L"quality item5: crop frame stays upright during rotation and fits strictly inside rotated canvas");

                // FixedSize progressive disclosure, isolated preview, and explicit confirmation.
                cropHasSelection_ = false;
                cropRotationDegrees_ = 0.0f;
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::FixedSize);
                waitRestoreIdleForEditTest(10000u);
                check(!fitMode_ && std::fabs(CurrentScale() - 0.8f * FitScale()) < 0.0001f,
                    L"FixedSize starts at 80 percent of logical Fit");
                // Hidden unit selectors must not carry centimetres into pixel-only modes.
                SetTransformSizeUnit(TransformSizeUnit::Centimeters);
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::ExpandMargins);
                check(editorTransformUnit_ == TransformSizeUnit::Pixels,
                    L"Expand canvas uses pixels after leaving centimetre resize mode");
                SetTransformSizeUnit(TransformSizeUnit::Millimeters);
                check(editorTransformUnit_ == TransformSizeUnit::Pixels,
                    L"Hidden unit command cannot change canvas expansion units");
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::FixedSize);
                SetTransformSizeUnit(TransformSizeUnit::Centimeters);
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::Crop);
                check(editorTransformUnit_ == TransformSizeUnit::Pixels,
                    L"Crop uses pixels after leaving centimetre resize mode");
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::FixedSize);
                waitRestoreIdleForEditTest(10000u);
                revealInspectorAction(fasticc::EditorInspectorActionId::TransformApply);
                const bool initialFixedExactOk = editorTransformResizeLocked_ &&
                    !CurrentTransformResizeNeedsFitChoice() &&
                    transformFitContainButton_ && !IsWindowVisible(transformFitContainButton_) &&
                    transformApplyButton_ && IsWindowVisible(transformApplyButton_);
                check(initialFixedExactOk,
                    L"FixedSize defaults to ratio-locked, hides fit/bg and retains confirmation");
                // A drag must use the accepted texture, not launch a preview
                // render per sample. Release still submits the exact draft.
                const auto scrubFrame = currentImage_;
                const auto scrubBitmap = bitmap_;
                const auto scrubVersion = editWorkspaceRuntime_.Session().StateVersion();
                const UINT scrubW = editorTransformResizeWidthPx_;
                const UINT scrubH = editorTransformResizeHeightPx_;
                BeginTransformEditScrub(kEditTransformResizeWidth);
                UpdateTransformEditScrub(transformResizeWidthEdit_, kEditTransformResizeWidth,
                    static_cast<double>(scrubW) * 2.0);
                const auto scrubGeometry = CurrentCanvasScrubProjection();
                check(scrubGeometry && scrubGeometry->width == scrubW * 2u && scrubGeometry->height == scrubH * 2u &&
                    !editorTransformInstantApplyArmed_ && !pendingRestorePreviewToken_.generation &&
                    currentImage_ == scrubFrame && bitmap_ == scrubBitmap &&
                    editWorkspaceRuntime_.Session().StateVersion() == scrubVersion,
                    L"FixedSize scrub projects the same GPU frame without pixel requests or history writes");
                UpdateTransformEditScrub(transformResizeWidthEdit_, kEditTransformResizeWidth,
                    static_cast<double>(scrubW) * 3.0);
                check(CurrentCanvasScrubProjection() && !pendingRestorePreviewToken_.generation &&
                    currentImage_ == scrubFrame && bitmap_ == scrubBitmap,
                    L"Repeated FixedSize scrub samples still reuse the accepted GPU frame");
                EndTransformEditScrub(kEditTransformResizeWidth, true, true);
                check(waitRestoreIdleForEditTest(10000u) && !CurrentCanvasScrubProjection() &&
                    currentImage_ && currentImage_->outputWidth == scrubW * 3u &&
                    editWorkspaceRuntime_.Session().StateVersion() == scrubVersion,
                    L"Scrub release installs one accurate draft without a history checkpoint");
                ResetEditorCanvasTransformState();
                waitRestoreIdleForEditTest(10000u);
                const auto dpiTestW = editorTransformResizeWidthPx_;
                const auto dpiTestH = editorTransformResizeHeightPx_;
                const auto dpiTestOriginal = EffectiveEditDpi();
                check(SetValidatedTransformResize(301u, 201u, 100u), L"DPI test baseline accepted");
                SetTransformSizeUnit(TransformSizeUnit::Centimeters);
                check(SetValidatedTransformDpi(150u, 301u, 201u, 100u) &&
                    editorTransformResizeWidthPx_ == 452u && editorTransformResizeHeightPx_ == 302u &&
                    SetValidatedTransformDpi(100u, 301u, 201u, 100u) &&
                    editorTransformResizeWidthPx_ == 301u && editorTransformResizeHeightPx_ == 201u,
                    L"Physical-unit DPI scrub uses a stable gesture baseline without accumulated rounding");
                SetTransformSizeUnit(TransformSizeUnit::Pixels);
                check(SetValidatedTransformDpi(200u) && editorTransformResizeWidthPx_ == 301u &&
                    editorTransformResizeHeightPx_ == 201u,
                    L"Pixel-unit DPI changes metadata without changing pixel dimensions");
                check(SetValidatedTransformResize(dpiTestW, dpiTestH, dpiTestOriginal), L"Restore original resize controls");
                UpdateEditorTransformControlTexts();
                const auto initialTransformCrop = CurrentEditSessionState().crop;
                const auto initialTransformVersion = editWorkspaceRuntime_.Session().StateVersion();
                const auto initialTransformHistory = editWorkspaceRuntime_.Session().History().size();
                const auto initialTransformIndex = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
                const float fixedViewScale = CurrentScale();

                const HCURSOR arrowCursor = LoadCursorW(nullptr, IDC_ARROW);
                const auto viewportRect = ActiveImageViewportRect();
                const int bgX = (viewportRect.left + viewportRect.right) / 2;
                const int bgY = (viewportRect.top + viewportRect.bottom) / 2;
                SetCursor(arrowCursor);
                HandleMouseMove(bgX, bgY, 0);
                check(!CropOverlayInteractive() && GetCursor() == arrowCursor,
                    L"FixedSize canvas hover never flickers cursor back to IDC_CROSS");

                if (fasticc::CanvasResizeNeedsFitChoice(static_cast<UINT>(cleanW), static_cast<UINT>(cleanH),
                        static_cast<UINT>(cleanH), static_cast<UINT>(cleanW))) {
                    SwapTransformOrientation();
                    check(!editorTransformResizeLocked_ && CurrentTransformResizeNeedsFitChoice(),
                        L"Nonmatching swapped dimensions automatically release original-aspect lock");
                    ResetEditorCanvasTransformState();
                    ToggleTransformResizeLock();
                    ResetEditorCanvasTransformState();
                    waitRestoreIdleForEditTest(10000u);
                }
                ToggleTransformResizeLock();
                const UINT mismatchW = 1080u;
                const UINT mismatchH = (static_cast<UINT>(cleanW) == static_cast<UINT>(cleanH)) ? 720u : 1080u;
                const std::wstring mismatchDraft = std::to_wstring(mismatchH) + L".";
                revealInspectorAction(fasticc::EditorInspectorActionId::TransformResizeHeight);
                SetFocus(transformResizeHeightEdit_);
                SetWindowTextW(transformResizeWidthEdit_, std::to_wstring(mismatchW).c_str());
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditTransformResizeWidth, EN_CHANGE),
                    reinterpret_cast<LPARAM>(transformResizeWidthEdit_));
                SetWindowTextW(transformResizeHeightEdit_, mismatchDraft.c_str());
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditTransformResizeHeight, EN_CHANGE),
                    reinterpret_cast<LPARAM>(transformResizeHeightEdit_));
                const auto mismatchInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
                const auto findMismatchAction = [&](fasticc::EditorInspectorActionId actionId) {
                    return std::find_if(mismatchInspector.actions.begin(), mismatchInspector.actions.end(),
                        [actionId](const auto& item) { return item.id == actionId; });
                };
                const auto mismatchOutputAct = findMismatchAction(fasticc::EditorInspectorActionId::TransformImageOutput);
                const auto mismatchProposal = ProjectCurrentEditorCanvasTransform();
                const auto mismatchSource = EditorTransformGroupSourceDimensions();
                const auto mismatchOutput = mismatchProposal ? fasticc::ResolveCropOutputDimensions(
                    mismatchSource.width, mismatchSource.height, *mismatchProposal) : fasticc::RecipeDimensions{};
                const UINT mismatchDpi = mismatchProposal && mismatchProposal->outputDpi
                    ? mismatchProposal->outputDpi : (editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u ? editSourceDpi_ : 72u);
                const std::wstring mismatchExpected = std::to_wstring(mismatchOutput.width) + L" × " +
                    std::to_wstring(mismatchOutput.height) + L" px · " + std::to_wstring(mismatchDpi) + L" DPI";
                check(mismatchProposal && mismatchOutputAct != mismatchInspector.actions.end() &&
                    mismatchOutputAct->readOnlyValue == mismatchExpected && mismatchOutputAct->emphasizeValue,
                    L"Image parameter output row agrees with validated live resize proposal before debounce");
                const auto fitContainAct = findMismatchAction(fasticc::EditorInspectorActionId::TransformFitContain);
                const auto fitCoverAct = findMismatchAction(fasticc::EditorInspectorActionId::TransformFitCover);
                const auto bgWhiteAct = findMismatchAction(fasticc::EditorInspectorActionId::TransformExpandBgWhite);
                const bool expandedOnMismatch = !editorTransformResizeLocked_ &&
                    CurrentTransformResizeNeedsFitChoice() &&
                    editorTransformLastLayoutNeedsFitChoice_ &&
                    fitContainAct != mismatchInspector.actions.end() &&
                    fitCoverAct != mismatchInspector.actions.end() &&
                    bgWhiteAct != mismatchInspector.actions.end() &&
                    static_cast<bool>(IsWindowVisible(transformFitContainButton_)) == fitContainAct->visible &&
                    static_cast<bool>(IsWindowVisible(transformFitCoverButton_)) == fitCoverAct->visible &&
                    static_cast<bool>(IsWindowVisible(transformExpandBgWhiteButton_)) == bgWhiteAct->visible;
                check(expandedOnMismatch,
                    L"FixedSize unlocks and reveals fit/background controls immediately when target ratio differs");

                SendMessageW(hwnd_, WM_TIMER, kEditorTransformInstantApplyTimerId, 0);
                waitRestoreIdleForEditTest(10000u);
                wchar_t focusedDraftBuf[32]{};
                GetWindowTextW(transformResizeHeightEdit_, focusedDraftBuf, static_cast<int>(std::size(focusedDraftBuf)));
                check(editorCanvasTransformDraft_ && editorCanvasTransformDraft_->crop.HasResize() &&
                    editorCanvasTransformDraft_->crop.resizeWidthPx == mismatchW &&
                    editorCanvasTransformDraft_->crop.resizeHeightPx == mismatchH &&
                    fasticc::CropStateEqual(initialTransformCrop, CurrentEditSessionState().crop) &&
                    editWorkspaceRuntime_.Session().StateVersion() == initialTransformVersion &&
                    editWorkspaceRuntime_.Session().History().size() == initialTransformHistory &&
                    GetFocus() == transformResizeHeightEdit_ &&
                    std::wstring(focusedDraftBuf) == mismatchDraft,
                    L"FixedSize debounce previews an independent draft without clobbering focused edit text or history");
                const auto mismatchView = DestinationRect();
                const auto mismatchPixels = ViewportImageSize();
                check(!fitMode_ && std::fabs(CurrentScale() - fixedViewScale) < 0.0001f &&
                    std::fabs(mismatchView.right - mismatchView.left - mismatchPixels.cx * fixedViewScale) < 0.1f &&
                    mismatchPixels.cx == static_cast<float>(mismatchW) && mismatchPixels.cy == static_cast<float>(mismatchH),
                    L"FixedSize accepted preview uses logical output pixels at the original view scale");

                const UINT exactHalfW = std::max<UINT>(2u, static_cast<UINT>(std::lround(cleanW * 0.5f)));
                const UINT exactHalfH = std::max<UINT>(2u, static_cast<UINT>(std::lround(cleanH * 0.5f)));
                SetWindowTextW(transformResizeWidthEdit_, std::to_wstring(exactHalfW).c_str());
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditTransformResizeWidth, EN_CHANGE),
                    reinterpret_cast<LPARAM>(transformResizeWidthEdit_));
                SetWindowTextW(transformResizeHeightEdit_, std::to_wstring(exactHalfH).c_str());
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kEditTransformResizeHeight, EN_CHANGE),
                    reinterpret_cast<LPARAM>(transformResizeHeightEdit_));
                const auto matchedInspector = CurrentEditorInspectorLayout(CurrentEditorShellLayout());
                const auto findMatchedAction = [&](fasticc::EditorInspectorActionId actionId) {
                    return std::find_if(matchedInspector.actions.begin(), matchedInspector.actions.end(),
                        [actionId](const auto& item) { return item.id == actionId; });
                };
                const bool collapsedOnManualMatch = !editorTransformResizeLocked_ &&
                    !CurrentTransformResizeNeedsFitChoice() &&
                    !editorTransformLastLayoutNeedsFitChoice_ &&
                    findMatchedAction(fasticc::EditorInspectorActionId::TransformFitContain) == matchedInspector.actions.end() &&
                    findMatchedAction(fasticc::EditorInspectorActionId::TransformExpandBgWhite) == matchedInspector.actions.end() &&
                    !IsWindowVisible(transformFitContainButton_) &&
                    !IsWindowVisible(transformExpandBgWhiteButton_);
                check(collapsedOnManualMatch,
                    L"FixedSize hides fit/background controls even while unlocked when manually typed dimensions match source ratio");
                SendMessageW(hwnd_, WM_TIMER, kEditorTransformInstantApplyTimerId, 0);
                waitRestoreIdleForEditTest(10000u);
                check(editorCanvasTransformDraft_ &&
                    editorCanvasTransformDraft_->crop.resizeWidthPx == exactHalfW &&
                    editorCanvasTransformDraft_->crop.resizeHeightPx == exactHalfH &&
                    editWorkspaceRuntime_.Session().StateVersion() == initialTransformVersion &&
                    editWorkspaceRuntime_.Session().History().size() == initialTransformHistory,
                    L"FixedSize repeated input leaves the same committed history");
                SetFocus(hwnd_);
                check(ConfirmEditorCanvasTransform() && !editorCanvasTransformDraft_ &&
                    CurrentEditSessionState().crop.HasResize() &&
                    CurrentEditSessionState().crop.resizeWidthPx == exactHalfW &&
                    CurrentEditSessionState().crop.resizeHeightPx == exactHalfH &&
                    editWorkspaceRuntime_.Session().StateVersion() == initialTransformVersion + 1u &&
                    editWorkspaceRuntime_.Session().CurrentHistoryIndex() == initialTransformIndex + 1u &&
                    editWorkspaceRuntime_.Session().History().size() == initialTransformIndex + 2u &&
                    !editWorkspaceRuntime_.Session().CanRedo(),
                    L"FixedSize confirmation commits exactly one history node and retires the redo branch");
                const auto confirmedVersion = editWorkspaceRuntime_.Session().StateVersion();
                check(ConfirmEditorCanvasTransform() && editWorkspaceRuntime_.Session().StateVersion() == confirmedVersion,
                    L"FixedSize repeated unchanged confirmation does not create history");
                waitRestoreIdleForEditTest(10000u);

                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::ExpandMargins);
                waitRestoreIdleForEditTest(10000u);
                // Exercise the production value-input helpers without committing
                // changes, then restore the original UI projection.
                const auto validBefore = CurrentEditSessionState().crop;
                const auto versionBefore = editWorkspaceRuntime_.Session().StateVersion();
                const auto [expandW, expandH] = EditExpandBaseDimensions();
                const bool asymmetricSet = SetValidatedTransformExpandMargins({3u, 4u, 5u, 6u});
                const bool unchangedWidth = SetValidatedTransformExpandEdge(true, expandW + 8u);
                const auto unchangedMargins = CurrentTransformExpandMargins();
                const bool changedWidth = SetValidatedTransformExpandEdge(true, expandW + 161u);
                const auto changedMargins = CurrentTransformExpandMargins();
                const bool rejectedSize = !SetValidatedTransformExpandEdge(true, 65536u);
                const bool rejectedPadding = !SetValidatedTransformPadding(0, 0xffffffffu);
                const auto afterRejected = CurrentTransformExpandMargins();
                check(expandW > 0u && expandH > 0u && asymmetricSet && unchangedWidth &&
                    unchangedMargins.left == 3u && unchangedMargins.right == 5u && changedWidth &&
                    changedMargins.left == 80u && changedMargins.right == 81u &&
                    changedMargins.top == 4u && changedMargins.bottom == 6u &&
                    rejectedSize && rejectedPadding && afterRejected.left == changedMargins.left &&
                    afterRejected.right == changedMargins.right && afterRejected.top == changedMargins.top &&
                    afterRejected.bottom == changedMargins.bottom &&
                    fasticc::CropStateEqual(validBefore, CurrentEditSessionState().crop) &&
                    editWorkspaceRuntime_.Session().StateVersion() == versionBefore,
                    L"Expand input preserves unchanged asymmetric margins and rejects oversize proposals before Session writes");
                SyncTransformDraftFromSession(true);
                revealInspectorAction(fasticc::EditorInspectorActionId::TransformApply);
                SetCursor(arrowCursor);
                HandleMouseMove(bgX, bgY, 0);
                check(!CropOverlayInteractive() && GetCursor() == arrowCursor &&
                    transformApplyButton_ && IsWindowVisible(transformApplyButton_),
                    L"ExpandMargins canvas hover preserves IDC_ARROW and retains confirmation");
                check(fitMode_ && CanvasExpansionMustFit(),L"ExpandMargins enters and retains Fit");
                const auto beforeCancelCrop = CurrentEditSessionState().crop;
                const auto beforeCancelVersion = editWorkspaceRuntime_.Session().StateVersion();
                check(SetValidatedTransformExpandMargins({7u, 9u, 11u, 13u}), L"Expand draft input accepted");
                PreviewEditorCanvasTransformLive();
                check(editorCanvasTransformDraft_.has_value() && fitMode_,
                    L"Expand draft created for live preview without leaving Fit");
                ResetEditorCanvasTransformState();
                check(!editorCanvasTransformDraft_ &&
                    fasticc::CropStateEqual(beforeCancelCrop, CurrentEditSessionState().crop) &&
                    editWorkspaceRuntime_.Session().StateVersion() == beforeCancelVersion,
                    L"Expand reset discards the draft without changing earlier confirmed edits");

                SetFocus(hwnd_);
                ResetEditorCanvasTransformState();
                SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::Crop);
                waitRestoreIdleForEditTest(10000u);
            }
            editorHistoryVisible_ = true;
        }

        // Restore the exact browse presentation held by the caller before checking Browse/Compare/Chroma chrome.
        editWorkspaceRuntime_.CancelRestoreRequest();
        pendingRestorePreviewToken_ = {};
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        editorPresentation_ = EditorPresentation::Browse;
        editWorkspacePresentationReady_ = false;
        editActiveTool_ = fasticc::EditTool::None;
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

        // Item 1b: Browse/Compare thumbnail chrome adaptive layout & filter popup alignment + Compare/Chroma bars.
        {
            const bool savedFilterExpanded = normalThumbnailFilterExpanded_;
            const int savedComparePane = thumbnailChromeActiveComparePane_;
            normalThumbnailFilterExpanded_ = true;
            thumbnailChromeActiveComparePane_ = 0;

            const auto normalChrome = BuildNormalThumbnailBrowserChromeLayout();
            check(normalChrome.searchField.right > normalChrome.searchField.left + UiF(40.0f) &&
                (normalChrome.searchRecursiveToggle.right - normalChrome.searchRecursiveToggle.left) - UiF(40.0f) >=
                    MeasureSingleLineTextWidth(normalChrome.searchScopeLabel) - UiF(0.5f) &&
                (normalChrome.sortButton.right - normalChrome.sortButton.left) - UiF(42.0f) >=
                    MeasureSingleLineTextWidth(normalChrome.sortLabel) - UiF(0.5f) &&
                normalChrome.customFilterResetButton.left >= normalChrome.popupPanel.left + UiF(12.0f) &&
                normalChrome.customFilterApplyButton.left > normalChrome.customFilterResetButton.right &&
                normalChrome.customFilterApplyButton.right <= normalChrome.popupPanel.right - UiF(12.0f),
                L"quality item1: normal thumbnail browser & filter popup avoid wrapping and overlap");

            const auto compareChrome = BuildCompareThumbnailBrowserChromeLayout(0);
            check(compareChrome.searchField.right > compareChrome.searchField.left + UiF(36.0f) &&
                (compareChrome.searchRecursiveToggle.right - compareChrome.searchRecursiveToggle.left) - UiF(40.0f) >=
                    MeasureSingleLineTextWidth(compareChrome.searchScopeLabel) - UiF(0.5f) &&
                (compareChrome.sortButton.right - compareChrome.sortButton.left) - UiF(42.0f) >=
                    MeasureSingleLineTextWidth(compareChrome.sortLabel) - UiF(0.5f) &&
                !compareChrome.showQuickFilterPills &&
                compareChrome.customFilterResetButton.left >= compareChrome.popupPanel.left + UiF(12.0f) &&
                compareChrome.customFilterApplyButton.left > compareChrome.customFilterResetButton.right &&
                compareChrome.customFilterApplyButton.right <= compareChrome.popupPanel.right - UiF(12.0f),
                L"quality item1: compare thumbnail browser & filter popup avoid wrapping and overlap");

            const auto narrowChrome = BuildThumbnailBrowserChromeLayout(
                D2D1::RectF(0.0f, 0.0f, UiF(420.0f), UiF(270.0f)), 0);
            check(narrowChrome.resultCountRect.top > narrowChrome.sizeSmallButton.bottom &&
                narrowChrome.resultCountRect.bottom <= narrowChrome.grid.top &&
                !narrowChrome.resultCountLabel.empty(),
                L"02A: narrow Compare browser keeps its count in a visible status row");

            const std::wstring cropName = L"_DSC3883_crop.jpg";
            const float cropTailWidth = MeasureCompareInfoTextWidth(L"…crop", true) + UiF(0.5f);
            const auto croppedLabel = BuildCompareFilenamePresentation(cropName, cropTailWidth);
            check(CompareRuleSuffixForFilename(cropName) == L"crop" &&
                (croppedLabel == L"…crop" || croppedLabel == L"crop") &&
                !fasticc::DescribeCompareFamilyPath(cropName).explicitVariant,
                L"02A: narrow Compare filename preserves the crop suffix without changing family matching");

            normalThumbnailFilterExpanded_ = savedFilterExpanded;
            thumbnailChromeActiveComparePane_ = savedComparePane;

            const WorkspaceMode savedMode = workspaceMode_;
            EnsureCompareControls();
            workspaceMode_ = WorkspaceMode::Compare;
            LayoutToolbarButtons();
            RECT syncRect{}, followRect{};
            if (compareSyncButton_) GetWindowRect(compareSyncButton_, &syncRect);
            if (compareFollowButton_) GetWindowRect(compareFollowButton_, &followRect);
            const int syncW = syncRect.right - syncRect.left;
            const int followW = followRect.right - followRect.left;
            workspaceMode_ = savedMode;
            LayoutToolbarButtons();
            check(syncW >= Ui(78) && followW >= Ui(78) && syncW == followW,
                L"quality item1: compare sync and follow buttons have unified wide width");

            EnterChromaMode();
            if (IsChromaMode()) {
                chromaParametersVisible_ = true;
                UpdateChromaControlTexts();
                wchar_t tolBuf[32]{};
                wchar_t connBuf[32]{};
                RECT tolRect{};
                if (chromaToleranceScrubButton_) {
                    GetWindowTextW(chromaToleranceScrubButton_, tolBuf, static_cast<int>(std::size(tolBuf)));
                    GetWindowRect(chromaToleranceScrubButton_, &tolRect);
                }
                if (chromaConnectivityScrubButton_) {
                    GetWindowTextW(chromaConnectivityScrubButton_, connBuf, static_cast<int>(std::size(connBuf)));
                }
                check(std::wstring(tolBuf) == L"容差" &&
                    std::wstring(connBuf) == L"连通限制" &&
                    (tolRect.right - tolRect.left) >= Ui(46),
                    L"quality item1: Quick Chroma scrub buttons show clean parameter names without duplicate values");
                ExitChromaModeDiscard();
                waitRestoreIdleForEditTest(5000u);
                editWorkspaceRuntime_.JoinRecipePreviewWorkers();
            } else {
                check(false, L"quality item1: Quick Chroma entered cleanly for label verification");
            }

            editWorkspaceRuntime_.CancelRestoreRequest();
            pendingRestorePreviewToken_ = {};
            editWorkspaceRuntime_.JoinRecipePreviewWorkers();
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
        }
        UpdateTitle();
        InvalidateImageViewport();
        fasticc::AppendDiagnosticLog(
            L"EDIT_SESSION_TEST", L"COMPLETE checks=" + std::to_wstring(checks) +
                L" failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledRasterPreviewTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_ ||
            files_.empty() || currentIndex_ >= files_.size() ||
            workspaceMode_ != WorkspaceMode::Normal) return -1;

        int failures = 0;
        int checks = 0;
        const auto check = [&](bool value, const wchar_t* label) {
            ++checks;
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(
                L"RASTER_PREVIEW_TEST", std::wstring(value ? L"PASS " : L"FAIL ") + label);
        };
        const auto sourcePath = CurrentSourcePath();
        const auto sourceImage = currentImage_;
        const bool sourceWasDirty = dirty_;
        const bool sourceHadSession = editWorkspaceRuntime_.Session().Active();
        if (sourcePath.empty() || sourceWasDirty || sourceHadSession) {
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"FAIL precondition-clean-browse");
            return -1;
        }

        // This is deliberately a normal UI pump.  Restore artifact hits and
        // ordinary edit renders both use the asynchronous owner-qualified lane;
        // the test must never call a renderer or a completion handler directly.
        const auto pumpEditorMessages = [&]() {
            DrainRestorePreviewCompletions();
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) {
                    PostQuitMessage(static_cast<int>(message.wParam));
                    break;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            UpdateWindow(hwnd_);
            DrainRestorePreviewCompletions();
        };
        const auto waitRestoreIdle = [&](ULONGLONG timeoutMs) {
            const ULONGLONG deadline = GetTickCount64() + timeoutMs;
            while (GetTickCount64() < deadline) {
                pumpEditorMessages();
                if (!editWorkspaceRuntime_.RestoreRequestActive() &&
                    restorePreviewMailbox_.PendingCount() == 0u &&
                    !editWorkspaceRuntime_.PrepareBusy() &&
                    !editorParameterPreviewTimerArmed_) {
                    return true;
                }
                Sleep(5u);
            }
            pumpEditorMessages();
            return !editWorkspaceRuntime_.RestoreRequestActive() &&
                restorePreviewMailbox_.PendingCount() == 0u &&
                !editWorkspaceRuntime_.PrepareBusy() &&
                !editorParameterPreviewTimerArmed_;
        };
        const auto waitBrowseSource = [&](const std::wstring& expectedPath,
            const std::shared_ptr<DecodedImage>& expectedSource, ULONGLONG timeoutMs) {
            const FileIdentityRecord expectedIdentity = QueryFileIdentity(expectedPath);
            const auto pixelBuffer = [](const std::shared_ptr<DecodedImage>& image)
                -> const std::vector<BYTE>* {
                if (!image) return static_cast<const std::vector<BYTE>*>(nullptr);
                if (!image->srgbPixels.empty()) return &image->srgbPixels;
                if (!image->displayPixels.empty()) return &image->displayPixels;
                return static_cast<const std::vector<BYTE>*>(nullptr);
            };
            const auto accepted = [&]() {
                if (!expectedSource || !expectedIdentity.valid ||
                    !SamePath(CurrentSourcePath(), expectedPath) ||
                    workspaceMode_ != WorkspaceMode::Normal ||
                    editorPresentation_ != EditorPresentation::Browse ||
                    editWorkspaceRuntime_.Active() || !currentImage_ ||
                    !currentImageMatchesSource_ || imageLoad_.IsForegroundActive() ||
                    currentImage_->editPreview || !displayedSourceIdentity_.valid ||
                    !SamePath(displayedSourceIdentityPath_, expectedPath) ||
                    !SameFileIdentity(displayedSourceIdentity_, expectedIdentity)) {
                    return false;
                }
                const UINT expectedWidth = expectedSource->sourceWidth != 0u
                    ? expectedSource->sourceWidth : expectedSource->width;
                const UINT expectedHeight = expectedSource->sourceHeight != 0u
                    ? expectedSource->sourceHeight : expectedSource->height;
                const UINT actualWidth = currentImage_->sourceWidth != 0u
                    ? currentImage_->sourceWidth : currentImage_->width;
                const UINT actualHeight = currentImage_->sourceHeight != 0u
                    ? currentImage_->sourceHeight : currentImage_->height;
                if (expectedWidth == 0u || expectedHeight == 0u ||
                    actualWidth != expectedWidth || actualHeight != expectedHeight ||
                    !pixelBuffer(currentImage_)) {
                    return false;
                }
                // A native re-decode is allowed to produce a different
                // rendition size. Compare bytes only when the displayed
                // dimensions are the same, while the source dimensions and
                // physical file identity remain mandatory above.
                if (currentImage_->width == expectedSource->width &&
                    currentImage_->height == expectedSource->height) {
                    const auto* expectedPixels = pixelBuffer(expectedSource);
                    const auto* actualPixels = pixelBuffer(currentImage_);
                    if (!expectedPixels || !actualPixels || *expectedPixels != *actualPixels) {
                        return false;
                    }
                }
                return true;
            };
            const ULONGLONG deadline = GetTickCount64() + timeoutMs;
            while (GetTickCount64() < deadline) {
                pumpEditorMessages();
                if (accepted()) return true;
                Sleep(5u);
            }
            pumpEditorMessages();
            return accepted();
        };
        const auto clearPreviewAndStartDelayed = [&](const wchar_t* label) {
            editWorkspaceRuntime_.ClearRenderedPreviewCache();
            controlledRestoreDelayMs_.store(220u);
            const bool started = RefreshEditSessionPreview();
            const auto token = pendingRestorePreviewToken_;
            check(started && token.Valid() && editWorkspaceRuntime_.RestoreRequestActive(), label);
            return token;
        };

        check(EnterEditWorkspace() && FullEditorVisible() &&
            editWorkspaceRuntime_.Active() && editWorkspaceRuntime_.Session().Active(),
            L"real raster enters the normal Full editor workspace");
        HWND exposure = EditorControlForParameter(EditorParameterKind::Exposure);
        check(exposure && IsWindow(exposure) && IsWindowVisible(exposure) &&
            EditorParameterForControl(exposure) == EditorParameterKind::Exposure,
            L"Exposure uses the production control and inverse parameter mapping");
        check(waitRestoreIdle(20000u),
            L"Full editor entry settles its asynchronous preview before scrub input");
        check(!editWorkspaceRuntime_.PrepareBusy(),
            L"Full editor entry has no pending preparation owner after settling");
        if (!exposure || !IsWindow(exposure)) {
            if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"COMPLETE failures=" + std::to_wstring(failures) +
                L" checks=" + std::to_wstring(checks));
            return failures;
        }

        const auto original = editWorkspaceRuntime_.OriginalPreview();
        if (original) {
            const bool sourceLarge = original->sourceWidth > 2048u || original->sourceHeight > 2048u;
            const bool sourceProxy = original->maximumDecodedEdge != 0u &&
                (original->width < original->sourceWidth || original->height < original->sourceHeight);
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"SOURCE sourceWidth=" + std::to_wstring(original->sourceWidth) +
                L" sourceHeight=" + std::to_wstring(original->sourceHeight) +
                L" decodedWidth=" + std::to_wstring(original->width) +
                L" decodedHeight=" + std::to_wstring(original->height) +
                L" large=" + std::to_wstring(sourceLarge ? 1 : 0) +
                L" proxy=" + std::to_wstring(sourceProxy ? 1 : 0));
            check(original->sourceWidth != 0u && original->sourceHeight != 0u,
                L"Full editor retains immutable source dimensions for proxy-quality samples");
            if (sourceLarge) {
                const bool enteredWithLargePixels =
                    std::max(sourceImage->width, sourceImage->height) > 2048u;
                check((!enteredWithLargePixels || original != sourceImage) && original->displayProxy &&
                    original->maximumDecodedEdge != 0u &&
                    original->maximumDecodedEdge <= 2048u &&
                    original->sourceWidth == (sourceImage->sourceWidth != 0u
                        ? sourceImage->sourceWidth : sourceImage->width) &&
                    original->sourceHeight == (sourceImage->sourceHeight != 0u
                        ? sourceImage->sourceHeight : sourceImage->height) &&
                    !original->editPreview &&
                    editActiveTool_ == fasticc::EditTool::ColorAdjustment,
                    L"large source retains or adopts a bounded <=2048 working proxy with source dimensions and default Color tool");
            }
        }

        // Feed a prepared result through the production handler with an old
        // monitor profile.  It must be rejected without replacing the sole
        // workspace owner or its current presentation.
        {
            const auto ownerSource = editWorkspaceRuntime_.OriginalPreview();
            const auto ownerImage = currentImage_;
            if (ownerSource) {
                const std::wstring wrongMonitorProfile = monitorProfilePath_.empty()
                    ? L"qiewer-controlled-wrong-monitor-profile"
                    : monitorProfilePath_ + L".qiewer-controlled-wrong";
                const auto wrongTicket = editWorkspaceRuntime_.BeginPrepare(sourcePath);
                auto wrongResult = std::make_unique<EditWorkspacePreparedResult>();
                wrongResult->ticket = wrongTicket;
                wrongResult->path = sourcePath;
                wrongResult->monitorProfile = wrongMonitorProfile;
                wrongResult->identity = editWorkspaceRuntime_.SourceIdentity();
                wrongResult->preview = ownerSource;
                wrongResult->sourceWidth = ownerSource->sourceWidth;
                wrongResult->sourceHeight = ownerSource->sourceHeight;
                HandleEditWorkspacePrepared(wrongResult.release());
                check(!editWorkspaceRuntime_.PrepareBusy() &&
                    editWorkspaceRuntime_.OriginalPreview() == ownerSource &&
                    currentImage_ == ownerImage && editWorkspaceRuntime_.Active() &&
                    !dirty_,
                    L"wrong monitor profile is rejected without replacing the edit workspace owner source");
            } else {
                check(false, L"wrong monitor profile test has an owned source preview");
            }
        }

        const auto baselineState = CurrentEditSessionState();
        const auto baselineRevision = editWorkspaceRuntime_.Session().Revision();
        const auto baselineHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto baselineNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const bool baselineDirty = dirty_;
        std::size_t totalInputCount = 0u;
        std::size_t totalChangedInputCount = 0u;

        const auto runExposureGesture = [&](int gesture) {
            const auto beforeState = CurrentEditSessionState();
            const auto beforeRevision = editWorkspaceRuntime_.Session().Revision();
            const auto beforeHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
            const auto beforeNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
            const bool beforeDirty = dirty_;
            const float startValue = beforeState.color.exposureEv;
            // Move toward zero so a source whose saved exposure is already near
            // a clamp edge still gives at least thirty real value changes.
            const int direction = startValue > 0.0f ? -1 : 1;
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_BEGIN id=" + std::to_wstring(gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" exposure=" + std::to_wstring(startValue));

            SetFocus(exposure);
            SendMessageW(exposure, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 1));
            const bool handlerStarted = editorParameterScrubKind_ == EditorParameterKind::Exposure;
            std::size_t inputCount = 0u;
            std::size_t changedInputCount = 0u;
            std::size_t acceptedFrameCount = 0u;
            std::shared_ptr<DecodedImage> lastPresentedImage = currentImage_;
            const auto capturePresentedFrame = [&]() {
                pumpEditorMessages();
                if (currentImage_ && currentImage_ != lastPresentedImage) {
                    ++acceptedFrameCount;
                    lastPresentedImage = currentImage_;
                }
            };
            bool duplicateValueStable = true;
            std::uint64_t firstValueStateVersion = 0u;
            float previousValue = EditorParameterValue(EditorParameterKind::Exposure);
            for (int i = 1; i <= 100; ++i) {
                // Keep one repeated coordinate inside the exact 100-message
                // budget. SetEditorParameterValue must reject it before the
                // mutable Session::State() accessor increments StateVersion.
                const int x = direction * (i == 2 ? 1 : i);
                SendMessageW(exposure, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, 1));
                ++inputCount;
                const float value = EditorParameterValue(EditorParameterKind::Exposure);
                if (std::fabs(value - previousValue) > 0.000001f) ++changedInputCount;
                previousValue = value;
                if (i == 1) firstValueStateVersion = editWorkspaceRuntime_.Session().StateVersion();
                if (i == 2) duplicateValueStable =
                    editWorkspaceRuntime_.Session().StateVersion() == firstValueStateVersion;
                capturePresentedFrame();
                Sleep(5u);
                capturePresentedFrame();
            }
            // A large/proxy source can take longer than one timer period. Keep
            // the scrub held while allowing the existing timer/worker to
            // deliver at least one accepted frame before mouse-up.
            const ULONGLONG frameDeadline = GetTickCount64() + 2000u;
            while (acceptedFrameCount == 0u && GetTickCount64() < frameDeadline) {
                capturePresentedFrame();
                if (acceptedFrameCount != 0u) break;
                Sleep(8u);
            }
            check(acceptedFrameCount != 0u,
                gesture == 1 ? L"first gesture presents at least one accepted frame before mouse-up" :
                    L"second gesture presents at least one accepted frame before mouse-up");
            SendMessageW(exposure, WM_LBUTTONUP, 0, MAKELPARAM(direction * 100, 1));
            totalInputCount += inputCount;
            totalChangedInputCount += changedInputCount;
            const auto afterGestureState = CurrentEditSessionState();
            const bool oneCheckpoint = editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeHistory + 1u &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != beforeNode &&
                editWorkspaceRuntime_.Session().Revision() != beforeRevision;
            check(handlerStarted && editorParameterScrubKind_ == EditorParameterKind::None &&
                inputCount == 100u && changedInputCount >= 30u,
                gesture == 1 ? L"first gesture routes 100 WM_MOUSEMOVE messages through Exposure with >=30 changes" :
                    L"second gesture routes 100 WM_MOUSEMOVE messages through Exposure with >=30 changes");
            check(oneCheckpoint &&
                afterGestureState.color.exposureEv != beforeState.color.exposureEv && dirty_ &&
                editWorkspaceRuntime_.Session().HasUnsavedChanges(),
                gesture == 1 ? L"first mouse-up creates exactly one Exposure checkpoint" :
                    L"second mouse-up creates exactly one Exposure checkpoint");
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_AFTER_UP id=" + std::to_wstring(gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" input=" + std::to_wstring(inputCount) +
                L" changed=" + std::to_wstring(changedInputCount) +
                L" accepted=" + std::to_wstring(acceptedFrameCount) +
                L" history=" + std::to_wstring(editWorkspaceRuntime_.Session().CurrentHistoryIndex()));
            check(duplicateValueStable,
                gesture == 1 ? L"first repeated scrub coordinate does not advance StateVersion" :
                    L"second repeated scrub coordinate does not advance StateVersion");

            // No pump is allowed between mouse-up and this production Undo.
            // EndEditorParameterScrub has already queued the normal async
            // preview; Undo must retire that request before any result is read.
            UndoEditSessionState();
            check(HistoryEquivalent(beforeState, CurrentEditSessionState()) &&
                editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeHistory &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeNode &&
                dirty_ == beforeDirty &&
                editWorkspaceRuntime_.Session().HasUnsavedChanges() == beforeDirty,
                gesture == 1 ? L"immediate Undo restores the first gesture state and dirty boundary" :
                    L"immediate Undo restores the second gesture state and dirty boundary");
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_AFTER_UNDO id=" + std::to_wstring(gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()));
            check(waitRestoreIdle(20000u),
                gesture == 1 ? L"first gesture Restore result settles through the UI mailbox" :
                    L"second gesture Restore result settles through the UI mailbox");
            check(HistoryEquivalent(beforeState, CurrentEditSessionState()) &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeNode &&
                dirty_ == beforeDirty,
                gesture == 1 ? L"late first gesture result cannot change the undone Session" :
                    L"late second gesture result cannot change the undone Session");
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_SETTLED id=" + std::to_wstring(gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()));
        };

        if (editWorkspaceRuntime_.Active() && FullEditorVisible()) {
            runExposureGesture(1);
            runExposureGesture(2);
        }
        check(totalInputCount == 200u && totalChangedInputCount >= 60u,
            L"two production gestures deliver exactly 200 updates and at least 30 valid changes each");
        check(HistoryEquivalent(baselineState, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().Revision() >= baselineRevision &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == baselineHistory &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == baselineNode &&
            dirty_ == baselineDirty,
            L"two immediate Undo operations restore the original state/history/dirty boundary");

        // Thirty short real-control gestures exercise the timer admission and
        // paint path independently of the two 100-message bursts. Each one
        // waits for its accepted preview before Undo, and each has its own
        // qpc-bounded BEGIN/AFTER_UP/SETTLED evidence for the harness.
        std::size_t shortGestureCount = 0u;
        std::size_t shortGestureFrameCount = 0u;
        const auto runShortExposureGesture = [&](int gesture) {
            const auto beforeState = CurrentEditSessionState();
            const auto beforeHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
            const auto beforeNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
            const bool beforeDirty = dirty_;
            const int direction = beforeState.color.exposureEv > 0.0f ? -1 : 1;
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_BEGIN id=" + std::to_wstring(100 + gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()));
            SetFocus(exposure);
            SendMessageW(exposure, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 1));
            const bool handlerStarted = editorParameterScrubKind_ == EditorParameterKind::Exposure;
            std::size_t inputCount = 0u;
            std::size_t changedInputCount = 0u;
            std::size_t acceptedFrameCount = 0u;
            std::shared_ptr<DecodedImage> lastPresentedImage = currentImage_;
            const auto capturePresentedFrame = [&]() {
                pumpEditorMessages();
                if (currentImage_ && currentImage_ != lastPresentedImage) {
                    ++acceptedFrameCount;
                    lastPresentedImage = currentImage_;
                }
            };
            float previousValue = EditorParameterValue(EditorParameterKind::Exposure);
            for (int i = 1; i <= 6; ++i) {
                const int x = direction * (i == 2 ? 1 : i);
                SendMessageW(exposure, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, 1));
                ++inputCount;
                const float value = EditorParameterValue(EditorParameterKind::Exposure);
                if (std::fabs(value - previousValue) > 0.000001f) ++changedInputCount;
                previousValue = value;
                capturePresentedFrame();
                Sleep(5u);
                capturePresentedFrame();
            }
            const ULONGLONG frameDeadline = GetTickCount64() + 1500u;
            while (acceptedFrameCount == 0u && GetTickCount64() < frameDeadline) {
                capturePresentedFrame();
                if (acceptedFrameCount != 0u) break;
                Sleep(8u);
            }
            SendMessageW(exposure, WM_LBUTTONUP, 0, MAKELPARAM(direction * 6, 1));
            const auto afterState = CurrentEditSessionState();
            const bool oneCheckpoint = editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeHistory + 1u &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != beforeNode;
            check(handlerStarted && editorParameterScrubKind_ == EditorParameterKind::None &&
                inputCount == 6u && changedInputCount >= 4u && acceptedFrameCount != 0u,
                L"short real Exposure gesture reaches input/timer/accepted-frame path");
            check(oneCheckpoint && afterState.color.exposureEv != beforeState.color.exposureEv && dirty_,
                L"short real Exposure gesture creates one checkpoint");
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_AFTER_UP id=" + std::to_wstring(100 + gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" input=" + std::to_wstring(inputCount) +
                L" changed=" + std::to_wstring(changedInputCount) +
                L" accepted=" + std::to_wstring(acceptedFrameCount));
            check(waitRestoreIdle(5000u), L"short gesture preview settles before its Undo");
            UndoEditSessionState();
            check(HistoryEquivalent(beforeState, CurrentEditSessionState()) &&
                editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeHistory &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeNode &&
                dirty_ == beforeDirty,
                L"short gesture Undo restores its prior Session state");
            check(waitRestoreIdle(5000u), L"short gesture Undo result settles through the mailbox");
            ++shortGestureCount;
            shortGestureFrameCount += acceptedFrameCount;
            fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
                L"GESTURE_SETTLED id=" + std::to_wstring(100 + gesture) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()));
        };
        if (editWorkspaceRuntime_.Active() && FullEditorVisible()) {
            for (int gesture = 1; gesture <= 30; ++gesture) runShortExposureGesture(gesture);
        }
        check(shortGestureCount == 30u && shortGestureFrameCount >= 30u,
            L"thirty short real gestures each produce an accepted preview frame");
        check(HistoryEquivalent(baselineState, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == baselineHistory &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == baselineNode &&
            dirty_ == baselineDirty,
            L"thirty short gesture Undo operations restore the original state/history/dirty boundary");

        // Non-Fit colour scrubbing must crop, upload and position only the
        // visible source region while preserving the complete base geometry.
        {
            const bool oldFit = fitMode_;
            const float oldZoom = actualZoom_, oldPanX = panX_, oldPanY = panY_;
            fitMode_ = false;
            actualZoom_ = 8.0f;
            panX_ = UiF(37.0f);
            panY_ = -UiF(23.0f);
            const auto baseImage = currentImage_;
            const auto baseBitmap = bitmap_;
            const auto baseDestination = DestinationRect();
            SendMessageW(exposure, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 1));
            const auto retainedInput = editWorkspaceRuntime_.InteractionInput();
            check(retainedInput && retainedInput->region.width * retainedInput->region.height <
                retainedInput->source->width * retainedInput->source->height,
                L"non-Fit scrub prepares a visible ROI instead of full source pixels");
            for (int sample = 1; sample <= 2; ++sample) {
                const auto previousRegion = editRegionImage_;
                SendMessageW(exposure, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(sample * 6, 1));
                SendMessageW(hwnd_, WM_TIMER, kEditorParameterPreviewTimerId, 0);
                const ULONGLONG roiDeadline = GetTickCount64() + 5000u;
                while (GetTickCount64() < roiDeadline &&
                    (editWorkspaceRuntime_.RestoreRequestActive() || editRegionImage_ == previousRegion)) {
                    pumpEditorMessages();
                    Sleep(5u);
                }
                check(!editWorkspaceRuntime_.RestoreRequestActive() && editRegionImage_ != previousRegion,
                    L"non-Fit ROI render reaches its current UI delivery while scrub timer stays armed");
                check(editWorkspaceRuntime_.InteractionInput() == retainedInput && editRegionImage_ &&
                    currentImage_ == baseImage && bitmap_ == baseBitmap &&
                    SamePreviewDestination(baseDestination, DestinationRect()),
                    L"non-Fit samples reuse gesture input and preserve full-frame geometry");
                if (retainedInput && editRegionImage_) {
                    const auto input = retainedInput->Resolve({});
                    const auto expected = input ? fasticc::RenderEditSession(*input,
                        CurrentEditSessionState(), fasticc::EditSessionRenderOptions{}) : nullptr;
                    check(expected && expected->srgbPixels == editRegionImage_->srgbPixels,
                        L"ROI upload uses exactly the current colour state and retained Working pixels");
                    check(editRegionBitmap_ && editRegionBitmap_->GetPixelSize().width == editRegionImage_->width &&
                        editRegionBitmap_->GetPixelSize().height == editRegionImage_->height,
                        L"ROI GPU upload dimensions match the bounded colour result");
                }
            }
            SendMessageW(exposure, WM_LBUTTONUP, 0, MAKELPARAM(12, 1));
            check(!editWorkspaceRuntime_.InteractionInput() && waitRestoreIdle(10000u) && !editRegionBitmap_ &&
                currentImage_ && currentImage_->width == editWorkspaceRuntime_.OriginalPreview()->width &&
                currentImage_->height == editWorkspaceRuntime_.OriginalPreview()->height,
                L"mouse-up retires gesture input and ROI before complete settled presentation");
            UndoEditSessionState();
            check(waitRestoreIdle(10000u) && HistoryEquivalent(baselineState, CurrentEditSessionState()),
                L"ROI gesture Undo preserves the single Session history authority");
            fitMode_ = oldFit;
            actualZoom_ = oldZoom;
            panX_ = oldPanX;
            panY_ = oldPanY;
        }

        // Tool invalidation: an old delayed result must not survive the real
        // SelectEditTool owner transition. Complete the gesture first so this
        // case does not depend on the unrelated held-scrub cancellation path.
        SelectEditTool(fasticc::EditTool::ColorAdjustment);
        const auto staleToolToken = clearPreviewAndStartDelayed(
            L"tool invalidation starts an owner-qualified delayed preview");
        controlledRestoreDelayMs_.store(0u);
        SelectEditTool(fasticc::EditTool::Annotation);
        check(!staleToolToken.Valid() || !editWorkspaceRuntime_.IsRestoreRequestCurrent(staleToolToken),
            L"switching tools retires the prior delayed preview token");
        check(editActiveTool_ == fasticc::EditTool::Annotation,
            L"tool invalidation leaves the requested Annotation owner active");
        check(waitRestoreIdle(20000u),
            L"late tool result is drained without bypassing the Restore mailbox");

        // Source invalidation uses the existing OpenResolvedPath handoff and a
        // byte-identical project-local copy. No source fixture outside the run
        // root is touched, and a clean session means no save/discard dialog.
        const std::filesystem::path sourceFile(sourcePath);
        const std::filesystem::path switchedPath = sourceFile.parent_path() /
            (L"raster-preview-source-switch-" + std::to_wstring(GetCurrentProcessId()) +
             sourceFile.extension().wstring());
        const bool copiedSwitchSource = CopyFileW(
            sourcePath.c_str(), switchedPath.c_str(), TRUE) != FALSE;
        check(copiedSwitchSource, L"source invalidation creates an isolated byte-identical fixture");
        if (copiedSwitchSource) {
            SelectEditTool(fasticc::EditTool::ColorAdjustment);
            const auto staleSourceToken = clearPreviewAndStartDelayed(
                L"source invalidation starts a delayed preview before handoff");
            controlledRestoreDelayMs_.store(0u);
            // Replacing the source is blocked while Full Editor owns it.
            // Exercise that guard before leaving through the workspace owner.
            OpenResolvedPath(switchedPath.wstring(), std::wstring{}, sourceImage);
            check(editWorkspaceRuntime_.Active() && SamePath(CurrentSourcePath(), sourcePath) &&
                staleSourceToken.Valid() && editWorkspaceRuntime_.IsRestoreRequestCurrent(staleSourceToken),
                L"source replacement respects the active editor and its preview token");
            LeaveEditWorkspaceNow();
            check(!staleSourceToken.Valid() || !editWorkspaceRuntime_.IsRestoreRequestCurrent(staleSourceToken),
                L"leaving the editor retires the old source preview token before handoff");
            OpenResolvedPath(switchedPath.wstring(), std::wstring{}, sourceImage);
            check(waitBrowseSource(switchedPath.wstring(), sourceImage, 20000u),
                L"source handoff accepts the new physical source without stale edit pixels");
            check(waitRestoreIdle(20000u),
                L"late source result is drained after the source handoff");
            OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
            check(waitBrowseSource(sourcePath, sourceImage, 20000u),
                L"source handoff returns to the original accepted physical source");
        }

        // Context invalidation: explicit workspace exit increments the runtime
        // context and must reject a result already in flight.
        check(EnterEditWorkspace() && FullEditorVisible(),
            L"context invalidation re-enters the normal Full workspace");
        const auto staleContextToken = clearPreviewAndStartDelayed(
            L"context invalidation starts a delayed preview");
        controlledRestoreDelayMs_.store(0u);
        LeaveEditWorkspaceNow();
        check(!staleContextToken.Valid() || !editWorkspaceRuntime_.IsRestoreRequestCurrent(staleContextToken),
            L"workspace exit retires the prior context preview token");
        check(!editWorkspaceRuntime_.Active() && editorPresentation_ == EditorPresentation::Browse && !dirty_,
            L"context invalidation leaves a clean browse presentation");
        check(waitRestoreIdle(20000u),
            L"late context result is drained after workspace exit");
        check(waitBrowseSource(sourcePath, sourceImage, 20000u),
            L"context exit accepts the real browse source before re-entry");

        // Re-enter once more for the LastGood upload boundary and the native
        // SaveCopy path. Both are real production owners; the malformed image
        // is only a test payload passed to the existing presentation helper.
        check(EnterEditWorkspace() && FullEditorVisible(),
            L"LastGood test re-enters the normal Full workspace");
        check(waitRestoreIdle(20000u),
            L"final Full entry settles its asynchronous preview before LastGood capture");
        const auto lastGoodImage = currentImage_;
        ID2D1Bitmap* lastGoodBitmap = bitmap_;
        const auto lastGoodPixels = lastGoodImage ? lastGoodImage->srgbPixels : std::vector<BYTE>{};
        const std::size_t lastGoodCacheBytes = editWorkspaceRuntime_.RenderedPreviewCacheBytes();
        check(lastGoodImage && lastGoodBitmap && lastGoodImage->width != 0u &&
            lastGoodImage->height != 0u && !lastGoodPixels.empty(),
            L"LastGood captures a complete CPU/GPU presentation pair");
        if (lastGoodImage && lastGoodBitmap) {
            auto invalidUpload = std::make_shared<DecodedImage>();
            invalidUpload->width = lastGoodImage->width;
            invalidUpload->height = lastGoodImage->height;
            invalidUpload->sourceWidth = lastGoodImage->sourceWidth;
            invalidUpload->sourceHeight = lastGoodImage->sourceHeight;
            const bool presented = PresentEditSessionPreview(
                invalidUpload, L"controlled-invalid-upload", false);
            check(!presented && currentImage_ == lastGoodImage && bitmap_ == lastGoodBitmap &&
                currentImage_->srgbPixels == lastGoodPixels &&
                editWorkspaceRuntime_.RenderedPreviewCacheBytes() == lastGoodCacheBytes,
                L"invalid nonempty-size/empty-pixel upload preserves LastGood CPU/GPU/cache state");
        }

        // QueueEditCommit intentionally requires a real edit obligation in some
        // production routes. Create that obligation through the actual Exposure
        // control before SaveCopy; do not manufacture a Session checkpoint.
        const auto saveBaselineState = CurrentEditSessionState();
        const auto saveBaselineHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto saveBaselineNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        const float saveStartExposure = saveBaselineState.color.exposureEv;
        const int saveDirection = saveStartExposure > 0.0f ? -1 : 1;
        fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
            L"GESTURE_BEGIN id=500 qpc=" +
            std::to_wstring(fasticc::QueryPerformanceTicks()));
        SetFocus(exposure);
        SendMessageW(exposure, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(0, 1));
        SendMessageW(exposure, WM_MOUSEMOVE, MK_LBUTTON,
            MAKELPARAM(saveDirection * 8, 1));
        SendMessageW(exposure, WM_LBUTTONUP, 0,
            MAKELPARAM(saveDirection * 8, 1));
        const bool saveSetupCheckpoint =
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == saveBaselineHistory + 1u &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != saveBaselineNode && dirty_ &&
            CurrentEditSessionState().color.exposureEv != saveBaselineState.color.exposureEv;
        check(saveSetupCheckpoint,
            L"actual Exposure control creates the SaveCopy checkpoint");
        fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
            L"GESTURE_AFTER_UP id=500 qpc=" +
            std::to_wstring(fasticc::QueryPerformanceTicks()));
        check(waitRestoreIdle(20000u),
            L"SaveCopy setup preview settles through the normal async owner");

        // Reuse the production QueueEditCommit/RecipeSave completion path used
        // by the existing full-quality save test. SaveCopy is non-destructive,
        // and the worker must reopen the source dimensions rather than writing
        // the bounded viewport proxy.
        controlledRestoreSaveResult_.reset();
        controlledRestoreCaptureSave_ = true;
        auto saveRequest = fasticc::EditCommitRequest::SaveCopy();
        saveRequest.notifyUser = false;
        const bool saveQueued = QueueEditCommit(saveRequest);
        check(saveQueued, L"raster preview test queues the production full-quality SaveCopy");
        std::unique_ptr<RecipeSaveAsyncResult> saveCompletion;
        const ULONGLONG saveDeadline = GetTickCount64() + 30000u;
        while (!saveCompletion && GetTickCount64() < saveDeadline) {
            if (controlledRestoreSaveResult_) {
                saveCompletion = std::move(controlledRestoreSaveResult_);
            } else {
                saveCompletion = recipeSaveMailbox_.TakeOldest();
            }
            if (saveCompletion) break;
            pumpEditorMessages();
            Sleep(5u);
        }
        controlledRestoreCaptureSave_ = false;
        check(saveCompletion != nullptr, L"full-quality SaveCopy delivers a terminal result");
        bool saveCommitted = false;
        if (saveCompletion) {
            const auto outputPath = saveCompletion->outputPath;
            saveCommitted = saveCompletion->diskSaved && saveCompletion->diskSaveAttempted;
            const bool fullResolution = saveCompletion->rendered && original &&
                saveCompletion->rendered->width == original->sourceWidth &&
                saveCompletion->rendered->height == original->sourceHeight;
            const bool verified = saveCompletion->diskSaved && saveCompletion->diskSaveAttempted &&
                !outputPath.empty() && saveCompletion->rendered &&
                VerifySavedImageFile(outputPath, saveCompletion->rendered->width,
                    saveCompletion->rendered->height,
                    HasMeaningfulAlpha(*saveCompletion->rendered), nullptr, wicFactory_);
            check(verified && fullResolution,
                L"production SaveCopy publishes a verified full-resolution sample result");
            HandleRecipeSaveReady(saveCompletion.release());
            if (saveCommitted) {
                check(FullEditorVisible() && !editCommitCoordinator_.Active() && IsWindowEnabled(exposure),
                    L"SaveCopy completion stays in Full Editor and restores native edit input");
            }
        }

        // SaveCopy marks the submitted snapshot as saved but intentionally
        // retains the edit history. Undo must therefore restore the state that
        // existed before the save setup; a successful copy leaves that restored
        // state dirty relative to the saved-copy snapshot, while a failed copy
        // leaves the original clean boundary intact.
        UndoEditSessionState();
        check(HistoryEquivalent(saveBaselineState, CurrentEditSessionState()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == saveBaselineHistory &&
            editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == saveBaselineNode &&
            dirty_ == saveCommitted &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges() == saveCommitted,
            L"final SaveCopy Undo restores the prior state and its actual dirty boundary");
        check(waitRestoreIdle(20000u),
            L"final SaveCopy Undo result settles through the normal async owner");
        fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
            L"GESTURE_SETTLED id=500 qpc=" +
            std::to_wstring(fasticc::QueryPerformanceTicks()));
        controlledRestoreDelayMs_.store(0u);
        if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
        OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
        check(waitBrowseSource(sourcePath, sourceImage, 20000u),
            L"raster preview test restores the original accepted clean browse source");
        fasticc::AppendDiagnosticLog(L"RASTER_PREVIEW_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures) +
            L" checks=" + std::to_wstring(checks));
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
        fasticc::EditSessionState realColor;
        realColor.color.exposureEv = 0.1f;
        realColor.color.vibrance = -100.0f;
        realColor.color.texture = 50.0f;
        realColor.color.clarity = 50.0f;
        realColor.color.dehaze = 25.0f;
        realColor.color.vignette = -25.0f;
        realColor.color.grain = 25.0f;
        const auto realColorResult = fasticc::RenderEditSession(*currentImage_, realColor);
        check(realColorResult && realColorResult->width == currentImage_->width &&
            realColorResult->height == currentImage_->height &&
            realColorResult->srgbPixels.size() == currentImage_->srgbPixels.size() &&
            realColorResult->srgbPixels != currentImage_->srgbPixels,
            L"real decoded sample renders the combined color and spatial effects path");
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
        check(RefreshEditSessionPreview() && waitRestore() &&
            restorePreviewMisses_ == missesBeforeSlider && !editWorkspaceRuntime_.RestoreRequestActive() &&
            currentImage_ && currentImage_->srgbPixels != successPixels,
            L"slider revisit composes canonical artifact without another SDK miss");
        check(editWorkspaceRuntime_.Session().Undo(), L"production session Undo restores previous intent");
        // Keep the old GPU resident under the same semantic key while a new
        // CPU payload is composed, exercising the exact payload binding.
        editWorkspaceRuntime_.ClearRenderedPreviewCache();
        check(RefreshEditSessionPreview() && waitRestore() && restorePreviewMisses_ == missesBeforeSlider &&
            currentImage_ && currentImage_->srgbPixels == successPixels,
            L"Undo artifact revisit is pixel-stable without SDK analysis");
        fasticc::GpuFrameEntry rebound{};
        check(imageCache_.TouchGpuFrame(LogicalCacheKey(editWorkspaceRuntime_.MakeGpuPreviewKey({})), rebound) &&
            rebound.payloadBinding.lock().get() == currentImage_.get() &&
            fasticc::MatchesGpuFramePayload(rebound, currentImage_),
            L"same-key GPU revisit replaces the stale resident with the new exact CPU payload");
        check(editWorkspaceRuntime_.Session().Redo(), L"production session Redo restores slider intent");
        dropPreview();
        check(RefreshEditSessionPreview() && waitRestore() && restorePreviewMisses_ == missesBeforeSlider,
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
    int RunControlledSplitTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || CurrentSourcePath().empty()) return -1;
        wchar_t rootText[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText, static_cast<DWORD>(std::size(rootText)));
        if (std::filesystem::path(CurrentSourcePath()).parent_path().lexically_normal() !=
            std::filesystem::path(rootText).lexically_normal()) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        if (HasExtension(CurrentSourcePath(), {L".svg"})) {
            std::wstring reason;
            check(!OperationAvailable(kOperationSplit, &reason) && reason.find(L"SVG") != std::wstring::npos,
                L"SVG rendition has an explicit exact-Split menu denial");
            EnterSplitMode();
            check(!IsSplitMode() && toastText_ == reason, L"direct SVG Split entry rejects the same rendition");
            fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
            return failures;
        }
        controlledSplitDialogAction_ = 1;
        const auto waitFor = [&](const auto& ready) {
            const auto deadline = GetTickCount64() + 10000u;
            while (!ready() && GetTickCount64() < deadline) Sleep(10u);
            return ready();
        };
        const auto pumpMessagesUntil = [&](const auto& ready, ULONGLONG timeoutMs) {
            const auto deadline = GetTickCount64() + timeoutMs;
            while (!ready() && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    if (message.message == WM_QUIT) return false;
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                Sleep(5u);
            }
            return ready();
        };
        const auto localBrowseNeighbour = [&](std::size_t from, int direction)
            -> std::optional<std::size_t> {
            if (files_.empty() || from >= files_.size() || direction == 0) return std::nullopt;
            if (RawJpegGroupNavigationActive()) {
                if (const auto grouped = RawJpegGroupLocalNeighbour(from, direction)) return grouped;
            }
            std::size_t target = from;
            for (std::size_t attempt = 0u; attempt < files_.size(); ++attempt) {
                target = fasticc::WrapBrowseIndex(target, files_.size(), direction);
                if (BrowseContentKindForPath(files_[target]) == BrowseContentKind::Image2D) return target;
            }
            return std::nullopt;
        };
        const auto sourceIdentity = QueryFileIdentity(CurrentSourcePath());
        const bool originalAnimations = settings_.uiAnimations;
        const bool originalToolbarAutoHide = settings_.toolbarAutoHideEnabled;
        settings_.uiAnimations = false;
        settings_.toolbarAutoHideEnabled = false;
        SetToolbarAutoHideStateImmediate(false, false);
        controlledSplitPostFailure_.store(true);
        EnterSplitMode();
        check(IsSplitMode() && waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; }),
            L"real detection worker retains failed post");
        bool ownerTimerObserved = false;
        const auto ownerDeadline = GetTickCount64() + 5000u;
        while (splitPreparing_ && GetTickCount64() < ownerDeadline) {
            MSG message{};
            while (PeekMessageW(&message, hwnd_, WM_TIMER, WM_TIMER, PM_REMOVE)) {
                ownerTimerObserved = ownerTimerObserved || message.wParam == kOwnerCompletionTimerId;
                DispatchMessageW(&message);
            }
            if (splitPreparing_) Sleep(10u);
        }
        check(ownerTimerObserved, L"failed post wakes owner with animations disabled");
        check(!splitPreparing_ && splitDetectionRequest_ == 0u && splitSourceImage_,
            L"native timer retires exact detection and busy without injected input");
        if (!splitSourceImage_) {
            controlledSplitPostFailure_.store(false);
            settings_.uiAnimations = originalAnimations;
            settings_.toolbarAutoHideEnabled = originalToolbarAutoHide;
            CancelSplitMode();
            fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
            return failures;
        }
        const auto controlShowsDetectionCount = [](HWND edit, int count) {
            wchar_t text[16]{};
            if (!edit) return false;
            GetWindowTextW(edit, text, static_cast<int>(std::size(text)));
            return std::wstring(text) == std::to_wstring(count);
        };
        const auto& automaticDetection = splitSession_.Detection();
        check(controlShowsDetectionCount(splitRowsEdit_, automaticDetection.rows) &&
            controlShowsDetectionCount(splitColsEdit_, automaticDetection.cols),
            L"initial automatic detection fills row and column fields with detected counts");
        SetFocus(hwnd_);
        const LONG_PTR rowStyle = GetWindowLongPtrW(splitRowsEdit_, GWL_STYLE);
        const LONG_PTR colStyle = GetWindowLongPtrW(splitColsEdit_, GWL_STYLE);
        const auto editPaintSamples = [](HWND edit) {
            struct Samples {
                COLORREF background = CLR_INVALID;
                COLORREF topPadding = CLR_INVALID;
                COLORREF bottomPadding = CLR_INVALID;
                COLORREF border = CLR_INVALID;
                bool completeFrame = false;
            } samples;
            if (!edit || !IsWindowVisible(edit)) return samples;
            RedrawWindow(edit, nullptr, nullptr,
                RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
            RECT windowRect{};
            RECT clientRect{};
            POINT clientOrigin{0, 0};
            if (!GetWindowRect(edit, &windowRect) || !GetClientRect(edit, &clientRect) ||
                !ClientToScreen(edit, &clientOrigin)) return samples;
            HDC dc = GetWindowDC(edit);
            if (!dc) return samples;
            const int windowWidth = windowRect.right - windowRect.left;
            const int clientLeft = clientOrigin.x - windowRect.left;
            const int clientTop = clientOrigin.y - windowRect.top;
            const int clientWidth = clientRect.right - clientRect.left;
            const int clientHeight = clientRect.bottom - clientRect.top;
            const int windowHeight = windowRect.bottom - windowRect.top;
            UINT dpi = GetDpiForWindow(edit);
            if (dpi == 0u) dpi = 96u;
            const int frameTop = fasticc::CenteredEditFrameThicknessPx(
                dpi, GetFocus() == edit, fasticc::GetCenteredEditFocusedFrameDip(edit));
            const int frameBottom = frameTop;
            const int topPaddingHeight = clientTop - frameTop;
            const int bottomPaddingStart = clientTop + clientHeight;
            const int bottomPaddingHeight = windowHeight - frameBottom - bottomPaddingStart;
            if (windowWidth > 4 && clientWidth > 4 && clientHeight > 0) {
                samples.background = GetPixel(dc, clientLeft + clientWidth - 3,
                    clientTop + clientHeight / 2);
                samples.border = GetPixel(dc, windowWidth / 2, 0);
                samples.completeFrame = samples.border != CLR_INVALID &&
                    samples.border != RGB(255, 255, 255) &&
                    GetPixel(dc, windowWidth / 2, windowHeight - 1) == samples.border &&
                    GetPixel(dc, 0, windowHeight / 2) == samples.border &&
                    GetPixel(dc, windowWidth - 1, windowHeight / 2) == samples.border &&
                    GetPixel(dc, windowWidth / 2, std::max(0, frameTop - 1)) == samples.border &&
                    GetPixel(dc, std::max(0, frameTop - 1), windowHeight / 2) == samples.border;
                if (topPaddingHeight > 0) {
                    samples.topPadding = GetPixel(dc, windowWidth / 2,
                        frameTop + topPaddingHeight / 2);
                }
                if (bottomPaddingHeight > 0) {
                    samples.bottomPadding = GetPixel(dc, windowWidth / 2,
                        bottomPaddingStart + bottomPaddingHeight / 2);
                }
            }
            ReleaseDC(edit, dc);
            return samples;
        };
        HDC rowDc = GetDC(splitRowsEdit_);
        const bool rowColorMessagePaintsWhite = rowDc &&
            SendMessageW(hwnd_, WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(rowDc),
                reinterpret_cast<LPARAM>(splitRowsEdit_)) != 0 &&
            GetBkColor(rowDc) == RGB(255, 255, 255);
        if (rowDc) ReleaseDC(splitRowsEdit_, rowDc);
        HDC colDc = GetDC(splitColsEdit_);
        const bool colColorMessagePaintsWhite = colDc &&
            SendMessageW(hwnd_, WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(colDc),
                reinterpret_cast<LPARAM>(splitColsEdit_)) != 0 &&
            GetBkColor(colDc) == RGB(255, 255, 255);
        if (colDc) ReleaseDC(splitColsEdit_, colDc);
        const auto rowPaint = editPaintSamples(splitRowsEdit_);
        const auto colPaint = editPaintSamples(splitColsEdit_);
        const bool whiteEditBackground = rowColorMessagePaintsWhite && colColorMessagePaintsWhite &&
            rowPaint.background == RGB(255, 255, 255) && colPaint.background == RGB(255, 255, 255) &&
            rowPaint.topPadding == RGB(255, 255, 255) && rowPaint.bottomPadding == RGB(255, 255, 255) &&
            colPaint.topPadding == RGB(255, 255, 255) && colPaint.bottomPadding == RGB(255, 255, 255);
        const bool fieldsPaintCorrectly = whiteEditBackground &&
            rowPaint.completeFrame && colPaint.completeFrame && rowPaint.border == colPaint.border;
        if (!fieldsPaintCorrectly) {
            fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST",
                L"field-paint-detail rowStyle=" + std::to_wstring(rowStyle) +
                L" colStyle=" + std::to_wstring(colStyle) +
                L" rowsBg=" + std::to_wstring(rowPaint.background) +
                L" rowsTop=" + std::to_wstring(rowPaint.topPadding) +
                L" rowsBottom=" + std::to_wstring(rowPaint.bottomPadding) +
                L" rowsBorder=" + std::to_wstring(rowPaint.border) +
                L" colsBg=" + std::to_wstring(colPaint.background) +
                L" colsTop=" + std::to_wstring(colPaint.topPadding) +
                L" colsBottom=" + std::to_wstring(colPaint.bottomPadding) +
                L" colsBorder=" + std::to_wstring(colPaint.border) +
                L" rowColorMessage=" + (rowColorMessagePaintsWhite ? L"1" : L"0") +
                L" colColorMessage=" + (colColorMessagePaintsWhite ? L"1" : L"0"));
        }
        check(fieldsPaintCorrectly,
            L"row and column fields have white interiors and complete matching frames");
        SetFitMode();
        const auto grid = fasticc::DetectForcedGridSplit(SplitSourceView(), 2, 2);
        splitSession_.Reset(grid);
        SyncSplitControlsAfterSessionChange(true);
        SetFocus(hwnd_);
        const auto line = SplitSourceToScreen(static_cast<float>(grid.sourceWidth) / 2.0f,
            static_cast<float>(grid.sourceHeight) / 4.0f);
        const int x = static_cast<int>(std::lround(line.x));
        const int y = static_cast<int>(std::lround(line.y));
        const auto mouse = [&](UINT message, int mx, int my, WPARAM buttons = 0u) {
            SendMessageW(hwnd_, message, buttons, MAKELPARAM(mx, my));
        };
        mouse(WM_MOUSEMOVE, x, y);
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_DELETE, 0);
        check(splitSession_.Boundaries().size() + 1u == grid.boundaries.size() && splitSession_.CanUndo() &&
            SameFileIdentity(sourceIdentity, QueryFileIdentity(CurrentSourcePath())),
            L"hover Delete through focused WndProc deletes the line and preserves source");
        UndoSplitEdit();
        check(splitSession_.Boundaries().size() == grid.boundaries.size() && !splitSession_.CanUndo(),
            L"one Undo restores hover deletion");
        mouse(WM_MOUSEMOVE, x, y);
        SendMessageW(hwnd_, WM_MOUSELEAVE, 0, 0);
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_DELETE, 0);
        check(splitSession_.Boundaries().size() == grid.boundaries.size() && !splitSession_.CanUndo(),
            L"mouse leave retires hover and Delete cannot reach source");
        mouse(WM_LBUTTONDOWN, x, y, MK_LBUTTON);
        mouse(WM_MOUSEMOVE, x + 1, y + 1, MK_LBUTTON);
        mouse(WM_LBUTTONUP, x + 1, y + 1);
        check(splitSession_.HasSelectedBoundary() && !splitSession_.CanUndo(),
            L"real click with small jitter selects without history");
        mouse(WM_LBUTTONDBLCLK, x, y, MK_LBUTTON);
        mouse(WM_LBUTTONUP, x, y);
        check(splitSession_.Boundaries().size() + 1u == grid.boundaries.size(), L"real double click deletes once");
        UndoSplitEdit();
        check(splitSession_.Boundaries().size() == grid.boundaries.size() && !splitSession_.CanUndo(),
            L"one Undo restores double click deletion");
        mouse(WM_LBUTTONDOWN, x, y, MK_LBUTTON);
        mouse(WM_LBUTTONUP, x, y);
        SendMessageW(GetFocus(), WM_KEYDOWN, VK_DELETE, 0);
        check(splitSession_.Boundaries().size() + 1u == grid.boundaries.size() && !splitSession_.HasSelectedBoundary(),
            L"keyboard Delete consumes explicit selection");
        UndoSplitEdit();
        mouse(WM_MOUSEMOVE, x, y);
        SetFocus(splitRowsEdit_);
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_DELETE, 0);
        check(!splitHoverBoundary_ && !ReadSplitDimension(splitRowsEdit_) &&
            splitSession_.Boundaries().size() == grid.boundaries.size(),
            L"numeric focus retires hover and Delete remains native text editing");
        SetFocus(hwnd_);
        SendMessageW(hwnd_, WM_KEYDOWN, VK_DELETE, 0);
        check(splitSession_.Boundaries().size() == grid.boundaries.size() && !splitSession_.CanUndo(),
            L"returning focus without pointer movement cannot resurrect old hover Delete");
        SyncSplitControlsAfterSessionChange(true);
        SetFocus(splitRowsEdit_);
        SendMessageW(splitRowsEdit_, EM_SETSEL, 0, -1);
        SendMessageW(splitRowsEdit_, WM_CHAR, L'3', 0);
        check(ReadSplitDimension(splitRowsEdit_) == 3 && splitSession_.Detection().rows == 2,
            L"selecting existing value and typing edits a draft");
        check(GetFocus() == splitRowsEdit_, L"EN_CHANGE preserves native numeric focus");
        const auto focusedRows = editPaintSamples(splitRowsEdit_);
        const auto idleCols = editPaintSamples(splitColsEdit_);
        check(focusedRows.completeFrame && idleCols.completeFrame &&
            focusedRows.border != idleCols.border &&
            focusedRows.topPadding == RGB(255, 255, 255) &&
            focusedRows.bottomPadding == RGB(255, 255, 255),
            L"typing and the redetect relayout preserve the focused frame and white padding");
        SetFocus(splitColsEdit_);
        const auto idleRows = editPaintSamples(splitRowsEdit_);
        const auto focusedCols = editPaintSamples(splitColsEdit_);
        check(idleRows.completeFrame && focusedCols.completeFrame &&
            idleRows.border == idleCols.border && focusedCols.border == focusedRows.border,
            L"switching numeric focus repaints all edges of both fields");
        SetFocus(splitRowsEdit_);
        SendMessageW(splitRowsEdit_, EM_SETSEL, 0, -1);
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_DELETE, 0);
        check(!ReadSplitDimension(splitRowsEdit_) && splitSession_.Boundaries().size() == grid.boundaries.size(),
            L"native text Delete edits draft and preserves cut lines");
        SetWindowTextW(splitRowsEdit_, L"0");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_RETURN, 0);
        check(!splitPreparing_ && splitSession_.Detection().rows == 2, L"invalid Enter preserves geometry");
        SetWindowTextW(splitRowsEdit_, L"");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_RETURN, 0);
        check(!splitPreparing_ && splitSession_.Detection().rows == 2, L"empty Enter preserves geometry");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_ESCAPE, 0);
        check(IsSplitMode() && ReadSplitDimension(splitRowsEdit_) == 2 && !splitControlEditPending_,
            L"field Escape restores draft and stays in Split");
        SetFocus(splitRowsEdit_);
        SendMessageW(splitRowsEdit_, EM_SETSEL, 0, -1);
        SendMessageW(splitRowsEdit_, WM_CHAR, L'3', 0);
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_RETURN, 0);
        check(splitPreparing_ && waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; }),
            L"valid field Enter invokes production redetection");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitPreparing_ && splitSession_.Detection().rows == 3 && !splitSession_.HasSelectedBoundary(),
            L"redetection commits draft and clears selection");

        // F-27 & F-28 production checks: single-axis forced redetection, axis deletion
        // transition, hover/lens cleanup, native Edit click/drag/Tab/focus retention,
        // and ~2 DIP focused frame scaling.
        const auto controlShowsText = [](HWND control, const wchar_t* expected) {
            if (!control || !expected) return false;
            wchar_t text[32]{};
            GetWindowTextW(control, text, static_cast<int>(std::size(text)));
            return std::wstring(text) == expected;
        };
        SetWindowTextW(splitRowsEdit_, L"1");
        SetWindowTextW(splitColsEdit_, L"3");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_RETURN, 0);
        check(splitPreparing_ && waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; }),
            L"1x3 field Enter queues forced redetection");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitPreparing_ &&
            splitSession_.Detection().kind == fasticc::SplitLayoutKind::WideImage &&
            splitSession_.Detection().rows == 1 && splitSession_.Detection().cols == 3 &&
            controlShowsText(splitModeLabel_, L"横图") &&
            ResolveSplitCandidateOrientation(x, y) == fasticc::SplitOrientation::Vertical,
            L"1x3 redetection resolves to WideImage mode label and vertical candidate orientation");

        SetWindowTextW(splitRowsEdit_, L"3");
        SetWindowTextW(splitColsEdit_, L"1");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_RETURN, 0);
        check(splitPreparing_ && waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; }),
            L"3x1 field Enter queues forced redetection");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitPreparing_ &&
            splitSession_.Detection().kind == fasticc::SplitLayoutKind::LongImage &&
            splitSession_.Detection().rows == 3 && splitSession_.Detection().cols == 1 &&
            controlShowsText(splitModeLabel_, L"长图") &&
            ResolveSplitCandidateOrientation(x, y) == fasticc::SplitOrientation::Horizontal,
            L"3x1 redetection resolves to LongImage mode label and horizontal candidate orientation");

        splitSession_.Reset(grid);
        SyncSplitControlsAfterSessionChange(true);
        SetFocus(hwnd_);
        check(splitSession_.Detection().kind == fasticc::SplitLayoutKind::Grid &&
            controlShowsText(splitModeLabel_, L"宫格"),
            L"2x2 reset restores Grid mode label");
        mouse(WM_MOUSEMOVE, x, y);
        SendMessageW(hwnd_, WM_KEYDOWN, VK_DELETE, 0);
        check(splitSession_.Detection().kind == fasticc::SplitLayoutKind::LongImage &&
            splitSession_.Detection().rows == 2 && splitSession_.Detection().cols == 1 &&
            controlShowsText(splitModeLabel_, L"长图"),
            L"deleting last vertical boundary in 2x2 Grid transitions session and label to LongImage");
        UndoSplitEdit();
        check(splitSession_.Detection().kind == fasticc::SplitLayoutKind::Grid &&
            splitSession_.Detection().rows == 2 && splitSession_.Detection().cols == 2 &&
            controlShowsText(splitModeLabel_, L"宫格"),
            L"Undo restores 2x2 Grid session and label");

        // Canvas hover/candidate/lens cleanup when moving onto toolbar or child controls.
        const auto canvasHoverPoint = SplitSourceToScreen(
            static_cast<float>(grid.sourceWidth) / 4.0f,
            static_cast<float>(grid.sourceHeight) / 4.0f);
        mouse(WM_MOUSEMOVE,
            static_cast<int>(std::lround(canvasHoverPoint.x)),
            static_cast<int>(std::lround(canvasHoverPoint.y)));
        check(splitCandidateVisible_ && splitLensBitmap_ != nullptr,
            L"canvas hover activates candidate line and magnifying lens");
        const D2D1_RECT_F toolbarPanel = ToolbarPanelRect();
        const int toolbarBlankX = static_cast<int>(std::lround(toolbarPanel.left + UiF(8.0f)));
        const int toolbarBlankY = static_cast<int>(std::lround((toolbarPanel.top + toolbarPanel.bottom) * 0.5f));
        mouse(WM_MOUSEMOVE, toolbarBlankX, toolbarBlankY);
        check(!splitCandidateVisible_ && !splitHoverBoundary_ && splitLensBitmap_ == nullptr,
            L"moving pointer onto toolbar panel clears candidate line, boundary hover, and lens");
        mouse(WM_MOUSEMOVE,
            static_cast<int>(std::lround(canvasHoverPoint.x)),
            static_cast<int>(std::lround(canvasHoverPoint.y)));
        check(splitCandidateVisible_ && splitLensBitmap_ != nullptr,
            L"moving back onto canvas restores candidate line and lens");
        SendMessageW(splitRowsEdit_, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
        check(!splitCandidateVisible_ && !splitHoverBoundary_ && splitLensBitmap_ == nullptr,
            L"entering child Edit clears canvas hover and lens");

        // Native Edit click caret vs drag selection vs Tab focus switch vs toolbar click focus retention.
        SetFocus(hwnd_);
        SetWindowTextW(splitRowsEdit_, L"12");
        SendMessageW(splitRowsEdit_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 10));
        SendMessageW(splitRowsEdit_, WM_LBUTTONUP, 0, MAKELPARAM(2, 10));
        DWORD selStart = 0u, selEnd = 0u;
        SendMessageW(splitRowsEdit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        check(GetFocus() == splitRowsEdit_ && selStart == selEnd,
            L"mouse click on Split Edit places caret without forcing select-all");
        SendMessageW(splitRowsEdit_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 10));
        SendMessageW(splitRowsEdit_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(38, 10));
        SendMessageW(splitRowsEdit_, WM_LBUTTONUP, 0, MAKELPARAM(38, 10));
        SendMessageW(splitRowsEdit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        check(selStart == 0u && selEnd == 2u,
            L"mouse drag across Split Edit preserves native character selection");
        // Non-Tab programmatic SetFocus must not force select-all on existing text.
        SendMessageW(splitRowsEdit_, EM_SETSEL, 1, 1);
        SetFocus(hwnd_);
        SetFocus(splitRowsEdit_);
        SendMessageW(splitRowsEdit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        check(GetFocus() == splitRowsEdit_ && selStart == selEnd,
            L"programmatic SetFocus on Split Edit does not force select-all");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_TAB, 0);
        SendMessageW(splitColsEdit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        check(GetFocus() == splitColsEdit_ && selStart == 0u && selEnd >= 1u,
            L"Tab switches focus from rows to cols Edit and selects draft");
        SendMessageW(splitColsEdit_, WM_KEYDOWN, VK_TAB, 0);
        SendMessageW(splitRowsEdit_, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));
        check(GetFocus() == splitRowsEdit_ && selStart == 0u && selEnd == 2u,
            L"Tab back to rows Edit selects existing draft");
        SendMessageW(splitRowsEdit_, WM_KEYDOWN, VK_TAB, 0);
        check(GetFocus() == splitColsEdit_,
            L"Tab returns focus to cols Edit for downstream toolbar check");
        RECT multiplyRect{};
        GetWindowRect(splitMultiplyLabel_, &multiplyRect);
        MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&multiplyRect), 2);
        const int multiplyX = (multiplyRect.left + multiplyRect.right) / 2;
        const int multiplyY = (multiplyRect.top + multiplyRect.bottom) / 2;
        mouse(WM_LBUTTONDOWN, multiplyX, multiplyY, MK_LBUTTON);
        mouse(WM_LBUTTONUP, multiplyX, multiplyY);
        mouse(WM_LBUTTONDOWN, toolbarBlankX, toolbarBlankY, MK_LBUTTON);
        mouse(WM_LBUTTONUP, toolbarBlankX, toolbarBlankY);
        check(GetFocus() == splitColsEdit_,
            L"clicking multiply label or toolbar blank area preserves Split Edit focus");
        check(fasticc::GetCenteredEditFocusedFrameDip(splitRowsEdit_) == 2 &&
            fasticc::GetCenteredEditFocusedFrameDip(splitColsEdit_) == 2 &&
            fasticc::CenteredEditFrameThicknessPx(96u, true, 2) == 2 &&
            fasticc::CenteredEditFrameThicknessPx(120u, true, 2) == 3 &&
            fasticc::CenteredEditFrameThicknessPx(144u, true, 2) == 3 &&
            fasticc::CenteredEditFrameThicknessPx(192u, true, 2) == 4 &&
            fasticc::CenteredEditFrameThicknessPx(192u, false, 2) == 1,
            L"Split Edit focused frame thickness scales ~2 DIP across 96/120/144/192 DPI");
        SyncSplitControlsAfterSessionChange(true);

        // A request id remains required even if a synthetic late completion
        // carries the current generation and path.
        splitDetectionRequest_ = ++splitRequestSequence_;
        splitPreparing_ = true;
        auto old = std::make_unique<SplitAsyncResult>();
        old->requestId = splitDetectionRequest_ - 1u;
        old->generation = splitGeneration_.load();
        old->loadGeneration = imageLoad_.CurrentGeneration();
        old->path = CurrentSourcePath();
        HandleSplitReady(old.release());
        check(splitPreparing_ && splitDetectionRequest_ != 0u, L"same generation old request cannot clear new detection");
        RecordSplitTerminal(splitDetectionTerminal_, splitDetectionRequest_);
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitPreparing_ && splitDetectionRequest_ == 0u, L"scalar terminal retires exact allocation failure");

        SetFocus(hwnd_);
        controlledSplitCaptureResult_ = true;
        controlledSplitExportResult_ = E_PENDING;
        const auto entriesInRoot = [&]() {
            return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(rootText),
                std::filesystem::directory_iterator{}));
        };
        const auto entriesBeforeChoice = entriesInRoot();
        const auto requestsBeforeChoice = splitRequestSequence_;
        for (int action : {3, 4}) {
            controlledSplitDialogAction_ = action;
            ConfirmSplitExport();
            check(controlledSplitDialogCreated_ && controlledSplitDialogLastResult_ == IDCANCEL &&
                IsSplitMode() && !splitExporting_ && splitExportRequest_ == 0u &&
                splitRequestSequence_ == requestsBeforeChoice && entriesInRoot() == entriesBeforeChoice &&
                SameFileIdentity(sourceIdentity, QueryFileIdentity(CurrentSourcePath())),
                action == 3 ? L"native choice dialog close cancels before any export or file creation"
                    : L"native choice dialog Escape cancels before any export or file creation");
        }
        controlledSplitDialogAction_ = 1;
        controlledSplitDialogKeepButtonRight_ = false;
        ConfirmSplitExport();
        check(controlledSplitDialogKeepButtonRight_,
            L"source-preserving choice appears to the right of source-removing choice");
        check(splitExporting_ && waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }),
            L"real export worker retains failed post with published slices");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitExporting_ && splitExportRequest_ == 0u && SUCCEEDED(controlledSplitExportResult_) &&
            controlledSplitOutputs_.size() == splitSession_.ExportRects(1).size(),
            L"owner receives complete output list and retires export");
        const auto completeOutputs = controlledSplitOutputs_;
        controlledSplitOutputs_.clear();
        controlledSplitExportResult_ = E_PENDING;
        controlledSplitExportFailAfter_.store(1);
        ConfirmSplitExport();
        check(waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }), L"partial export retains terminal result");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitExporting_ && FAILED(controlledSplitExportResult_) && controlledSplitOutputs_.size() == 1u,
            L"partial failure preserves exact published output responsibility");
        const auto partialOutputs = controlledSplitOutputs_;
        // Exercise blank filtering through the same worker and publisher as real export.
        // Keep the photographed input unchanged; only the test-owned in-memory source changes.
        controlledSplitExportFailAfter_.store(-1);
        const auto originalSplitSource = splitSourceImage_;
        if (!originalSplitSource) {
            check(false, L"Split source survives the preceding export scenarios");
            fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
            return failures;
        }
        auto blankSource = std::make_shared<DecodedImage>(*originalSplitSource);
        const auto blankGrid = fasticc::DetectForcedGridSplit(SplitSourceView(), 2, 2);
        splitSession_.Reset(blankGrid);
        const auto blankRects = splitSession_.ExportRects(1);
        const auto& originalPixels = originalSplitSource->srgbPixels.empty()
            ? originalSplitSource->displayPixels : originalSplitSource->srgbPixels;
        blankSource->srgbPixels = originalPixels;
        for (std::size_t index = 0u; index < 2u; ++index) {
            const auto& rect = blankRects[index];
            for (int py = rect.top; py < rect.bottom; ++py) {
                for (int px = rect.left; px < rect.right; ++px) {
                    auto* pixel = blankSource->srgbPixels.data() +
                        (static_cast<std::size_t>(py) * blankSource->width + px) * 4u;
                    pixel[0] = pixel[1] = pixel[2] = index == 0u ? 255u : 0u;
                    pixel[3] = 255u;
                }
            }
        }
        splitSourceImage_ = blankSource;
        ConfirmSplitExport();
        check(waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }), L"mixed blank export reaches owner");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(!splitExporting_ && SUCCEEDED(controlledSplitExportResult_) &&
            controlledSplitSkippedBlank_ == 2u && controlledSplitOutputs_.size() == 2u,
            L"real publisher skips white and black slices and publishes content slices");
        bool keptOutputs = true;
        for (const auto& path : controlledSplitOutputs_) keptOutputs = keptOutputs &&
            GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
        check(keptOutputs && SameFileIdentity(sourceIdentity, QueryFileIdentity(CurrentSourcePath())),
            L"blank filtering preserves published content and original file");
        blankSource = std::make_shared<DecodedImage>(*blankSource);
        std::fill(blankSource->srgbPixels.begin(), blankSource->srgbPixels.end(), 255u);
        splitSourceImage_ = blankSource;
        ConfirmSplitExport();
        check(waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }), L"all blank export reaches owner");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(IsSplitMode() && !splitExporting_ && SUCCEEDED(controlledSplitExportResult_) &&
            controlledSplitSkippedBlank_ == 4u && controlledSplitOutputs_.empty() &&
            SameFileIdentity(sourceIdentity, QueryFileIdentity(CurrentSourcePath())),
            L"all blank export publishes nothing and preserves source and live session");
        controlledSplitCaptureResult_ = false;
        ConfirmSplitExport();
        check(waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }), L"all blank completion reaches normal UI path");
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(IsSplitMode() && !splitExporting_ && splitExportRequest_ == 0u &&
            SameFileIdentity(sourceIdentity, QueryFileIdentity(CurrentSourcePath())),
            L"normal all blank UI retains source and session without recycle prompt");
        controlledSplitCaptureResult_ = true;
        splitSourceImage_ = originalSplitSource;

        splitExportRequest_ = ++splitRequestSequence_;
        splitExporting_ = true;
        auto staleExport = std::make_unique<SplitExportAsyncResult>();
        staleExport->requestId = splitExportRequest_ - 1u;
        staleExport->generation = splitGeneration_.load();
        staleExport->sourcePath = CurrentSourcePath();
        staleExport->outputs = completeOutputs;
        HandleSplitExportReady(staleExport.release());
        check(splitExporting_, L"old export cannot clear a new request or remove committed outputs");
        auto closingExport = std::make_unique<SplitExportAsyncResult>();
        closingExport->requestId = splitExportRequest_;
        closingExport->outputs = partialOutputs;
        splitExportMailbox_.PublishRetained(std::move(closingExport), [](std::uintptr_t) { return false; });
        DrainSplitCompletions(true);
        check(!splitExporting_ && splitExportMailbox_.PendingCount() == 0u, L"close drain retires owned results");
        const auto filesExist = [&](const auto& paths) {
            return !paths.empty() && std::all_of(paths.begin(), paths.end(), [](const auto& path) {
                return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
            });
        };
        check(filesExist(completeOutputs) && filesExist(partialOutputs) && SameFileIdentity(sourceIdentity,
            QueryFileIdentity(CurrentSourcePath())), L"failed post stale and close preserve original and all published slices");
        const auto recycleSource = (std::filesystem::path(rootText) / L"split-recycle-source.jpg").wstring();
        const auto recycledCopy = (std::filesystem::path(rootText) / L"split-mock-recycled.jpg").wstring();
        check(CopyFileW(CurrentSourcePath().c_str(), recycleSource.c_str(), TRUE) != FALSE,
            L"recycle simulation creates project-owned source copy");
        const auto recycleIdentity = QueryFileIdentity(recycleSource);
        FileIdentityRecord concurrentIdentity{};
        const auto recycled = RecycleSplitSource(recycleSource, recycleIdentity, [&](const std::wstring& stage) {
            // The real transaction already owns the old object under stage.
            // A new file claiming its original name must never be recycled.
            if (!CopyFileW(CurrentSourcePath().c_str(), recycleSource.c_str(), TRUE)) return false;
            concurrentIdentity = QueryFileIdentity(recycleSource);
            return MoveFileExW(stage.c_str(), recycledCopy.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        });
        check(recycled.recycled && concurrentIdentity.valid && SameFileIdentity(concurrentIdentity,
            QueryFileIdentity(recycleSource)) && GetFileAttributesW(recycledCopy.c_str()) != INVALID_FILE_ATTRIBUTES,
            L"production recycle owner preserves concurrent same-name replacement");
        bool unexpectedAdapter = false;
        const auto changed = RecycleSplitSource(recycleSource, recycleIdentity, [&](const std::wstring&) {
            unexpectedAdapter = true;
            return true;
        });
        check(!changed.recycled && !unexpectedAdapter && SameFileIdentity(concurrentIdentity,
            QueryFileIdentity(recycleSource)), L"changed source version never reaches recycle adapter");
        controlledSplitPostFailure_.store(false);
        controlledSplitExportFailAfter_.store(-1);
        controlledSplitCaptureResult_ = false;
        controlledSplitOutputs_.clear();
        const auto preservedSource = CurrentSourcePath();
        const auto deleteGenerationBeforeChoices = deletePhotoGeneration_.load();
        const auto deletedUndoBeforeChoices = deletedAssetUndoStack_.size();
        // The earlier controlled exports intentionally stop at the completion
        // capture seam. Refresh once after those project-owned files exist so
        // this final real Keep export starts from a current complete directory
        // projection and its newly published identities are genuinely new.
        CancelSplitMode();
        folderBrowse_.SetPendingFolderPath(preservedSource);
        QueueFolderScan(preservedSource, folderBrowse_.NextScanGeneration(), true, false);
        const bool completeScanReady = pumpMessagesUntil(
            [&] { return !folderBrowse_.FolderScanPending(); }, 15000u);
        const auto indexedPaths = [&](const auto& paths) {
            return std::all_of(paths.begin(), paths.end(), [&](const auto& path) {
                const auto index = folderBrowse_.FindNavigationIndex(LogicalCacheKey(path));
                return index && *index < files_.size() && SamePath(files_[*index], path);
            });
        };
        const auto sourceIndexBeforeKeep = folderBrowse_.FindNavigationIndex(LogicalCacheKey(preservedSource));
        const bool completeFolderListReady = completeScanReady && !folderBrowse_.FolderScanPending() &&
            folderBrowse_.CompleteFolderProjectionPolicy() != fasticc::PathCasePolicy::Unknown &&
            sourceIndexBeforeKeep && *sourceIndexBeforeKeep < files_.size() &&
            SamePath(files_[*sourceIndexBeforeKeep], preservedSource) &&
            indexedPaths(completeOutputs) && indexedPaths(partialOutputs);
        check(completeFolderListReady,
            L"real Keep setup has a complete current-folder projection containing all prior controlled outputs");
        controlledSplitPostFailure_.store(true);
        EnterSplitMode();
        const bool keepDetectionReady = waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; });
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(keepDetectionReady && IsSplitMode() && !splitPreparing_ && splitSourceImage_,
            L"real Keep export starts from a ready production Split session");
        splitSession_.Reset(fasticc::DetectForcedGridSplit(SplitSourceView(), 2, 2));
        controlledSplitDialogAction_ = 1;
        ConfirmSplitExport();
        const bool keepExportReady = splitExporting_ &&
            waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; });
        check(keepExportReady, L"real Keep export publishes output identities to the existing mailbox");
        if (keepExportReady) SendMessageW(hwnd_, WM_NULL, 0, 0);
        const auto firstKeptSlice = lastSplitOutputPath_;
        const auto firstKeptIndex = folderBrowse_.FindNavigationIndex(LogicalCacheKey(firstKeptSlice));
        check(!IsSplitMode() && SamePath(CurrentSourcePath(), preservedSource) &&
            SameFileIdentity(sourceIdentity, QueryFileIdentity(preservedSource)) && filesExist(completeOutputs) &&
            deletePhotoGeneration_.load() == deleteGenerationBeforeChoices &&
            deletedAssetUndoStack_.size() == deletedUndoBeforeChoices && !deletePhotoBusy_ &&
            !firstKeptSlice.empty() && QueryFileIdentity(firstKeptSlice).valid &&
            folderBrowse_.FolderScanPending() && folderBrowse_.IsLiveFolderReconcile() &&
            firstKeptIndex && *firstKeptIndex < files_.size() && SamePath(files_[*firstKeptIndex], firstKeptSlice) &&
            SameFileIdentity(lastSplitOutputIdentity_, QueryFileIdentity(firstKeptSlice)),
            L"real Keep retains the source, admits no delete, and indexes the identity-verified first slice during reconcile");
        if (!firstKeptSlice.empty() && firstKeptIndex && *firstKeptIndex < files_.size()) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kContextOpenLastSplitOutput, 0u), 0);
            check(SamePath(CurrentSourcePath(), firstKeptSlice) && currentIndex_ == *firstKeptIndex &&
                folderBrowse_.FolderScanPending() && folderBrowse_.IsLiveFolderReconcile(),
                L"right-click Open Last Split Output uses the indexed first slice while folder reconcile is pending");

            auto orderWork = folderBrowse_.OrderContext();
            orderWork.generation = folderBrowse_.CurrentScanGeneration();
            orderWork.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
            orderWork.request.directory = std::filesystem::path(preservedSource).parent_path().wstring();
            orderWork.request.currentPath = firstKeptSlice;
            orderWork.request.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
            orderWork.request.discoverDirectorySource = true;
            orderWork.request.refreshCurrent = true;
            const bool orderTicketCurrent = folderBrowse_.CanCommitScan(orderWork.ticket);
            folderBrowse_.SetOrderContext(orderWork);
            explorerOrderPending_ = true;
            explorerOrderPendingGeneration_ = orderWork.generation;
            explorerOrderPendingSerial_ = orderWork.serial;
            check(orderTicketCurrent && folderBrowse_.FolderScanPending() &&
                folderBrowse_.IsLiveFolderReconcile() && explorerOrderPending_ &&
                !folderBrowse_.OrderWindow().usable(),
                L"controlled Explorer order reply is held under the live reconcile ticket without Shell access");

            const auto expectedPageIndex = localBrowseNeighbour(currentIndex_, 1);
            const std::wstring expectedPagePath = expectedPageIndex && *expectedPageIndex < files_.size()
                ? files_[*expectedPageIndex] : std::wstring{};
            const auto generationBeforePage = imageLoad_.CurrentGeneration();
            const auto serialBeforePage = navigationActiveSerial_;
            LARGE_INTEGER qpcFrequency{};
            QueryPerformanceFrequency(&qpcFrequency);
            const std::int64_t inputQpc = fasticc::QueryPerformanceTicks();
            const bool scanPendingAtInput = folderBrowse_.FolderScanPending();
            const bool orderPendingAtInput = explorerOrderPending_;
            Navigate(1);
            const std::int64_t navigateReturnQpc = fasticc::QueryPerformanceTicks();
            const ULONGLONG callToAckUpperBoundMs = qpcFrequency.QuadPart > 0 && navigateReturnQpc >= inputQpc
                ? static_cast<ULONGLONG>((navigateReturnQpc - inputQpc) * 1000 / qpcFrequency.QuadPart) : 0u;
            fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST",
                L"MEASURE event=local-Navigate-call-return-ack-upper-bound elapsedMs=" +
                std::to_wstring(callToAckUpperBoundMs) + L" scanPending=" +
                std::to_wstring(scanPendingAtInput ? 1u : 0u) + L" orderPending=" +
                std::to_wstring(orderPendingAtInput ? 1u : 0u) + L" target=" + CurrentSourcePath());
            const bool pageAccepted = expectedPageIndex && !expectedPagePath.empty() &&
                SamePath(CurrentSourcePath(), expectedPagePath) && currentIndex_ == *expectedPageIndex &&
                navigationActiveSerial_ == serialBeforePage + 1u &&
                imageLoad_.CurrentGeneration() > generationBeforePage && !HasPendingNavigationSteps();
            check(pageAccepted,
                L"page turn is accepted once through local order while directory scan and Explorer order remain pending");
            const auto acceptedTarget = CurrentSourcePath();
            const auto acceptedIndex = currentIndex_;
            const auto acceptedSerial = navigationActiveSerial_;

            auto lateOrder = std::make_unique<ExplorerOrderAsyncResult>();
            lateOrder->work = orderWork;
            lateOrder->window.directory = orderWork.request.directory;
            lateOrder->window.currentPath = acceptedTarget;
            lateOrder->window.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
            lateOrder->window.totalItemCount = files_.size();
            lateOrder->window.windowStartIndex = 0u;
            lateOrder->window.windowEndIndex = files_.size();
            lateOrder->window.currentExplorerIndex = acceptedIndex;
            lateOrder->window.currentWindowOffset = acceptedIndex;
            lateOrder->window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
            lateOrder->window.authoritative = true;
            for (std::size_t index = 0u; index < files_.size(); ++index) {
                fasticc::ExplorerOrderWindowItem item;
                item.displayPath = files_[index];
                item.explorerIndex = index;
                item.logicalPathKey = LogicalCacheKey(files_[index]);
                item.regularFile = true;
                lateOrder->window.items.push_back(std::move(item));
            }
            const auto replayWork = lateOrder->work;
            HandleExplorerOrderReady(std::move(lateOrder));
            check(!explorerOrderPending_ && SamePath(CurrentSourcePath(), acceptedTarget) &&
                currentIndex_ == acceptedIndex && navigationActiveSerial_ == acceptedSerial &&
                !HasPendingNavigationSteps(),
                L"late order completion keeps the accepted current target and does not replay the consumed input");
            auto staleOrder = std::make_unique<ExplorerOrderAsyncResult>();
            staleOrder->work = replayWork;
            HandleExplorerOrderReady(std::move(staleOrder));
            check(SamePath(CurrentSourcePath(), acceptedTarget) && currentIndex_ == acceptedIndex &&
                navigationActiveSerial_ == acceptedSerial && !HasPendingNavigationSteps(),
                L"duplicate old order reply cannot roll back or reapply the accepted navigation");

            const bool reconcileSettled = pumpMessagesUntil(
                [&] { return !folderBrowse_.FolderScanPending() && !explorerOrderPending_; }, 15000u);
            check(reconcileSettled && SamePath(CurrentSourcePath(), acceptedTarget) &&
                currentIndex_ < files_.size() && SamePath(files_[currentIndex_], acceptedTarget) &&
                navigationActiveSerial_ == acceptedSerial && !HasPendingNavigationSteps(),
                L"released folder scan preserves the page target and does not replay input");
            folderBrowse_.OrderWindow() = {};
            folderBrowse_.SetOrderSource(0u);
            folderBrowse_.SetOrderContext({});
            (void)folderBrowse_.TakeDirectoryOrderSource();
        }
        const auto sourceIndexAfterKeep = folderBrowse_.FindNavigationIndex(LogicalCacheKey(preservedSource));
        if (sourceIndexAfterKeep && *sourceIndexAfterKeep < files_.size()) {
            NavigateTo(*sourceIndexAfterKeep, true);
            check(pumpMessagesUntil([&] { return SamePath(CurrentSourcePath(), preservedSource) &&
                IsCurrentImageReadyForEditing() && !folderBrowse_.FolderScanPending(); }, 15000u),
                L"return to the retained original source before the removal scenario");
        }
        EnterSplitMode();
        const bool choiceDetectionReady = waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; });
        SendMessageW(hwnd_, WM_NULL, 0, 0);
        check(choiceDetectionReady && IsSplitMode() && !splitPreparing_, L"remove-source choice reenters real Split owner");
        if (choiceDetectionReady && IsSplitMode() && !completeOutputs.empty()) {
            splitSession_.Reset(fasticc::DetectForcedGridSplit(SplitSourceView(), 2, 2));
            controlledSplitDialogAction_ = 2;
            ConfirmSplitExport();
            check(waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }),
                L"native remove-source choice starts actual export only after confirmation");
            SendMessageW(hwnd_, WM_NULL, 0, 0);
            const auto firstSlice = lastSplitOutputPath_;
            const bool deleteReady = waitFor([&] { return deletePhotoMailbox_.PendingCount() != 0u; });
            auto removedResult = deleteReady ? deletePhotoMailbox_.TakeOldest() : nullptr;
            const bool removedResultDelivered = removedResult != nullptr;
            if (removedResult) HandleDeletePhotoReady(removedResult.release());
            const bool removedAndOpened = removedResultDelivered && !deletePhotoBusy_ &&
                SamePath(CurrentSourcePath(), firstSlice) && !folderBrowse_.FolderRefreshInProgress();
            if (!removedAndOpened) {
                const auto replaceDecision = CurrentOperationGate().CanReplaceSource();
                const auto currentPath = CurrentSourcePath();
                fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST",
                    L"remove-open-detail sourceExists=" + std::wstring(
                        GetFileAttributesW(preservedSource.c_str()) == INVALID_FILE_ATTRIBUTES ? L"0" : L"1") +
                    L" currentIsFirst=" + std::wstring(SamePath(currentPath, firstSlice) ? L"1" : L"0") +
                    L" firstIdentity=" + std::wstring(QueryFileIdentity(firstSlice).valid ? L"1" : L"0") +
                    L" outputsExist=" + std::wstring(filesExist(completeOutputs) ? L"1" : L"0") +
                    L" splitMode=" + std::wstring(IsSplitMode() ? L"1" : L"0") +
                    L" deleteBusy=" + std::wstring(deletePhotoBusy_ ? L"1" : L"0") +
                    L" deleteMailbox=" + std::to_wstring(deletePhotoMailbox_.PendingCount()) +
                    L" folderRefresh=" + std::wstring(folderBrowse_.FolderRefreshInProgress() ? L"1" : L"0") +
                    L" replaceAllowed=" + std::wstring(replaceDecision.allowed ? L"1" : L"0") +
                    L" replaceBlock=" + std::to_wstring(static_cast<unsigned>(replaceDecision.block)) +
                    L" current=" + currentPath + L" first=" + firstSlice);
            }
            check(removedAndOpened && !IsSplitMode() &&
                GetFileAttributesW(preservedSource.c_str()) == INVALID_FILE_ATTRIBUTES &&
                QueryFileIdentity(firstSlice).valid && filesExist(completeOutputs) &&
                deletedAssetUndoStack_.size() == deletedUndoBeforeChoices + 1u,
                L"confirmed full split removes exact original and opens first slice with existing Undo record");
            if (removedAndOpened) {
                check(folderBrowse_.IsLiveFolderReconcile() && folderBrowse_.FolderScanPending(),
                    L"remove-and-open first slice retains its trusted directory list while reconciliation is pending");
                const auto expectedAfterRemovalPage = localBrowseNeighbour(currentIndex_, 1);
                const std::wstring expectedAfterRemovalPath = expectedAfterRemovalPage &&
                    *expectedAfterRemovalPage < files_.size() ? files_[*expectedAfterRemovalPage] : std::wstring{};
                const auto removePageSerialBefore = navigationActiveSerial_;
                const auto removePageGenerationBefore = imageLoad_.CurrentGeneration();
                LARGE_INTEGER removeQpcFrequency{};
                QueryPerformanceFrequency(&removeQpcFrequency);
                const std::int64_t removeInputQpc = fasticc::QueryPerformanceTicks();
                const bool removeScanPendingAtInput = folderBrowse_.FolderScanPending();
                const bool removeOrderPendingAtInput = explorerOrderPending_;
                Navigate(1);
                const std::int64_t removeNavigateReturnQpc = fasticc::QueryPerformanceTicks();
                const ULONGLONG removeCallToAckUpperBoundMs = removeQpcFrequency.QuadPart > 0 &&
                    removeNavigateReturnQpc >= removeInputQpc
                    ? static_cast<ULONGLONG>((removeNavigateReturnQpc - removeInputQpc) * 1000 /
                        removeQpcFrequency.QuadPart) : 0u;
                fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST",
                    L"MEASURE event=remove-local-Navigate-call-return-ack-upper-bound elapsedMs=" +
                    std::to_wstring(removeCallToAckUpperBoundMs) + L" scanPending=" +
                    std::to_wstring(removeScanPendingAtInput ? 1u : 0u) + L" orderPending=" +
                    std::to_wstring(removeOrderPendingAtInput ? 1u : 0u) + L" target=" + CurrentSourcePath());
                const bool removePageAccepted = expectedAfterRemovalPage && !expectedAfterRemovalPath.empty() &&
                    SamePath(CurrentSourcePath(), expectedAfterRemovalPath) &&
                    currentIndex_ == *expectedAfterRemovalPage &&
                    navigationActiveSerial_ == removePageSerialBefore + 1u &&
                    imageLoad_.CurrentGeneration() > removePageGenerationBefore && !HasPendingNavigationSteps();
                check(removePageAccepted,
                    L"immediate page turn after source removal is accepted once from the live local list");
                const auto removedPageTarget = CurrentSourcePath();
                const auto removedPageSerial = navigationActiveSerial_;
                check(pumpMessagesUntil([&] { return !folderBrowse_.FolderScanPending(); }, 15000u) &&
                    SamePath(CurrentSourcePath(), removedPageTarget) && currentIndex_ < files_.size() &&
                    SamePath(files_[currentIndex_], removedPageTarget) &&
                    navigationActiveSerial_ == removedPageSerial && !HasPendingNavigationSteps(),
                    L"post-removal reconcile preserves the accepted page target without replay");
                folderBrowse_.OrderWindow() = {};
                folderBrowse_.SetOrderSource(0u);
                folderBrowse_.SetOrderContext({});
                (void)folderBrowse_.TakeDirectoryOrderSource();
                const auto firstSliceIndex = folderBrowse_.FindNavigationIndex(LogicalCacheKey(firstSlice));
                if (firstSliceIndex && *firstSliceIndex < files_.size()) {
                    NavigateTo(*firstSliceIndex, true);
                    check(pumpMessagesUntil([&] { return SamePath(CurrentSourcePath(), firstSlice) &&
                        IsCurrentImageReadyForEditing() && !folderBrowse_.FolderScanPending(); }, 15000u),
                        L"return to the accepted first slice before exercising its Undo record");
                } else check(false, L"first split slice remains indexed after reconcile");
                check(UndoLastDeletedAsset(), L"split source removal admits existing deleted-asset Undo");
                check(pumpMessagesUntil([&] { return !deletedAssetUndoBusy_ && QueryFileIdentity(preservedSource).valid; }, 10000u) &&
                    GetFileAttributesW(firstSlice.c_str()) != INVALID_FILE_ATTRIBUTES,
                    L"split removal Undo restores original without deleting any slices");
                check(pumpMessagesUntil([&] { return SamePath(CurrentSourcePath(), preservedSource) &&
                    IsCurrentImageReadyForEditing() && !folderBrowse_.FolderRefreshInProgress(); }, 10000u),
                    L"restored source becomes ready for pending-completion edit regression");
                EnterSplitMode();
                const bool redetected = waitFor([&] { return splitDetectionMailbox_.PendingCount() != 0u; });
                SendMessageW(hwnd_, WM_NULL, 0, 0);
                if (redetected && IsSplitMode()) {
                    splitSession_.Reset(fasticc::DetectForcedGridSplit(SplitSourceView(), 2, 2));
                    ConfirmSplitExport();
                    check(waitFor([&] { return splitExportMailbox_.PendingCount() != 0u; }),
                        L"second confirmed export reaches owner");
                    SendMessageW(hwnd_, WM_NULL, 0, 0);
                    check(waitFor([&] { return deletePhotoMailbox_.PendingCount() != 0u; }),
                        L"physical removal waits for owner delivery");
                    auto late = deletePhotoMailbox_.TakeOldest();
                    const auto revisionBeforeEdit = contentMutationRevision_;
                    FlipCurrent(true);
                    check(dirty_ && contentMutationRevision_ > revisionBeforeEdit,
                        L"real quick flip creates unsaved edits before removal completion delivery");
                    if (late) HandleDeletePhotoReady(late.release());
                    check(dirty_ && editWorkspaceRuntime_.Session().HasUnsavedChanges() &&
                        SamePath(CurrentSourcePath(), preservedSource),
                        L"late split removal completion preserves newer edits and cannot auto-navigate");
                    FlipCurrent(true);
                    check(!dirty_, L"inverse quick flip returns test source to clean state");
                    check(UndoLastDeletedAsset() && pumpMessagesUntil([&] { return !deletedAssetUndoBusy_ &&
                        QueryFileIdentity(preservedSource).valid; }, 10000u),
                        L"late completion retains a working original-file Undo checkpoint");
                } else check(false, L"second real Split detection completes");
            }
        }
        controlledSplitDialogAction_ = 0;
        CancelSplitMode();
        settings_.uiAnimations = originalAnimations;
        settings_.toolbarAutoHideEnabled = originalToolbarAutoHide;
        fasticc::AppendDiagnosticLog(L"SPLIT_PRODUCTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledSplitCloseTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || CurrentSourcePath().empty()) return -1;
        wchar_t root[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root, static_cast<DWORD>(std::size(root)));
        const auto source = CurrentSourcePath();
        if (std::filesystem::path(source).parent_path().lexically_normal() !=
            std::filesystem::path(root).lexically_normal()) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"SPLIT_CLOSE_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto pumpUntil = [&](const auto& ready) {
            const auto deadline = GetTickCount64() + 10000u;
            while (!ready() && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message); DispatchMessageW(&message);
                }
                Sleep(5u);
            }
            return ready();
        };
        controlledSplitDialogAction_ = 2;
        EnterSplitMode();
        const bool detected = pumpUntil([&] { return IsSplitMode() && !splitPreparing_ && splitSourceImage_; });
        check(detected, L"real Split detection is ready");
        if (detected) {
            splitSession_.Reset(fasticc::DetectForcedGridSplit(SplitSourceView(), 2, 2));
            ConfirmSplitExport();
            const bool opened = pumpUntil([&] { return !deletePhotoBusy_ && !lastSplitOutputPath_.empty() &&
                SamePath(CurrentSourcePath(), lastSplitOutputPath_) && IsCurrentImageReadyForEditing(); });
            check(opened && !QueryFileIdentity(source).valid, L"confirmed cut removes source and opens first output");
            check(deletedAssetUndoStack_.size() == 1u && deletedAssetUndoStack_.back().sessionUndoOnly,
                L"accepted split removal is session-only Undo");
            if (deletedAssetUndoStack_.size() == 1u && !deletedAssetUndoStack_.back().files.empty()) {
                const auto backup = deletedAssetUndoStack_.back().files.front().second;
                check(QueryFileIdentity(backup).valid && std::filesystem::exists(backup + L".map"),
                    L"original checkpoint and durable mapping remain available while open");
                wchar_t mode[8]{};
                GetEnvironmentVariableW(L"QIEWER_TEST_SPLIT_CLOSE_MODE", mode, static_cast<DWORD>(std::size(mode)));
                if (mode[0] == L'1') {
                    ClearDeletedAssetUndoHistory();
                    check(deletedAssetUndoStack_.empty() && QueryFileIdentity(backup).valid &&
                        !std::filesystem::exists(backup + L".recovery.txt"),
                        L"history retirement retains checkpoint under existing close owner without a false recovery note");
                }
            }
        }
        controlledSplitDialogAction_ = 0;
        fasticc::AppendDiagnosticLog(L"SPLIT_CLOSE_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    LRESULT RunControlledStructuredEditEntry(bool ai) {
        if (!ControlledGuiValidationMode()) return 1;
        // This seam is reached only through the existing controlled-test message.
        // Its source is the test host's project-local copy, never the user's file.
        wchar_t rootText[32768]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT",
            rootText, static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText) || CurrentSourcePath().empty()) return 1;
        const auto sourceParent = std::filesystem::path(CurrentSourcePath()).parent_path().lexically_normal();
        const auto root = std::filesystem::path(rootText).lexically_normal();
        if (sourceParent != root) {
            fasticc::AppendDiagnosticLog(L"STRUCTURED_EDIT_TEST", L"refused source outside test root");
            return 1;
        }
        if (ai) {
            const std::filesystem::path aiSource(CurrentSourcePath());
            const std::wstring extension = aiSource.extension().wstring();
            const auto firstFrame = (sourceParent / (aiSource.stem().wstring() + L"001" + extension)).wstring();
            const auto secondFrame = (sourceParent / (aiSource.stem().wstring() + L"002" + extension)).wstring();
            const std::vector<std::wstring> numberedAiPaths{firstFrame, secondFrame};
            const auto detected = fasticc::DetectImageSequence(numberedAiPaths, firstFrame);
            const bool aiExcluded = !qiewer::integration::ShouldRunSequenceDetection(firstFrame) &&
                detected.frames.empty();
            fasticc::AppendDiagnosticLog(L"STRUCTURED_EDIT_TEST",
                std::wstring(L"ai_sequence_candidate=") + (aiExcluded ? L"0" : L"1") +
                L" detected_frames=" + std::to_wstring(detected.frames.size()));
            if (!aiExcluded) return 1;
        }
        const auto stage = ai ? fasticc::PerformanceStage::AiEditEntry : fasticc::PerformanceStage::PsdEditEntry;
        std::wstring context;
        try {
            context = L"load_generation=" + std::to_wstring(imageLoad_.CurrentGeneration());
        } catch (...) {}
        fasticc::ScopedPerformanceStage timing(stage, context);
        if (ai) EnterAiElementEdit();
        else EnterPsdQuickEdit();
        const bool entered = ai ? AiElementEditActive() : PsdQuickEditActive();
        fasticc::AppendDiagnosticLog(L"STRUCTURED_EDIT_TEST",
            std::wstring(L"entered=") + (entered ? L"1" : L"0") +
            L" kind=" + (ai ? L"ai" : L"psd") + L" evidence=child-created");
        return entered ? 0 : 1;
    }

    LRESULT RunControlledStructuredEditClose() {
        if (!ControlledGuiValidationMode()) return 1;
        if (PsdQuickEditActive()) qiewer::psdedit::ForceClose(psdQuickEditWindow_);
        if (AiElementEditActive()) qiewer::aiedit::ForceClose(aiElementEditWindow_);
        const bool closed = !PsdQuickEditActive() && !AiElementEditActive();
        fasticc::AppendDiagnosticLog(L"STRUCTURED_EDIT_TEST",
            closed ? L"closed=1" : L"closed=0");
        return closed ? 0 : 1;
    }

    int RunControlledRawJpegGroupTests(unsigned phase) {
        if (!ControlledGuiValidationMode()) return -1;
        if (phase == 100u) return folderBrowse_.FolderScanPending() ? 1 : 0;
        if (phase == 101u) {
            if (folderBrowse_.FolderScanPending() || !currentImageMatchesSource_ || !currentImage_) return 0;
            return (IsRawExtension(CurrentSourcePath()) ? 2 : 1) |
                (folderBrowse_.RawJpegPreferRaw() ? 4 : 0) |
                (lastMetadataHudFormat_.find(L'\n') == std::wstring::npos ? 8 : 0) |
                (CanSwitchRawJpegGroupMember() ? 16 : 0);
        }
        if (phase == 102u) {
            if (currentImageFormatBadgeRect_.right <= currentImageFormatBadgeRect_.left ||
                currentImageFormatBadgeRect_.bottom <= currentImageFormatBadgeRect_.top) return 0;
            const int x = static_cast<int>(
                (currentImageFormatBadgeRect_.left + currentImageFormatBadgeRect_.right) * 0.5f);
            const int y = static_cast<int>(
                (currentImageFormatBadgeRect_.top + currentImageFormatBadgeRect_.bottom) * 0.5f);
            return static_cast<int>(MAKELONG(static_cast<WORD>(x), static_cast<WORD>(y)));
        }

        const auto phaseLabel = std::to_wstring(phase);
        const bool sequenceOffScenario = phase >= 20u && phase <= 22u;
        const bool sequenceOnScenario = phase >= 30u && phase <= 32u;
        const bool sequenceScenario = sequenceOffScenario || sequenceOnScenario;
        if ((phase > 11u && phase < 20u) || (phase > 22u && phase < 30u) || phase > 32u) {
            fasticc::AppendDiagnosticLog(L"RAW_GROUP_TEST",
                L"PHASE " + phaseLabel + L" FAIL invalid-phase request=" + CurrentSourcePath());
            return 1;
        }

        wchar_t rootText[32768]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT",
            rootText, static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) {
            fasticc::AppendDiagnosticLog(L"RAW_GROUP_TEST",
                L"PHASE " + phaseLabel + L" FAIL missing-controlled-root request=" + CurrentSourcePath());
            return 1;
        }

        const std::filesystem::path root = std::filesystem::path(rootText).lexically_normal();
        const std::wstring rawPath = (root / L"alias.ARW").wstring();
        const std::wstring jpgPath = (root / L"alias.jpg").wstring();
        const std::wstring nextPath = (root / L"fruits.jpg").wstring();
        const std::wstring lastPath = (root / L"replacement.jpg").wstring();
        const std::wstring sequence001Path = (root / L"sequence001.jpg").wstring();
        const std::wstring sequence002Path = (root / L"sequence002.jpg").wstring();
        const std::wstring sequence003Path = (root / L"sequence003.jpg").wstring();
        int failures = 0;
        int checks = 0;
        std::wstring failedChecks;
        const auto check = [&](bool condition, const wchar_t* label) {
            ++checks;
            if (condition) return true;
            ++failures;
            if (!failedChecks.empty()) failedChecks += L";";
            failedChecks += label;
            return false;
        };
        const auto finish = [&]() {
            std::wstring message = L"PHASE " + phaseLabel +
                (failures == 0 ? L" PASS " : L" FAIL ") +
                L"checks=" + std::to_wstring(checks) +
                L" failures=" + std::to_wstring(failures);
            if (!failedChecks.empty()) message += L" detail=" + failedChecks;
            message += L" request=" + CurrentSourcePath();
            fasticc::AppendDiagnosticLog(L"RAW_GROUP_TEST", message);
            if (phase == 11u || phase == 22u || phase == 32u) {
                fasticc::AppendDiagnosticLog(L"RAW_GROUP_TEST",
                    L"COMPLETE failures=" + std::to_wstring(failures) +
                    (failures == 0 ? L" PASS" : L" FAIL"));
            }
            return failures;
        };
        const auto fileExists = [](const std::wstring& path) {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES &&
                (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u;
        };
        const auto currentSourceInRoot = [&]() {
            const std::wstring current = CurrentSourcePath();
            return !current.empty() &&
                std::filesystem::path(current).parent_path().lexically_normal() == root;
        };

        if (!check(fileExists(rawPath) && fileExists(jpgPath) && fileExists(nextPath) && fileExists(lastPath),
                L"controlled RAW/JPG fixture files exist") ||
            !check(currentSourceInRoot(), L"current request stays inside controlled project folder")) {
            return finish();
        }
        if (sequenceScenario) {
            check(fileExists(sequence001Path) && fileExists(sequence002Path) && fileExists(sequence003Path),
                L"controlled numbered sequence fixture files exist");
        }
        if (!sequenceScenario && phase <= 5u) {
            check(settings_.rawJpegGroupBrowse, L"RAW/JPG group browse setting is enabled");
            check(folderBrowse_.RawJpegGroupProjectionUsable(), L"complete folder scan group projection is usable");
        }

        const auto jpgIndex = folderBrowse_.FindNavigationIndex(LogicalCacheKey(jpgPath));
        const auto rawIndex = folderBrowse_.FindNavigationIndex(LogicalCacheKey(rawPath));
        const auto nextIndex = folderBrowse_.FindNavigationIndex(LogicalCacheKey(nextPath));
        const auto lastIndex = folderBrowse_.FindNavigationIndex(LogicalCacheKey(lastPath));
        const auto sequence001Index = folderBrowse_.FindNavigationIndex(LogicalCacheKey(sequence001Path));
        const auto indexMatches = [&](const std::optional<std::size_t>& index,
                                      const std::wstring& path) {
            return index && *index < files_.size() && SamePath(files_[*index], path);
        };
        const bool pairIndexed = indexMatches(jpgIndex, jpgPath) && indexMatches(rawIndex, rawPath);

        switch (phase) {
        case 0u: {
            check(pairIndexed, L"FindNavigationIndex resolves alias JPG and RAW");
            if (pairIndexed) {
                check(!folderBrowse_.RawJpegPreferRaw(),
                    L"fresh controlled RAW/JPG session defaults to the JPG representative");
                const auto jpgOther = folderBrowse_.OtherMember(*jpgIndex);
                const auto rawOther = folderBrowse_.OtherMember(*rawIndex);
                check(jpgOther && rawOther && *jpgOther == *rawIndex && *rawOther == *jpgIndex,
                    L"alias JPG and RAW are mutual OtherMember entries");
                NavigateTo(*jpgIndex, true);
                check(currentIndex_ == *jpgIndex && SamePath(CurrentSourcePath(), jpgPath),
                    L"phase 0 issued navigation to alias JPG");
            }
            break;
        }
        case 1u: {
            const bool jpgPresented = pairIndexed && currentIndex_ == *jpgIndex &&
                currentImageMatchesSource_ && SamePath(CurrentSourcePath(), jpgPath);
            check(jpgPresented, L"phase 1 starts with the real JPG presented");
            if (jpgPresented) {
                const auto members = PhotoAssetPaths(jpgPath);
                check(members.size() == 1u && SamePath(members.front(), jpgPath),
                    L"group mode JPG operation selects only the current member with scan identity");
                check(CanSwitchRawJpegGroupMember(),
                    L"RAW/JPG switching uses normal navigation instead of a legacy rotation gate");
                if (check(EnsureQuickRasterEditSession(), L"start a quick edit bound to the presented JPG")) {
                    currentImageMatchesSource_ = false;
                    check(CanSwitchRawJpegGroupMember(), L"a source-bound quick preview can request the ordinary navigation prompt");
                    editWorkspaceRuntime_.SetSourceIdentity({});
                    check(!CanSwitchRawJpegGroupMember(), L"a quick preview without the current source identity cannot switch");
                    const auto checkpoint = editWorkspaceRuntime_.ResetWorkspace();
                    if (!checkpoint.empty()) DeleteUndoBackupFile(checkpoint);
                    currentImageMatchesSource_ = true;
                }
                const bool jpgFormatLabel =
                    lastMetadataHudFormat_ == FormatBadgeLabelWithColorMode(
                        DisplayRasterCompanionFormatName(jpgPath), CurrentImageEffectiveCmyk()) &&
                    lastMetadataHudFormat_.find_first_of(L"\r\n") == std::wstring::npos;
                check(jpgFormatLabel,
                    L"phase 1 drawn badge keeps the current JPG format and color mode as a single-line real-format label");
                const bool badgeDrawn = currentImageFormatBadgeRect_.right > currentImageFormatBadgeRect_.left &&
                    currentImageFormatBadgeRect_.bottom > currentImageFormatBadgeRect_.top;
                check(badgeDrawn, L"phase 1 has a drawn RAW/JPG format badge hit target");
                SetFocus(hwnd_);
                const bool savedCapture = gControlledFileSafetyDialogCapture;
                gControlledFileSafetyDialogCapture = true;
                dirty_ = true;
                SendMessageW(hwnd_, WM_KEYDOWN, 'J', 0);
                check(dirty_ && SamePath(CurrentSourcePath(), jpgPath) && !folderBrowse_.RawJpegPreferRaw(),
                    L"cancelling unsaved edits from the format key preserves source and preference");
                dirty_ = false;
                gControlledFileSafetyDialogCapture = savedCapture;
                SendMessageW(hwnd_, WM_KEYDOWN, 'J', 0);
                SendMessageW(hwnd_, WM_KEYUP, 'J', 0);
                const bool switchedToRaw = rawIndex && currentIndex_ == *rawIndex &&
                    IsRawExtension(CurrentSourcePath()) && SamePath(CurrentSourcePath(), rawPath);
                check(switchedToRaw, L"the default J shortcut requests the real RAW source");
                check(switchedToRaw && folderBrowse_.RawJpegPreferRaw(),
                    L"the shortcut publishes the same RAW browse preference as the format badge");
            }
            break;
        }
        case 2u: {
            const bool rawPresented = rawIndex && currentIndex_ == *rawIndex &&
                currentImageMatchesSource_ && SamePath(CurrentSourcePath(), rawPath);
            check(rawPresented, L"phase 2 starts with the real RAW presented");
            if (rawPresented) {
                check(folderBrowse_.RawJpegPreferRaw(),
                    L"RAW browse preference remains active after the switched member is presented");
                check(lastMetadataHudFormat_ == FormatBadgeLabelWithColorMode(
                        DisplayFormatName(rawPath), CurrentImageEffectiveCmyk()) &&
                    lastMetadataHudFormat_.find_first_of(L"\r\n") == std::wstring::npos,
                    L"phase 2 current RAW format label with color mode is real and single-line");
                check(RawViewportJpegCompanionPath(rawPath).empty(),
                    L"group mode has no RAW viewport JPG alias");
                check(PhotoAssetPaths(rawPath).size() == 1u,
                    L"group mode PhotoAssetPaths keeps the current RAW as one member");
                const auto expected = RawJpegGroupLocalNeighbour(*rawIndex, 1);
                const auto currentGroup = folderBrowse_.SameGroupIndices(*rawIndex);
                const bool skipsCurrentGroup = expected &&
                    std::find(currentGroup.begin(), currentGroup.end(), *expected) == currentGroup.end();
                check(expected && *expected < files_.size() && skipsCurrentGroup,
                    L"local group neighbour advances to a different group");
                if (expected && *expected < files_.size()) {
                    Navigate(1);
                    check(currentIndex_ == *expected && SamePath(CurrentSourcePath(), files_[*expected]),
                        L"Navigate(+1) follows RawJpegGroupLocalNeighbour");
                }
            }
            break;
        }
        case 3u: {
            const bool nextPresented = nextIndex && currentIndex_ == *nextIndex &&
                currentImageMatchesSource_ && SamePath(CurrentSourcePath(), nextPath);
            check(nextPresented, L"phase 3 starts with the next group image presented");
            SendMessageW(hwnd_, WM_KEYDOWN, 'J', 0);
            SendMessageW(hwnd_, WM_KEYUP, 'J', 0);
            check(SamePath(CurrentSourcePath(), nextPath) && folderBrowse_.RawJpegPreferRaw(),
                L"format shortcut on an unpaired photo preserves source and preference");
            const auto expectedLast = folderBrowse_.LastGroupRepresentative();
            check(expectedLast && lastIndex && *expectedLast == *lastIndex && *expectedLast < files_.size(),
                L"last group representative is available from the committed projection");
            if (nextPresented && expectedLast) {
                NavigateToBoundaryImage(true);
                check(currentIndex_ == *expectedLast &&
                    SamePath(CurrentSourcePath(), files_[*expectedLast]),
                    L"End navigation lands on LastGroupRepresentative");
            }
            break;
        }
        case 4u: {
            const auto expectedLast = folderBrowse_.LastGroupRepresentative();
            const auto expectedFirst = folderBrowse_.FirstGroupRepresentative();
            const bool lastPresented = expectedLast && currentIndex_ == *expectedLast &&
                currentImageMatchesSource_ && SamePath(CurrentSourcePath(), files_[*expectedLast]);
            check(lastPresented, L"phase 4 starts with the last group representative presented");
            check(expectedLast && lastIndex && *expectedLast == *lastIndex && *expectedLast < files_.size(),
                L"last group representative remains replacement.jpg");
            check(expectedFirst && *expectedFirst < files_.size(),
                L"first group representative is available from the committed projection");
            if (lastPresented && expectedFirst) {
                NavigateToBoundaryImage(false);
                check(currentIndex_ == *expectedFirst &&
                    SamePath(CurrentSourcePath(), files_[*expectedFirst]),
                    L"Home navigation lands on FirstGroupRepresentative");
            }
            break;
        }
        case 5u: {
            check(rawIndex && currentIndex_ == *rawIndex && currentImageMatchesSource_ &&
                SamePath(CurrentSourcePath(), rawPath), L"mode toggle starts with actual RAW presented");
            check(settings_.preferRasterCompanion, L"legacy companion default remains enabled");
            settings_.rawJpegGroupBrowse = false;
            RefreshRawJpegGroupBrowseProjection();
            check(SamePath(CurrentSourcePath(), rawPath), L"turning groups off immediately preserves actual RAW source");
            break;
        }
        case 6u: {
            check(!settings_.rawJpegGroupBrowse && settings_.preferRasterCompanion &&
                !RawJpegGroupNavigationActive() && !folderBrowse_.FolderScanPending(),
                L"completed mode-off scan retains legacy setting and retires group projection");
            check(SamePath(CurrentSourcePath(), rawPath) && currentImageMatchesSource_,
                L"completed mode-off scan preserves actual RAW presentation");
            Navigate(1);
            check(SamePath(CurrentSourcePath(), jpgPath), L"mode-off navigation follows legacy file ordering");
            break;
        }
        case 7u: {
            check(SamePath(CurrentSourcePath(), jpgPath) && currentImageMatchesSource_,
                L"legacy JPG source reached matching presentation");
            const auto members = PhotoAssetPaths(jpgPath);
            check(members.size() == 2u, L"old-mode paired operation scope remains intact");
            const auto jpgBefore = QueryFileIdentity(jpgPath);
            const auto rawBefore = QueryFileIdentity(rawPath);
            check(!MovePathsToRecycleBin(members) && GetLastError() == ERROR_INVALID_PARAMETER &&
                SameFileIdentity(jpgBefore, QueryFileIdentity(jpgPath)) &&
                SameFileIdentity(rawBefore, QueryFileIdentity(rawPath)),
                L"native recycle rejects missing expected identity versions before Shell");
            break;
        }
        case 8u: {
            check(!settings_.rawJpegGroupBrowse && SamePath(CurrentSourcePath(), jpgPath),
                L"group re-enable starts after navigation away from the startup source");
            settings_.rawJpegGroupBrowse = true;
            RefreshRawJpegGroupBrowseProjection();
            check(settings_.rawJpegGroupBrowse && !folderBrowse_.RawJpegGroupProjectionUsable(),
                L"re-enabling groups clears the old projection before the new scan commits");
            check(folderBrowse_.FolderScanPending() &&
                SamePath(folderBrowse_.PendingFolderPath(), CurrentSourcePath()),
                L"re-enable scan binds PendingFolderPath to the current non-startup member");
            break;
        }
        case 9u: {
            check(settings_.rawJpegGroupBrowse && !folderBrowse_.FolderScanPending() &&
                folderBrowse_.RawJpegGroupProjectionUsable() && rawIndex &&
                folderBrowse_.RawJpegPreferRaw() &&
                currentIndex_ == *rawIndex && currentImageMatchesSource_ &&
                SamePath(CurrentSourcePath(), rawPath),
                L"re-enable scan commits a usable projection and presents the preferred RAW member");
            check(pairIndexed && rawIndex && jpgIndex &&
                folderBrowse_.OtherMember(*jpgIndex) && *folderBrowse_.OtherMember(*jpgIndex) == *rawIndex,
                L"re-enable scan preserves the committed RAW/JPG pair identity");
            if (jpgIndex && rawIndex && *jpgIndex < files_.size() && *rawIndex < files_.size()) {
                NavigateTo(*jpgIndex);
                check(currentIndex_ == *rawIndex && SamePath(CurrentSourcePath(), rawPath),
                    L"post-toggle default navigation honors the published RAW preference");
            }
            break;
        }
        case 10u: {
            check(rawIndex && currentIndex_ == *rawIndex && SamePath(CurrentSourcePath(), rawPath),
                L"order replay setup starts from the real RAW member");
            if (jpgIndex && *jpgIndex < files_.size()) {
                const auto savedBinding = settings_.shortcutSwitchRawJpeg;
                settings_.shortcutSwitchRawJpeg = fasticc::MakeShortcutBinding('K');
                SendMessageW(hwnd_, WM_KEYDOWN, 'J', 0);
                check(SamePath(CurrentSourcePath(), rawPath), L"the old format key is retired after rebinding");
                SendMessageW(hwnd_, WM_KEYDOWN, 'K', 0);
                SendMessageW(hwnd_, WM_KEYUP, 'K', 0);
                settings_.shortcutSwitchRawJpeg = savedBinding;
                check(currentIndex_ == *jpgIndex && SamePath(CurrentSourcePath(), jpgPath) &&
                    !folderBrowse_.RawJpegPreferRaw(), L"the rebound key switches RAW back to the real JPG member");
            }
            break;
        }
        case 11u: {
            check(settings_.rawJpegGroupBrowse && folderBrowse_.RawJpegGroupProjectionUsable() &&
                jpgIndex && currentIndex_ == *jpgIndex && SamePath(CurrentSourcePath(), jpgPath),
                L"bounded order replay starts at the JPG member of a committed pair");
            const auto makeOrderItem = [&](const std::wstring& path, std::size_t explorerIndex) {
                fasticc::ExplorerOrderWindowItem item;
                item.displayPath = path;
                item.explorerIndex = explorerIndex;
                item.logicalPathKey = LogicalCacheKey(path);
                item.regularFile = true;
                return item;
            };
            const auto installOrderWindow = [&](std::uintptr_t sourceWindowHandle) {
                // This controlled fixture is an in-process bounded order only;
                // the source handle is the test-owned Viewer HWND, never a
                // Shell window or a live Explorer view.
                auto& window = folderBrowse_.OrderWindow();
                window = {};
                window.items.push_back(makeOrderItem(rawPath, 0u));
                window.items.push_back(makeOrderItem(jpgPath, 1u));
                window.directory = root.wstring();
                window.currentPath = jpgPath;
                window.sourceWindowHandle = sourceWindowHandle;
                window.totalItemCount = 2u;
                window.windowStartIndex = 0u;
                window.windowEndIndex = 2u;
                window.currentExplorerIndex = 1u;
                window.currentWindowOffset = 1u;
                window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
                window.authoritative = true;
            };
            const auto ownedWindow = reinterpret_cast<std::uintptr_t>(hwnd_);
            installOrderWindow(ownedWindow);
            check(folderBrowse_.OrderWindow().usable() && IsWindow(reinterpret_cast<HWND>(ownedWindow)),
                L"controlled order window uses the owned Viewer HWND as its valid source");
            const auto expectedAfterTwoLocalSteps = [&]() -> std::optional<std::size_t> {
                if (!jpgIndex) return std::nullopt;
                std::size_t expected = *jpgIndex;
                for (int step = 0; step < 2; ++step) {
                    const auto next = RawJpegGroupLocalNeighbour(expected, -1);
                    if (!next) return std::nullopt;
                    expected = *next;
                }
                return expected;
            };
            const auto validExpected = expectedAfterTwoLocalSteps();
            check(validExpected && *validExpected < files_.size() &&
                SamePath(files_[*validExpected], nextPath),
                L"two local group steps from alias JPG resolve exactly to fruits.jpg");
            ClearPendingNavigationSteps();
            QueuePendingNavigationStep(-1);
            QueuePendingNavigationStep(-1);
            ProcessPendingNavigationIntent();
            check(validExpected && currentIndex_ == *validExpected &&
                SamePath(CurrentSourcePath(), nextPath),
                L"valid bounded order replay consumes two exact local group steps to fruits.jpg");
            check(!folderBrowse_.OrderWindow().usable(),
                L"same-group order fallback retires the bounded window before local replay");

            if (jpgIndex && currentIndex_ != *jpgIndex) NavigateTo(*jpgIndex, true);
            installOrderWindow(static_cast<std::uintptr_t>(1u));
            check(folderBrowse_.OrderWindow().usable() &&
                !IsWindow(reinterpret_cast<HWND>(folderBrowse_.OrderWindow().sourceWindowHandle)),
                L"controlled order replay accepts an explicitly invalidated source handle");
            const auto invalidExpected = expectedAfterTwoLocalSteps();
            check(invalidExpected && *invalidExpected < files_.size() &&
                SamePath(files_[*invalidExpected], nextPath),
                L"invalid-source replay has the same exact two-step local expectation");
            ClearPendingNavigationSteps();
            QueuePendingNavigationStep(-1);
            QueuePendingNavigationStep(-1);
            ProcessPendingNavigationIntent();
            check(invalidExpected && currentIndex_ == *invalidExpected &&
                SamePath(CurrentSourcePath(), nextPath),
                L"closed-source order replay consumes two exact local group steps to fruits.jpg");
            check(!folderBrowse_.OrderWindow().usable(),
                L"closed-source order fallback retires the stale bounded window");
            break;
        }
        case 20u: {
            const auto sequenceCatalogIntact = [&]() {
                const auto& frames = sequenceSession_.Frames();
                return IsSequenceWorkspace() && SequenceActive() && frames.size() == 3u &&
                    SamePath(frames[0], sequence001Path) &&
                    SamePath(frames[1], sequence002Path) &&
                    SamePath(frames[2], sequence003Path);
            };
            check(sequence001Index && currentIndex_ == *sequence001Index &&
                SamePath(CurrentSourcePath(), sequence001Path),
                L"Sequence scenario starts from the numbered source");
            if (!IsSequenceWorkspace()) SetSequencePreviewEnabled(true);
            check(sequenceCatalogIntact(),
                L"Sequence owner commits the expected frame catalog before settings changes");
            check(settings_.rawJpegGroupBrowse, L"OFF scenario starts with RAW/JPEG grouping enabled");
            settings_.rawJpegGroupBrowse = false;
            RefreshRawJpegGroupBrowseProjection();
            check(!settings_.rawJpegGroupBrowse && !folderBrowse_.RawJpegGroupProjectionUsable() &&
                !folderBrowse_.FolderScanPending() &&
                folderBrowse_.RawJpegGroupProjectionRefreshPending() && sequenceCatalogIntact(),
                L"Sequence OFF setting change defers a derived refresh request without scanning");
            break;
        }
        case 21u: {
            const auto& frames = sequenceSession_.Frames();
            const std::wstring visibleBeforeExit = CurrentSourcePath();
            check(IsSequenceWorkspace() && SequenceActive() && frames.size() == 3u &&
                SamePath(frames[0], sequence001Path) && SamePath(frames[1], sequence002Path) &&
                SamePath(frames[2], sequence003Path),
                L"Sequence frame catalog remains intact immediately before exit");
            check(!settings_.rawJpegGroupBrowse &&
                folderBrowse_.RawJpegGroupProjectionRefreshPending(),
                L"OFF setting remains pending until the Sequence owner exits");
            SetSequencePreviewEnabled(false);
            check(!IsSequenceWorkspace() && !settings_.rawJpegGroupBrowse &&
                SamePath(CurrentSourcePath(), visibleBeforeExit),
                L"Sequence exit returns to Normal without changing the current numbered source");
            check(folderBrowse_.FolderScanPending() &&
                SamePath(folderBrowse_.PendingFolderPath(), CurrentSourcePath()) &&
                !folderBrowse_.RawJpegGroupProjectionUsable() &&
                !folderBrowse_.RawJpegGroupProjectionRefreshPending(),
                L"Normal owner queues the deferred OFF refresh and consumes only the accepted request");
            break;
        }
        case 22u: {
            const auto& frames = sequenceSession_.Frames();
            const std::filesystem::path rawValue(rawPath);
            const auto rawStem = LogicalCacheKey(
                (rawValue.parent_path() / rawValue.stem()).wstring());
            const auto restoredCompanion = folderBrowse_.FindRasterCompanionByStem(rawStem);
            check(!IsSequenceWorkspace() && !settings_.rawJpegGroupBrowse &&
                !folderBrowse_.FolderScanPending() && !folderBrowse_.RawJpegGroupProjectionUsable() &&
                !folderBrowse_.RawJpegGroupProjectionRefreshPending() &&
                SamePath(CurrentSourcePath(), folderBrowse_.PendingFolderPath()) &&
                std::find(frames.begin(), frames.end(), CurrentSourcePath()) != frames.end(),
                L"Normal owner commits the deferred OFF scan after Sequence exit");
            check(settings_.preferRasterCompanion && restoredCompanion &&
                SamePath(*restoredCompanion, jpgPath) &&
                SamePath(RawViewportJpegCompanionPath(rawPath), jpgPath),
                L"OFF scan restores the RAW viewport companion without changing the real thumbnail source");
            check(frames.size() == 3u && SamePath(frames[0], sequence001Path) &&
                SamePath(frames[1], sequence002Path) && SamePath(frames[2], sequence003Path),
                L"folder projection rebuild leaves the retained Sequence frame catalog unchanged");
            const std::wstring nextSequencePath = SamePath(CurrentSourcePath(), sequence002Path)
                ? sequence003Path : sequence002Path;
            const auto refreshedSequence002Index = folderBrowse_.FindNavigationIndex(
                LogicalCacheKey(nextSequencePath));
            check(refreshedSequence002Index && *refreshedSequence002Index < files_.size(),
                L"post-exit destination is indexed and differs from the playing frame");
            if (refreshedSequence002Index && *refreshedSequence002Index < files_.size()) {
                NavigateTo(*refreshedSequence002Index);
                check(currentIndex_ == *refreshedSequence002Index && SamePath(CurrentSourcePath(), nextSequencePath),
                    L"post-exit navigation still uses the committed full-scan file list");
            }
            break;
        }
        case 30u: {
            const auto sequenceCatalogIntact = [&]() {
                const auto& frames = sequenceSession_.Frames();
                return IsSequenceWorkspace() && SequenceActive() && frames.size() == 3u &&
                    SamePath(frames[0], sequence001Path) &&
                    SamePath(frames[1], sequence002Path) &&
                    SamePath(frames[2], sequence003Path);
            };
            check(!settings_.rawJpegGroupBrowse,
                L"ON scenario starts with RAW/JPEG grouping disabled");
            check(sequence001Index && currentIndex_ == *sequence001Index &&
                SamePath(CurrentSourcePath(), sequence001Path),
                L"ON scenario starts from the numbered source");
            if (!IsSequenceWorkspace()) SetSequencePreviewEnabled(true);
            check(sequenceCatalogIntact(),
                L"Sequence owner commits the expected frame catalog before the ON change");
            settings_.rawJpegGroupBrowse = true;
            RefreshRawJpegGroupBrowseProjection();
            check(settings_.rawJpegGroupBrowse && !folderBrowse_.RawJpegGroupProjectionUsable() &&
                !folderBrowse_.FolderScanPending() &&
                folderBrowse_.RawJpegGroupProjectionRefreshPending() && sequenceCatalogIntact(),
                L"Sequence ON setting change defers a derived refresh request without scanning");
            break;
        }
        case 31u: {
            const auto& frames = sequenceSession_.Frames();
            const std::wstring visibleBeforeExit = CurrentSourcePath();
            check(IsSequenceWorkspace() && SequenceActive() && settings_.rawJpegGroupBrowse &&
                folderBrowse_.RawJpegGroupProjectionRefreshPending() && frames.size() == 3u &&
                SamePath(frames[0], sequence001Path) && SamePath(frames[1], sequence002Path) &&
                SamePath(frames[2], sequence003Path),
                L"ON setting and Sequence frame catalog remain intact immediately before exit");
            SetSequencePreviewEnabled(false);
            check(!IsSequenceWorkspace() && settings_.rawJpegGroupBrowse &&
                SamePath(CurrentSourcePath(), visibleBeforeExit),
                L"ON scenario exits Sequence without changing the current numbered source");
            check(folderBrowse_.FolderScanPending() &&
                SamePath(folderBrowse_.PendingFolderPath(), CurrentSourcePath()) &&
                !folderBrowse_.RawJpegGroupProjectionUsable() &&
                !folderBrowse_.RawJpegGroupProjectionRefreshPending(),
                L"Normal owner queues the deferred ON refresh and consumes only the accepted request");
            break;
        }
        case 32u: {
            const auto& frames = sequenceSession_.Frames();
            check(!IsSequenceWorkspace() && settings_.rawJpegGroupBrowse &&
                !folderBrowse_.FolderScanPending() && folderBrowse_.RawJpegGroupProjectionUsable() &&
                !folderBrowse_.RawJpegGroupProjectionRefreshPending() &&
                SamePath(CurrentSourcePath(), folderBrowse_.PendingFolderPath()) &&
                std::find(frames.begin(), frames.end(), CurrentSourcePath()) != frames.end(),
                L"Normal owner commits the deferred ON projection after Sequence exit");
            check(frames.size() == 3u && SamePath(frames[0], sequence001Path) &&
                SamePath(frames[1], sequence002Path) && SamePath(frames[2], sequence003Path),
                L"ON projection rebuild leaves the retained Sequence frame catalog unchanged");
            const std::wstring nextSequencePath = SamePath(CurrentSourcePath(), sequence002Path)
                ? sequence003Path : sequence002Path;
            const auto refreshedSequence002Index = folderBrowse_.FindNavigationIndex(
                LogicalCacheKey(nextSequencePath));
            check(refreshedSequence002Index && *refreshedSequence002Index < files_.size(),
                L"ON post-exit destination is indexed and differs from the playing frame");
            if (refreshedSequence002Index && *refreshedSequence002Index < files_.size()) {
                NavigateTo(*refreshedSequence002Index);
                check(currentIndex_ == *refreshedSequence002Index && SamePath(CurrentSourcePath(), nextSequencePath),
                    L"ON post-exit navigation uses the committed full-scan file list");
            }
            break;
        }
        }
        return finish();
    }

    // Case 32 exercises the thumbnail-to-normal-view boundary with the real
    // folder scan and real ARW pixels.  The cache entries below are deliberately
    // injected by this controlled test: ExplorerCache/alreadyBadged=true is a
    // simulated Shell-baked tile provenance marker, not a call into the Shell
    // thumbnail cache.  Keeping that distinction in the evidence prevents a
    // passing helper-only test from being mistaken for a real Explorer result.
    int RunControlledThumbnailTransitionBadgeTests(unsigned phase) {
        if (!ControlledGuiValidationMode()) return -1;
        if (phase == 100u) return folderBrowse_.FolderScanPending() ? 1 : 0;
        if (phase != 0u && phase != 1u && phase != 2u && phase != 200u) {
            fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST",
                L"PHASE " + std::to_wstring(phase) + L" FAIL invalid-phase");
            return 1;
        }

        wchar_t rootText[32768]{};
        const DWORD rootLength = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT",
            rootText, static_cast<DWORD>(std::size(rootText)));
        if (!rootLength || rootLength >= std::size(rootText)) {
            fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST",
                L"PHASE " + std::to_wstring(phase) + L" FAIL missing-controlled-root");
            return 1;
        }
        const std::filesystem::path root = std::filesystem::path(rootText).lexically_normal();
        const std::wstring rawPath = (root / L"alias.ARW").wstring();
        const std::wstring jpgPath = (root / L"alias.jpg").wstring();
        const std::wstring cleanSourcePath = (root / L"fruits.jpg").wstring();

        if (phase == 200u) {
            const bool targetCommitted =
                SamePath(CurrentSourcePath(), rawPath) &&
                currentImageMatchesSource_ && currentImage_ && bitmap_;
            const bool gridClosed =
                !normalThumbnailBrowserState_.visible &&
                !normalThumbnailBrowserState_.closing &&
                normalThumbnailBrowserState_.transitionStartedAt == 0u &&
                normalThumbnailBrowserState_.selectedPath.empty() &&
                normalThumbnailBrowserState_.frozenTransitionBitmap == nullptr;
            if (targetCommitted && gridClosed) {
                fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST",
                    L"PHASE 200 PASS targetCommitted=1 gridClosed=1 raw=" + rawPath);
                return 0;
            }
            return 1;
        }

        wchar_t modeText[32]{};
        const DWORD modeLength = GetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_THUMBNAIL_TRANSITION_BADGE_MODE",
            modeText, static_cast<DWORD>(std::size(modeText)));
        const std::wstring mode = modeLength && modeLength < std::size(modeText)
            ? std::wstring(modeText, modeLength) : std::wstring{};
        const std::wstring modeLabel = mode.empty() ? std::wstring(L"missing") : mode;
        const bool cleanMode = mode == L"clean";
        const bool badgedMode = mode == L"badged";

        int failures = 0;
        int checks = 0;
        std::wstring failedChecks;
        const auto check = [&](bool condition, const wchar_t* label) {
            ++checks;
            if (condition) return true;
            ++failures;
            if (!failedChecks.empty()) failedChecks += L";";
            failedChecks += label;
            return false;
        };
        const auto finish = [&]() {
            std::wstring message = L"PHASE " + std::to_wstring(phase) +
                (failures == 0 ? L" PASS " : L" FAIL ") +
                L"checks=" + std::to_wstring(checks) +
                L" failures=" + std::to_wstring(failures) +
                L" mode=" + modeLabel;
            if (!failedChecks.empty()) message += L" detail=" + failedChecks;
            message += L" raw=" + rawPath;
            fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST", message);
            if (phase == 2u) {
                fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST",
                    L"COMPLETE failures=" + std::to_wstring(failures) +
                    (failures == 0 ? L" PASS" : L" FAIL") +
                    L" mode=" + modeLabel);
            }
            return failures;
        };
        const auto fileExists = [](const std::wstring& path) {
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return attributes != INVALID_FILE_ATTRIBUTES &&
                (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u;
        };
        const auto currentSourceInRoot = [&]() {
            const std::wstring current = CurrentSourcePath();
            return !current.empty() &&
                std::filesystem::path(current).parent_path().lexically_normal() == root;
        };

        if (phase == 2u) {
            check(SamePath(CurrentSourcePath(), rawPath) && currentImage_ &&
                currentImageMatchesSource_ && bitmap_,
                L"real RAW target is committed to the main canvas");
            check(!normalThumbnailBrowserState_.visible &&
                !normalThumbnailBrowserState_.closing &&
                normalThumbnailBrowserState_.transitionStartedAt == 0u &&
                normalThumbnailBrowserState_.selectedPath.empty() &&
                normalThumbnailBrowserState_.frozenTransitionBitmap == nullptr,
                L"normal thumbnail grid close completed and old frozen tile was released");
            const bool native = currentImage_ && !currentImage_->fromRawPreview;
            fasticc::RawPreviewAuthority authority = fasticc::RawPreviewAuthority::Unknown;
            if (currentImage_ && currentImage_->fromRawPreview) {
                authority = imageCache_.LookupRawPreviewAuthority(
                    LogicalCacheKey(rawPath), currentImage_.get());
            }
            const bool validatedPreview = currentImage_ && currentImage_->fromRawPreview &&
                (authority == fasticc::RawPreviewAuthority::ValidatedEmbedded ||
                 authority == fasticc::RawPreviewAuthority::ValidatedLibRaw);
            check(native || validatedPreview,
                L"committed RAW is native or carries validated embedded/LibRaw preview authority");
            fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST",
                L"phase2_target=raw native=" + std::to_wstring(native ? 1 : 0) +
                L" fromRawPreview=" + std::to_wstring(currentImage_ && currentImage_->fromRawPreview ? 1 : 0) +
                L" authority=" + std::wstring(fasticc::RawPreviewAuthorityName(authority)));
            return finish();
        }

        if (phase == 0u) {
            check(fileExists(rawPath) && fileExists(jpgPath) && fileExists(cleanSourcePath),
                L"real alias.ARW, same-stem JPG, and clean source fixtures exist");
            check(currentSourceInRoot(), L"current source remains inside the controlled project folder");
            check(workspaceMode_ == WorkspaceMode::Normal,
                L"thumbnail transition case runs in the normal viewer workspace");
            if (!ViewportThumbnailBrowserActive()) ToggleViewportThumbnailBrowserAtCursor(false);
            NavigateThumbnailBrowserToFolder(root.wstring());
            check(folderBrowse_.FolderScanPending(),
                L"actual thumbnail grid entry queues the existing folder scan owner");
            return finish();
        }

        const bool sourceReadyBeforeTransition = currentImage_ && bitmap_ && currentImageMatchesSource_ &&
            currentSourceInRoot() && !SamePath(CurrentSourcePath(), rawPath);
        check(cleanMode || badgedMode,
            L"controlled run declares clean or simulated Shell-badged cache mode");
        check(fileExists(rawPath) && fileExists(jpgPath) && fileExists(cleanSourcePath),
            L"real alias.ARW, same-stem JPG, and clean source fixtures remain present");
        check(!folderBrowse_.FolderScanPending() && ViewportThumbnailBrowserActive(),
            L"phase 1 enters after the real thumbnail grid scan is committed");
        check(sourceReadyBeforeTransition,
            L"main canvas is already a committed clean source before the RAW transition");

        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const std::size_t displayCount = NormalThumbnailBrowserDisplayItemCount();
        std::optional<std::size_t> rawItem;
        for (std::size_t item = 0u; item < displayCount; ++item) {
            const auto itemPath = NormalThumbnailBrowserImagePathForItem(item);
            if (itemPath && SamePath(*itemPath, rawPath)) {
                rawItem = item;
                break;
            }
        }
        check(rawItem.has_value() && std::any_of(sourceFiles.begin(), sourceFiles.end(),
            [&](const std::wstring& candidate) { return SamePath(candidate, rawPath); }),
            L"real grid source list and display candidates contain alias.ARW");
        if (!rawItem || !sourceReadyBeforeTransition || (!cleanMode && !badgedMode)) return finish();

        // This test owns the fixture folder scan, so its identity is the
        // production snapshot identity used by ThumbnailBitmapForPath.  Using
        // QueryFileIdentity here would bypass the cache-generation authority.
        const FileIdentityRecord rawIdentity = CachedFolderIdentity(rawPath);
        check(rawIdentity.valid, L"folder scan snapshot supplies alias.ARW identity for cache injection");
        if (!rawIdentity.valid) return finish();
        check(wicFactory_ != nullptr, L"WIC factory is available for real RAW pixel decode");
        if (!wicFactory_) return finish();

        std::shared_ptr<DecodedImage> rawPixels;
        const HRESULT rawDecodeHr = DecodePath(wicFactory_, rawPath, L"", rawPixels,
            720u, false, false);
        const bool rawPixelsReady = SUCCEEDED(rawDecodeHr) && rawPixels &&
            rawPixels->width > 0u && rawPixels->height > 0u &&
            (!rawPixels->displayPixels.empty() || !rawPixels->srgbPixels.empty());
        check(rawPixelsReady,
            L"real alias.ARW DecodePath yields display pixels for the transition fixture");
        if (!rawPixelsReady) return finish();

        std::shared_ptr<DecodedImage> injectedPixels = rawPixels;
        bool sentinelInjected = false;
        if (badgedMode) {
            injectedPixels = std::make_shared<DecodedImage>(*rawPixels);
            const auto paintSentinel = [](std::vector<BYTE>& pixels, UINT width, UINT height) {
                const std::size_t required = static_cast<std::size_t>(width) * height * 4u;
                if (width == 0u || height == 0u || pixels.size() < required) return false;
                const UINT sentinelWidth = std::min<UINT>(width, 24u);
                const UINT sentinelHeight = std::min<UINT>(height, 24u);
                for (UINT y = 0u; y < sentinelHeight; ++y) {
                    for (UINT x = 0u; x < sentinelWidth; ++x) {
                        BYTE* pixel = pixels.data() +
                            (static_cast<std::size_t>(y) * width + x) * 4u;
                        pixel[0] = 0u;
                        pixel[1] = 0u;
                        pixel[2] = 255u;
                        pixel[3] = 255u;
                    }
                }
                return true;
            };
            const bool displaySentinel = paintSentinel(
                injectedPixels->displayPixels, injectedPixels->width, injectedPixels->height);
            const bool srgbSentinel = paintSentinel(
                injectedPixels->srgbPixels, injectedPixels->width, injectedPixels->height);
            sentinelInjected = displaySentinel || srgbSentinel;
            check(injectedPixels != rawPixels && sentinelInjected,
                L"badged simulation uses an independent real-RAW pixel copy with a sentinel");
        }

        // RAW companion substitution is a separate browse policy.  Pin this
        // controlled transition to the actual alias.ARW cache key so the test
        // proves the badge provenance decision on the selected RAW tile itself.
        const bool originalPreferRasterCompanion = settings_.preferRasterCompanion;
        settings_.preferRasterCompanion = false;
        const auto restoreBrowsePolicy = [&]() {
            settings_.preferRasterCompanion = originalPreferRasterCompanion;
        };
        const auto injectThumbnailCache = [&](bool alreadyBadged) {
            ClearThumbnailBitmaps();
            ClearThumbnailImageCache();
            {
                const auto sync = imageCache_.AcquireThumbnailSyncLease();
                thumbnailImageCache_[LogicalCacheKey(rawPath)] = ThumbnailImageCacheEntry{
                    injectedPixels, rawIdentity, ++thumbnailUseCounter_, alreadyBadged,
                    alreadyBadged ? ThumbnailPixelProvenance::ExplorerCache
                                  : ThumbnailPixelProvenance::QiewerClean};
            }
            fasticc::AppendDiagnosticLog(L"THUMBNAIL_TRANSITION_BADGE_TEST",
                L"cache_injection=controlled-only simulatedShellBakedBadge=" +
                std::to_wstring(alreadyBadged ? 1 : 0) +
                L" actualShellCache=0 provenance=" +
                std::wstring(alreadyBadged ? L"ExplorerCache" : L"QiewerClean") +
                L" alreadyBadged=" + std::to_wstring(alreadyBadged ? 1 : 0) +
                L" pixelSentinel=" + std::to_wstring(sentinelInjected ? 1 : 0) +
                L" path=" + rawPath);
        };
        const auto cachedEntryMatches = [&](bool alreadyBadged,
                                             ThumbnailPixelProvenance provenance) {
            const auto found = LookupThumbnailImage(LogicalCacheKey(rawPath), rawIdentity);
            return found.image == injectedPixels && found.alreadyBadged == alreadyBadged &&
                found.provenance == provenance && SameFileIdentity(found.identity, rawIdentity);
        };

        injectThumbnailCache(cleanMode ? false : true);
        check(cachedEntryMatches(cleanMode ? false : true,
            cleanMode ? ThumbnailPixelProvenance::QiewerClean : ThumbnailPixelProvenance::ExplorerCache),
            cleanMode
                ? L"controlled QiewerClean/alreadyBadged=0 cache entry is installed"
                : L"controlled ExplorerCache/alreadyBadged=1 entry simulates a Shell-baked tile");
        const std::shared_ptr<DecodedImage> cleanCanvasImage = currentImage_;
        ID2D1Bitmap* cleanCanvasBitmap = bitmap_;

        ID2D1Bitmap* proxy = CleanThumbnailTransitionProxyForPath(rawPath);
        if (cleanMode) {
            check(proxy != nullptr && !ThumbnailPixelsAlreadyContainFormatBadge(rawPath),
                L"QiewerClean/alreadyBadged=0 is accepted as a clean transition proxy");
        } else {
            check(proxy == nullptr && ThumbnailPixelsAlreadyContainFormatBadge(rawPath),
                L"ExplorerCache/alreadyBadged=1 is rejected as a magnified transition proxy");
        }

        OpenNormalThumbnailBrowserItem(*rawItem);
        check(SamePath(normalThumbnailBrowserState_.selectedPath, rawPath),
            L"production OpenNormalThumbnailBrowserItem targets the real alias.ARW grid item");
        if (cleanMode) {
            check(normalThumbnailBrowserState_.frozenTransitionBitmap != nullptr &&
                !normalThumbnailBrowserState_.transitionUsesCommittedBitmap,
                L"production OpenNormalThumbnailBrowserItem keeps the clean frozen transition lifecycle");
        } else {
            check(normalThumbnailBrowserState_.frozenTransitionBitmap == nullptr &&
                !normalThumbnailBrowserState_.transitionUsesCommittedBitmap,
                L"production OpenNormalThumbnailBrowserItem does not freeze the simulated Shell-badged tile");
        }
        check(currentImage_ == cleanCanvasImage && bitmap_ == cleanCanvasBitmap &&
            currentImageMatchesSource_ && SamePath(CurrentSourcePath(), cleanSourcePath),
            L"real decoded main canvas remains the original clean source after tile handoff");
        restoreBrowsePolicy();
        return finish();
    }

    int RunControlledSessionRotationTests() {
        if (!ControlledGuiValidationMode()) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"SESSION_ROTATION_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto waitFor = [&](auto ready, ULONGLONG timeout) {
            const auto deadline = GetTickCount64() + timeout;
            while (!ready() && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    if (message.message == WM_QUIT) return false;
                    TranslateMessage(&message); DispatchMessageW(&message);
                }
                Sleep(5u);
            }
            return ready();
        };
        if (!waitFor([&] { return currentImage_ && bitmap_ && currentImageMatchesSource_ &&
                !imageLoad_.IsForegroundActive(); }, 15000u)) return 1;
        const auto path = CurrentSourcePath();
        const auto sourceIdentity = QueryFileIdentity(path);
        const bool animations = settings_.uiAnimations;
        settings_.uiAnimations = false;
        EnterQuickCrop();
        const bool entered = waitFor([&] { return editWorkspaceRuntime_.Active() &&
            !editWorkspaceRuntime_.PrepareBusy() && editWorkspaceRuntime_.OriginalPreview() &&
            editActiveTool_ == fasticc::EditTool::CropTransform; }, 15000u);
        check(entered, L"real source enters the production Quick crop owner");
        if (!entered) { settings_.uiAnimations = animations; return failures + 1; }
        const auto source = editWorkspaceRuntime_.OriginalPreview();
        check(source->width != source->height, L"rotation fixture has a non-square canvas");
        const auto beforeHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        for (int turn = 1; turn <= 4; ++turn) {
            settings_.uiAnimations = turn != 1;
            RotateCurrent(true);
            fasticc::EditRecipe expectedRecipe;
            fasticc::EditOperation rotation; rotation.kind = fasticc::EditOperationKind::Rotate90; rotation.quarterTurns = turn;
            expectedRecipe.Append(rotation);
            const auto expected = fasticc::ApplyEditRecipe(*source, expectedRecipe);
            const bool presented = waitFor([&] { return !editWorkspaceRuntime_.RestoreRequestActive() &&
                currentImage_ && expected && currentImage_->width == expected->width &&
                currentImage_->height == expected->height && currentImage_->srgbPixels == expected->srgbPixels; }, 15000u);
            check(presented && editActiveTool_ == fasticc::EditTool::CropTransform &&
                CurrentEditSessionState().crop.quarterTurns == turn % 4 &&
                CurrentEditSessionState().crop.rotationDegrees == 0.0f,
                L"whole-image rotation commits exact pixels and swapped axes before any Escape");
            check(bitmap_ && currentImage_ && bitmap_->GetPixelSize().width == currentImage_->width &&
                bitmap_->GetPixelSize().height == currentImage_->height,
                L"accepted rotation keeps bitmap dimensions and CPU pixels together");
        }
        check(!editWorkspaceRuntime_.Session().HasUnsavedChanges() &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == beforeHistory + 4u,
            L"four quarter turns return to clean source with four Undo checkpoints");
        UndoEditSessionState();
        check(CurrentEditSessionState().crop.quarterTurns == 3, L"Undo restores the previous whole-image orientation");
        RedoEditSessionState();
        check(CurrentEditSessionState().crop.quarterTurns == 0 && !editWorkspaceRuntime_.Session().HasUnsavedChanges(),
            L"Redo restores the clean full revolution");
        LeaveEditWorkspaceNow();
        settings_.uiAnimations = animations;
        check(SameFileIdentity(sourceIdentity, QueryFileIdentity(path)),
            L"session rotation and Undo never modify the original source file");
        const bool jpegFixture = fasticc::IsJpegFamilyExtension(path);
        if (jpegFixture || HasExtension(path, {L".png"})) {
            const auto isReady = [&] {
                return !editWorkspaceRuntime_.Active() && !imageLoad_.IsForegroundActive() &&
                    currentImage_ && bitmap_ && currentImageMatchesSource_;
            };
            check(waitFor(isReady, 15000u), L"ordinary raster view is ready for guarded keyboard rotation");
            // Exercise both sides of the OneShot completion race on owned copies.
            // A settled Native frame can still have a tiny pre-upgrade disk baseline.
            const auto cropPath = (std::filesystem::path(path).parent_path() /
                (L"crop_return_" + CreateUniqueTempToken() + std::filesystem::path(path).extension().wstring())).wstring();
            const auto initialFiles = files_;
            const auto initialIndex = currentIndex_;
            const bool copied = CopyFileW(path.c_str(), cropPath.c_str(), TRUE) != FALSE;
            check(copied, L"create independent crop Undo fixture");
            if (copied) {
                files_.push_back(cropPath);
                const auto goTo = [&](const std::wstring& target) {
                    const auto found = std::find(files_.begin(), files_.end(), target);
                    if (found == files_.end()) return false;
                    const auto targetIndex = static_cast<size_t>(found - files_.begin());
                    if (currentIndex_ == targetIndex + 1u) Navigate(-1);
                    else NavigateTo(targetIndex, true);
                    return waitFor([&] { return isReady() && SamePath(displayedSourceIdentityPath_, target) &&
                        RasterReadyForViewport(currentImage_); }, 5000u);
                };
                std::vector<BYTE> original, edited, recovered;
                const bool ready = goTo(cropPath) && ReadImageFileBytes(cropPath, original);
                check(ready, L"crop Undo fixture has a settled source");
                const bool savedCropOverwrite = settings_.overwriteOriginal;
                settings_.overwriteOriginal = true;
                enum class CropUndoCase { Queued, Return, EarlyFrame, Replaced };
                for (auto scenario : {CropUndoCase::Queued, CropUndoCase::Return,
                        CropUndoCase::EarlyFrame, CropUndoCase::Replaced}) {
                    if (!ready || !currentImage_) break;
                    const auto originalFrame = currentImage_;
                    diskBaselineImage_ = fasticc::BuildPreviewProxy(*originalFrame, 64u);
                    if (scenario == CropUndoCase::EarlyFrame) {
                        const auto identity = displayedSourceIdentity_;
                        DisplayLoadedImage(diskBaselineImage_, &identity);
                    }
                    EnterQuickCrop();
                    if (!editWorkspaceRuntime_.Active()) { check(false, L"enter repeat Quick crop"); break; }
                    const float w = static_cast<float>(currentImage_->width);
                    const float h = static_cast<float>(currentImage_->height);
                    cropRectImage_ = D2D1::RectF(w * .1f, h * .1f, w * .9f, h * .9f);
                    cropHasSelection_ = true;
                    cropRotationDegrees_ = 0.0f;
                    if (!ConfirmEditorCrop()) { check(false, L"confirm repeat Quick crop"); break; }
                    if (scenario == CropUndoCase::Queued) HandleEditWorkspaceKeyRoute('Z', true);
                    const bool saved = waitFor([&] { return !recipeSave_.HasPending() &&
                        !editWorkspaceRuntime_.Active() && !editCommitCoordinator_.Active(); }, 5000u);
                    check(saved, L"Quick crop transaction settles");
                    if (!saved) break;
                    if (scenario == CropUndoCase::EarlyFrame) {
                        UndoLastEdit();
                        check(waitFor([&] { return isReady() && RasterReadyForViewport(currentImage_) &&
                                SourceDimensionsForImage(*currentImage_) == SourceDimensionsForImage(*originalFrame);
                            }, 5000u) && ReadImageFileBytes(cropPath, recovered) && recovered == original,
                            L"Undo with only an early preview loads the restored source to viewport quality");
                        continue;
                    }
                    const bool returning = scenario != CropUndoCase::Queued;
                    if (returning) {
                        const bool cropped = waitFor(isReady, 5000u) &&
                            ReadImageFileBytes(cropPath, edited) && edited != original;
                        check(cropped, L"crop changes the actual image before navigation");
                        if (!cropped || !goTo(path)) { check(false, L"visit neighbor after crop"); break; }
                        UndoLastEdit();
                        check(SameFileIdentity(sourceIdentity, QueryFileIdentity(path)) &&
                            ReadImageFileBytes(cropPath, recovered) && recovered == edited,
                            L"Undo on neighbor cannot apply the other image's crop checkpoint");
                        if (scenario == CropUndoCase::Replaced) {
                            const bool replaced = CopyFileW(path.c_str(), cropPath.c_str(), FALSE) != FALSE;
                            const auto foreign = QueryFileIdentity(cropPath);
                            const bool returned = replaced && goTo(cropPath);
                            if (returned) UndoLastEdit();
                            check(returned && undoStack_.empty() &&
                                SameFileIdentity(foreign, QueryFileIdentity(cropPath)),
                                L"external replacement while away cannot inherit a crop Undo");
                            break;
                        }
                        if (!goTo(cropPath)) { check(false, L"return to cropped image"); break; }
                        UndoLastEdit();
                    }
                    check(ReadImageFileBytes(cropPath, recovered) && recovered == original,
                        returning ? L"returning to cropped image restores exact original bytes" :
                               L"immediate crop Undo restores exact original bytes");
                    check(isReady() && RasterReadyForViewport(currentImage_) &&
                        currentImage_->width == originalFrame->width && currentImage_->height == originalFrame->height &&
                        bitmap_->GetPixelSize().width == originalFrame->width &&
                        bitmap_->GetPixelSize().height == originalFrame->height,
                        returning ? L"returned crop Undo presents original raster and bitmap" :
                               L"immediate crop Undo never presents the tiny disk baseline");
                }
                settings_.overwriteOriginal = savedCropOverwrite;
                if (editWorkspaceRuntime_.Active() && !editWorkspaceRuntime_.SaveBusy()) LeaveEditWorkspaceNow();
                check(goTo(path), L"return to unchanged rotation fixture after crop Undo");
                DeleteFileW(cropPath.c_str());
                files_ = initialFiles;
                currentIndex_ = initialIndex;
            }
            const auto savedBinding = settings_.shortcutRotateRight;
            settings_.shortcutRotateRight = fasticc::MakeShortcutBinding('U', fasticc::kShortcutModifierCtrl);
            BYTE savedKeys[256]{};
            GetKeyboardState(savedKeys);
            BYTE rotationKeys[256]{};
            rotationKeys[VK_CONTROL] = rotationKeys['U'] = 0x80;
            SetKeyboardState(rotationKeys);
            SetFocus(hwnd_);
            SendMessageW(hwnd_, WM_KEYDOWN, 'U', 0);
            SetKeyboardState(savedKeys);
            const bool enteredQuickSession = waitFor([&] {
                return !editWorkspaceRuntime_.Active() &&
                    editWorkspaceRuntime_.Session().Active() &&
                    SamePath(editWorkspaceRuntime_.SourcePath(), path) &&
                    dirty_ &&
                    CurrentEditSessionState().crop.quarterTurns == 1 &&
                    !editWorkspaceRuntime_.RestoreRequestActive() &&
                    currentImage_ && currentImage_->width != source->width;
            }, 15000u);
            check(enteredQuickSession && SameFileIdentity(sourceIdentity, QueryFileIdentity(path)),
                L"configured browse rotation enters quick DocumentSession without immediately touching disk");

            // Held repeat must not queue a second rotation.
            SetKeyboardState(rotationKeys);
            SendMessageW(hwnd_, WM_KEYDOWN, 'U', static_cast<LPARAM>(std::uintptr_t{1} << 30u));
            SendMessageW(hwnd_, WM_KEYUP, 'U', 0);
            SetKeyboardState(savedKeys);
            settings_.shortcutRotateRight = savedBinding;
            check(CurrentEditSessionState().crop.quarterTurns == 1,
                L"held rotation key cannot enqueue a second session turn");

            // Quick DocumentSession supports in-memory Undo before any save.
            UndoLastEdit();
            check(editWorkspaceRuntime_.Session().Active() && !dirty_ &&
                CurrentEditSessionState().crop.quarterTurns == 0 &&
                SameFileIdentity(sourceIdentity, QueryFileIdentity(path)),
                L"UndoLastEdit reverts unsaved browse rotation inside quick DocumentSession");

            // Rotate again and exercise detached background overwrite of the real source.
            const bool savedOverwriteOriginal = settings_.overwriteOriginal;
            settings_.overwriteOriginal = true;
            RotateCurrent(true);
            check(dirty_ && CurrentEditSessionState().crop.quarterTurns == 1,
                L"re-rotating inside quick DocumentSession marks session dirty");
            const bool queuedSave = SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
            settings_.overwriteOriginal = savedOverwriteOriginal;
            check(queuedSave && recipeSave_.HasPending() &&
                recipeSave_.HasQueuedSource(path, LogicalCacheKey(path)),
                L"confirming quick DocumentSession queues background save");
            ResetEditSession();
            check(!dirty_ && !editWorkspaceRuntime_.Session().Active() && !editCommitCoordinator_.Active(),
                L"detaching quick DocumentSession on navigation clears workspace/commit busy state for next file");
            const bool detachedCommitted = waitFor([&] {
                DrainUndeliveredRecipeSaves(false);
                return !recipeSave_.HasPending() &&
                    !recipeSave_.HasQueuedSource(path, LogicalCacheKey(path)) &&
                    !SameFileIdentity(sourceIdentity, QueryFileIdentity(path));
            }, 15000u);
            const GUID& fixtureContainer = jpegFixture ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng;
            // Portrait and landscape Fit frames can have different decode
            // scales. Check the actual file and the displayed source geometry.
            const auto [sourceWidth, sourceHeight] = SourceDimensionsForImage(*source);
            check(detachedCommitted && waitFor(isReady, 15000u) &&
                VerifySavedImageFile(path, sourceHeight, sourceWidth, false, &fixtureContainer, wicFactory_, true) &&
                ResolveDisplayedOutputDimensions() == std::make_pair(sourceHeight, sourceWidth),
                L"detached background save publishes the rotated raster and preserves its format");

            // P1-7: same-target navigation while dirty in a single-image list returns before prompt.
            check(waitFor(isReady, 15000u), L"single-image view is ready before no-op navigate check");
            RotateCurrent(true);
            check(dirty_ && files_.size() == 1u, L"single-image rotation is dirty before no-op Navigate");
            const std::size_t beforeNoopIndex = currentIndex_;
            Navigate(1);
            NavigateTo(currentIndex_);
            check(currentIndex_ == beforeNoopIndex && dirty_,
                L"P1-7 same-target Navigate and NavigateTo return without prompt or state loss");
            ResetEditSession();

            // P1-1..P1-6: multi-step edit -> detached save fail while viewing B -> retry preserves S1 -> return to A restores full Undo/Redo -> stale S1 cannot affect S2.
            const std::filesystem::path parentDir = std::filesystem::path(path).parent_path();
            const auto extension = std::filesystem::path(path).extension().wstring();
            const std::wstring failPath = (parentDir / (L"detached_fail_a" + extension)).wstring();
            const std::wstring otherPath = (parentDir / (L"detached_other_b" + extension)).wstring();
            check(CopyFileW(path.c_str(), failPath.c_str(), FALSE) != FALSE &&
                CopyFileW(path.c_str(), otherPath.c_str(), FALSE) != FALSE,
                L"created sibling raster fixtures A and B for detached failure recovery");
            const auto savedFiles = files_;
            const std::size_t indexA = files_.size();
            files_.push_back(failPath);
            const std::size_t indexB = files_.size();
            files_.push_back(otherPath);
            NavigateTo(NavigationIndexForPath(failPath).value_or(indexA), true);
            const bool loadedA = waitFor([&] {
                return SamePath(CurrentSourcePath(), failPath) &&
                    !imageLoad_.IsForegroundActive() &&
                    currentImage_ && bitmap_ && currentImageMatchesSource_;
            }, 15000u);
            check(loadedA, L"navigated to fixture A cleanly");

            // Real browse rotation followed by real navigation. Declare each
            // response; never leave a native prompt open or remember a default.
            if (loadedA) {
                const auto before = QueryFileIdentity(failPath);
                const bool oldAutoSave = settings_.autoSaveEdits;
                const auto oldDefault = sessionUnsavedEditsDefault_;
                const auto oldPrompt = controlledUnsavedEditsPrompt_;
                settings_.autoSaveEdits = false;
                sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Ask;
                int choice = IDCANCEL;
                int promptCount = 0;
                controlledUnsavedEditsPrompt_ = [&](int& selected, BOOL& remember) -> HRESULT {
                    ++promptCount;
                    selected = choice;
                    remember = FALSE;
                    return S_OK;
                };
                RotateCurrent(true);
                const bool rotated = waitFor([&] {
                    return dirty_ && editWorkspaceRuntime_.Session().Active() &&
                        !editWorkspaceRuntime_.RestoreRequestActive() &&
                        CurrentEditSessionState().crop.quarterTurns == 1;
                }, 15000u);
                check(rotated, L"unsaved navigation fixture is rotated and dirty");
                if (rotated) {
                    const auto history = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
                    NavigateTo(indexB, true);
                    check(promptCount == 1 && SamePath(CurrentSourcePath(), failPath) &&
                        dirty_ && editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == history,
                        L"rotation then navigation Cancel keeps source and edit history");
                    choice = IDNO;
                    NavigateTo(indexB, true);
                    check(waitFor([&] { return SamePath(CurrentSourcePath(), otherPath) && isReady(); },
                            15000u) && promptCount == 2 && !dirty_ &&
                        SameFileIdentity(before, QueryFileIdentity(failPath)) && !recipeSave_.HasPending(),
                        L"rotation then navigation Discard loads neighbor without writing original");
                }
                controlledUnsavedEditsPrompt_ = oldPrompt;
                sessionUnsavedEditsDefault_ = oldDefault;
                settings_.autoSaveEdits = oldAutoSave;
                // On assertion failure the owned fixture must not contaminate
                // the following case or trigger another interactive dialog.
                if (dirty_) ResetEditSession();
                NavigateTo(NavigationIndexForPath(failPath).value_or(indexA), true);
                check(waitFor([&] { return SamePath(CurrentSourcePath(), failPath) && isReady() && !dirty_; },
                    15000u), L"unsaved navigation regression returns to clean fixture A");
            }

            const int savedQuickQuality = settings_.quickJpegQuality;
            const bool savedOverwritePref = settings_.overwriteOriginal;
            settings_.quickJpegQuality = 71;
            settings_.overwriteOriginal = true;
            RotateCurrent(true);
            check(waitFor([&] { return editWorkspaceRuntime_.Session().Active() && !editWorkspaceRuntime_.RestoreRequestActive(); }, 15000u),
                L"first quick rotation recorded in A Session");
            RotateCurrent(true);
            check(waitFor([&] { return !editWorkspaceRuntime_.RestoreRequestActive() && CurrentEditSessionState().crop.quarterTurns == 2; }, 15000u),
                L"second quick rotation recorded in A Session");
            InvertCurrentImage();
            check(waitFor([&] {
                return !editWorkspaceRuntime_.RestoreRequestActive() &&
                    CurrentEditSessionState().crop.quarterTurns == 2 &&
                    CurrentEditSessionState().color.invert &&
                    dirty_;
            }, 15000u), L"invert recorded as third step in A Session");
            const std::uint64_t aSessionRevision = editWorkspaceRuntime_.Session().Revision();

            // Hold worker admission and lock A against deletion/rename while keeping read access.
            std::unique_lock<fasticc::CancellableMutex> heavyHold(
                HeavyMutexForLane(fasticc::HeavyAdmissionLane::RecipeSave));
            HANDLE lockHandleA = CreateFileW(
                failPath.c_str(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            check(lockHandleA != INVALID_HANDLE_VALUE, L"locked fixture A against rename while allowing read");
            // P1-7: test the actual dirty-source navigation admission, not a
            // manually queued SaveCurrentEdits + ResetEditSession surrogate.
            const auto beforeNavigationNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
            NavigateTo(files_.size(), true);
            check(SamePath(CurrentSourcePath(), failPath) && dirty_ &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeNavigationNode,
                L"P1-7 invalid target preserves dirty source and history");

            const bool savedAutoSavePref = settings_.autoSaveEdits;
            settings_.autoSaveEdits = false;
            gControlledFileSafetyDialogCapture = true;
            NavigateTo(indexB, true);
            Navigate(1);
            gControlledFileSafetyDialogCapture = false;
            check(SamePath(CurrentSourcePath(), failPath) && dirty_ &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeNavigationNode &&
                !recipeSave_.HasPending(),
                L"P1-7 cancelling dirty-source navigation retains A with unchanged history");

            settings_.autoSaveEdits = true;
            NavigateTo(indexB, true);
            settings_.autoSaveEdits = savedAutoSavePref;
            const bool queuedFailA = recipeSave_.HasPending();
            const bool loadedB = waitFor([&] {
                return SamePath(CurrentSourcePath(), otherPath) &&
                    !imageLoad_.IsForegroundActive() &&
                    currentImage_ && bitmap_ && currentImageMatchesSource_;
            }, 15000u);
            check(queuedFailA && loadedB && !dirty_ && saveStatusWarning_.empty(),
                L"P1-7 real dirty A navigation queues save and loads B before A worker is released");

            // Exercise a real B mutation while the A worker is still blocked.
            RotateCurrent(true);
            const bool bEditedWhileAPending = editWorkspaceRuntime_.Session().Active() &&
                SamePath(editWorkspaceRuntime_.SourcePath(), otherPath) &&
                CurrentEditSessionState().crop.quarterTurns == 1 && dirty_ &&
                recipeSave_.HasPending();
            check(bEditedWhileAPending,
                L"P1-7 B stays editable during A's queued background commit");
            heavyHold.unlock();

            const bool failedWhileOnB = waitFor([&] {
                DrainUndeliveredRecipeSaves(false);
                return !recipeSave_.HasPending() && recipeSave_.FailedSaveCount() >= 1u;
            }, 15000u);
            check(failedWhileOnB &&
                SamePath(CurrentSourcePath(), otherPath) &&
                editWorkspaceRuntime_.Session().Active() &&
                CurrentEditSessionState().crop.quarterTurns == 1 &&
                dirty_ && saveStatusWarning_.empty(),
                L"P1-5 A save failure does not change B's active dirty Session");

            auto storedFailA = recipeSave_.FindFailedSave(failPath, LogicalCacheKey(failPath));
            check(storedFailA.has_value() &&
                storedFailA->hasSaveSettings &&
                storedFailA->saveSettings.quickJpegQuality == 71 &&
                storedFailA->saveSettings.overwriteOriginal &&
                storedFailA->sessionRevision == aSessionRevision &&
                storedFailA->editSessionSnapshot.IsValid() &&
                storedFailA->editSessionSnapshot.undo.size() >= 4u,
                L"P1-1/P1-3 failed snapshot freezes original settings, revision, and full history");

            // P1-2 & P1-3: mutate global settings S2, retry while lock still fails -> verify S1 preserved.
            settings_.quickJpegQuality = 94;
            settings_.overwriteOriginal = false;
            RetryFailedRecipeSaves();
            const bool retryFailedKeepingS1 = waitFor([&] {
                DrainUndeliveredRecipeSaves(false);
                return !recipeSave_.HasPending() && recipeSave_.FailedSaveCount() >= 1u;
            }, 15000u);
            auto afterRetryFail = recipeSave_.FindFailedSave(failPath, LogicalCacheKey(failPath));
            check(retryFailedKeepingS1 &&
                afterRetryFail.has_value() &&
                afterRetryFail->hasSaveSettings &&
                afterRetryFail->saveSettings.quickJpegQuality == 71 &&
                afterRetryFail->saveSettings.overwriteOriginal &&
                afterRetryFail->sessionRevision == aSessionRevision &&
                afterRetryFail->editSessionSnapshot.IsValid(),
                L"P1-2/P1-3 retry keeps frozen S1 settings and history when retry fails");

            if (lockHandleA != INVALID_HANDLE_VALUE) {
                CloseHandle(lockHandleA);
                lockHandleA = INVALID_HANDLE_VALUE;
            }

            // Discard the controlled B fixture edit before returning to A.
            // The A -> B transition above used the real save-confirm/navigation path.
            ResetEditSession();
            // P1-1: navigate back to A and verify full multi-step Undo/Redo restoration.
            NavigateTo(NavigationIndexForPath(failPath).value_or(indexA), true);
            const bool restoredOnReturn = waitFor([&] {
                return SamePath(CurrentSourcePath(), failPath) &&
                    !imageLoad_.IsForegroundActive() &&
                    editWorkspaceRuntime_.Session().Active() &&
                    dirty_;
            }, 15000u);
            check(restoredOnReturn &&
                recipeSave_.FailedSaveCount() == 0u &&
                CurrentEditSessionState().crop.quarterTurns == 2 &&
                CurrentEditSessionState().color.invert,
                L"P1-1 returning to A restores full active DocumentSession and retires failed snapshot");

            UndoLastEdit();
            check(dirty_ && CurrentEditSessionState().crop.quarterTurns == 2 &&
                !CurrentEditSessionState().color.invert,
                L"P1-1 Undo step 1 reverts invert while retaining 2 rotations");
            UndoLastEdit();
            check(dirty_ && CurrentEditSessionState().crop.quarterTurns == 1 &&
                !CurrentEditSessionState().color.invert,
                L"P1-1 Undo step 2 reverts second rotation to 1 quarter turn");
            UndoLastEdit();
            check(!dirty_ && CurrentEditSessionState().crop.quarterTurns == 0 &&
                !CurrentEditSessionState().color.invert,
                L"P1-1 Undo step 3 reverts first rotation cleanly");
            RedoLastEdit();
            check(dirty_ && CurrentEditSessionState().crop.quarterTurns == 1 &&
                !CurrentEditSessionState().color.invert,
                L"P1-1 Redo step 1 restores first rotation");
            RedoLastEdit();
            check(dirty_ && CurrentEditSessionState().crop.quarterTurns == 2 &&
                !CurrentEditSessionState().color.invert,
                L"P1-1 Redo step 2 restores second rotation");
            RedoLastEdit();
            check(dirty_ && CurrentEditSessionState().crop.quarterTurns == 2 &&
                CurrentEditSessionState().color.invert,
                L"P1-1 Redo step 3 restores invert");

            // P1-6: stale same-path session S1 completion cannot mutate active session S2.
            settings_.overwriteOriginal = false;
            std::unique_lock<fasticc::CancellableMutex> staleHold(
                HeavyMutexForLane(fasticc::HeavyAdmissionLane::RecipeSave));
            const bool queuedS1 = SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
            check(queuedS1 && recipeSave_.HasPending(), L"P1-6 queued S1 copy save while held");
            ResetEditSession();
            const bool createdS2 = EnsureQuickRasterEditSession();
            if (createdS2) {
                editWorkspaceRuntime_.Session().State().crop.quarterTurns = 1;
                editWorkspaceRuntime_.Session().Checkpoint(L"S2旋转");
                dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            }
            check(createdS2 &&
                editWorkspaceRuntime_.Session().Active() && dirty_ &&
                CurrentEditSessionState().crop.quarterTurns == 1,
                L"P1-6 created distinct active session S2 on same source path");
            staleHold.unlock();
            const bool staleDelivered = waitFor([&] {
                DrainUndeliveredRecipeSaves(false);
                return !recipeSave_.HasPending();
            }, 15000u);
            check(staleDelivered &&
                editWorkspaceRuntime_.Session().Active() &&
                dirty_ &&
                CurrentEditSessionState().crop.quarterTurns == 1 &&
                !editWorkspaceRuntime_.Session().State().color.invert,
                L"P1-6 stale S1 completion does not mark S2 clean or overwrite S2 state");

            std::unique_lock<fasticc::CancellableMutex> explicitSaveHold(
                HeavyMutexForLane(fasticc::HeavyAdmissionLane::RecipeSave));
            const bool queuedExplicitSave = SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
            settings_.autoSaveEdits = false;
            gControlledFileSafetyDialogCapture = true;
            const std::size_t liveIndexB = NavigationIndexForPath(otherPath).value_or(indexB);
            NavigateTo(liveIndexB, true);
            gControlledFileSafetyDialogCapture = false;
            settings_.autoSaveEdits = savedAutoSavePref;
            check(queuedExplicitSave && waitFor([&] {
                return SamePath(CurrentSourcePath(), otherPath) &&
                    currentImageMatchesSource_ && recipeSave_.PendingCount() == 1u;
            }, 15000u), L"an explicit browse save permits navigation without a second save prompt or request");
            explicitSaveHold.unlock();
            check(waitFor([&] {
                DrainUndeliveredRecipeSaves(false);
                return !recipeSave_.HasPending();
            }, 15000u), L"the detached explicit save settles after the target is displayed");

            NavigateTo(NavigationIndexForPath(failPath).value_or(indexA), true);
            if (waitFor([&] { return SamePath(CurrentSourcePath(), failPath) && isReady(); }, 15000u)) {
                const auto [originalWidth, originalHeight] = ResolveDisplayedOutputDimensions();
                settings_.overwriteOriginal = true;
                for (int turn = 1; turn <= 2; ++turn) {
                    const auto before = QueryFileIdentity(failPath);
                    RotateCurrent(true);
                    const bool queued = SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
                    const bool ready = queued && waitFor([&] {
                        DrainUndeliveredRecipeSaves(false);
                        return !recipeSave_.HasPending() && isReady() &&
                            !SameFileIdentity(before, QueryFileIdentity(failPath));
                    }, 15000u);
                    const auto expected = turn == 1 ? std::make_pair(originalHeight, originalWidth) :
                        std::make_pair(originalWidth, originalHeight);
                    check(ready && !editWorkspaceRuntime_.Session().Active() && !dirty_ &&
                        ResolveDisplayedOutputDimensions() == expected &&
                        VerifySavedImageFile(failPath, expected.first, expected.second, false, &fixtureContainer, wicFactory_, true),
                        L"successive attached overwrites rotate from the last committed disk version");
                    if (!ready) break;
                }

                if (isReady() && !dirty_) {
                    settings_.overwriteOriginal = false;
                    controlledRestoreSaveResult_.reset();
                    controlledRestoreCaptureSave_ = true;
                    RotateCurrent(true);
                    const bool queuedCopy = SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
                    const bool capturedCopy = queuedCopy && waitFor([&] {
                        return controlledRestoreSaveResult_ != nullptr;
                    }, 15000u);
                    controlledRestoreCaptureSave_ = false;
                    auto completion = std::move(controlledRestoreSaveResult_);
                    const bool changedCopy = capturedCopy && completion->diskSaved &&
                        !SamePath(completion->outputPath, failPath) &&
                        CopyFileW(otherPath.c_str(), completion->outputPath.c_str(), FALSE) &&
                        !SameFileIdentity(completion->committedIdentity,
                            QueryFileIdentity(completion->outputPath));
                    HandleRecipeSaveReady(completion.release());
                    check(changedCopy && dirty_ && editWorkspaceRuntime_.Session().Active() &&
                        !editWorkspaceRuntime_.SaveBusy() && !editCommitCoordinator_.Active(),
                        L"a changed save output releases the exact Session's busy state and retains its edits");
                }
            } else {
                check(false, L"A is ready for successive attached overwrite regression");
            }

            ResetEditSession();
            settings_.quickJpegQuality = savedQuickQuality;
            settings_.overwriteOriginal = savedOverwritePref;
            files_ = savedFiles;
            if (currentIndex_ >= files_.size()) currentIndex_ = 0u;
            LoadCurrent();
            waitFor(isReady, 15000u);
        }
        {
            // Production regression: Save Copy multi-format encoding (JPEG/PNG/GIF/TIFF/BMP),
            // non-alpha default-to-JPG setting, Edit Mode default format, and CMYK preservation
            // on overwrite + CMYK/RGB choice on copy.
            const std::filesystem::path fmtRoot =
                std::filesystem::path(CurrentSourcePath()).parent_path() /
                (L"save_copy_fmt_check_" + CreateUniqueTempToken());
            std::error_code dirErr;
            std::filesystem::create_directories(fmtRoot, dirErr);
            const bool dirReady = !dirErr && std::filesystem::exists(fmtRoot, dirErr);
            check(dirReady, L"save copy format/CMYK test creates isolated scratch directory");
            if (dirReady) {
                auto makeSample = [](bool withAlpha, BYTE r, BYTE g, BYTE b) {
                    auto img = std::make_shared<DecodedImage>();
                    img->width = 32u;
                    img->height = 24u;
                    img->sourceWidth = 32u;
                    img->sourceHeight = 24u;
                    img->srgbPixels.resize(32u * 24u * 4u, 255u);
                    for (UINT y = 0u; y < 24u; ++y) {
                        for (UINT x = 0u; x < 32u; ++x) {
                            const std::size_t off = (static_cast<std::size_t>(y) * 32u + x) * 4u;
                            const bool transparent = withAlpha && x < 10u && y < 10u;
                            const BYTE a = transparent ? 0u : 255u;
                            img->srgbPixels[off + 0u] = transparent ? 0u : b;
                            img->srgbPixels[off + 1u] = transparent ? 0u : g;
                            img->srgbPixels[off + 2u] = transparent ? 0u : r;
                            img->srgbPixels[off + 3u] = a;
                        }
                    }
                    return img;
                };
                const auto opaqueImg = makeSample(false, 200u, 90u, 45u);
                const auto alphaImg = makeSample(true, 40u, 170u, 210u);

                // 1) All 5 mainstream formats encode and verify cleanly (both opaque & alpha inputs).
                for (const auto& info : fasticc::kSaveCopyFormats) {
                    GUID container{};
                    const bool mapped = ResolveSaveFormatContainer(info.format, container);
                    const std::wstring outOpaque = (fmtRoot / (std::wstring(L"opaque") + info.extension)).wstring();
                    const std::wstring outAlpha = (fmtRoot / (std::wstring(L"alpha") + info.extension)).wstring();
                    std::wstring err1, err2;
                    const bool ok1 = mapped && SaveImageToChosenPath(*opaqueImg, outOpaque, container, {}, &err1, wicFactory_);
                    const bool ok2 = mapped && SaveImageToChosenPath(*alphaImg, outAlpha, container, {}, &err2, wicFactory_);
                    check(ok1 && ok2, L"production SaveImageToChosenPath encodes and verifies JPEG/PNG/GIF/TIFF/BMP");
                }

                // 2) CMYK overwrite preserves CMYK + ICC; CMYK copy supports both CMYK (JPEG/TIFF) and RGB (JPEG/PNG/GIF).
                if (const auto* defaultCmyk = SafeDefaultCmykProfile()) {
                    BatchNativeColorInput cmykSourceNative{};
                    const HRESULT toCmykHr = ConvertRenderedSrgbToNativeColorInput(
                        wicFactory_, *opaqueImg, BatchNativeColorModel::Cmyk, *defaultCmyk, {}, cmykSourceNative);
                    const std::wstring cmykJpg = (fmtRoot / L"print_cmyk.jpg").wstring();
                    FileIdentityRecord cmykId{};
                    const HRESULT writeCmykHr = SUCCEEDED(toCmykHr)
                        ? EncodeImageToFile(cmykJpg, GUID_ContainerFormatJpeg, *opaqueImg, 95, {},
                            wicFactory_, false, 0u, &cmykId, &cmykSourceNative)
                        : toCmykHr;
                    BatchNativeColorModel probedModel = BatchNativeColorModel::Unsupported;
                    std::vector<BYTE> probedIcc;
                    const bool probed = SUCCEEDED(writeCmykHr) &&
                        ReadSourceColorProfileForSave(wicFactory_, cmykJpg, probedModel, probedIcc);
                    check(probed && probedModel == BatchNativeColorModel::Cmyk && !probedIcc.empty(),
                        L"CMYK fixture encodes and probes back as CMYK with ICC profile");

                    if (probed) {
                        auto editedOpaque = makeSample(false, 80u, 160u, 220u);
                        editedOpaque->sourceCmyk = true;
                        const FileIdentityRecord beforeOverwrite = QueryFileIdentity(cmykJpg);
                        std::wstring overwriteErr;
                        FileIdentityRecord afterOverwrite{};
                        const bool overwritten = SaveImageOverPath(
                            *editedOpaque, cmykJpg, false, &overwriteErr, wicFactory_,
                            &settings_, {}, &beforeOverwrite, {}, &afterOverwrite);
                        BatchNativeColorModel afterModel = BatchNativeColorModel::Unsupported;
                        std::vector<BYTE> afterIcc;
                        const bool afterProbed = overwritten &&
                            ReadSourceColorProfileForSave(wicFactory_, cmykJpg, afterModel, afterIcc);
                        check(afterProbed && afterModel == BatchNativeColorModel::Cmyk && afterIcc == probedIcc,
                            L"SaveImageOverPath preserves CMYK color space and embedded CMYK ICC profile on overwrite");

                        // Save Copy as CMYK TIFF preserves CMYK + ICC.
                        BatchNativeColorInput cmykCopyNative{};
                        const HRESULT copyCmykHr = ConvertRenderedSrgbToNativeColorInput(
                            wicFactory_, *editedOpaque, BatchNativeColorModel::Cmyk, afterIcc, {}, cmykCopyNative);
                        const std::wstring cmykTiffCopy = (fmtRoot / L"print_cmyk_copy.tiff").wstring();
                        std::wstring tiffErr;
                        const bool savedCmykTiff = SUCCEEDED(copyCmykHr) && SaveImageToChosenPath(
                            *editedOpaque, cmykTiffCopy, GUID_ContainerFormatTiff, cmykJpg, &tiffErr,
                            wicFactory_, &settings_, {}, nullptr, 95, false, 0u, {}, nullptr, &cmykCopyNative);
                        BatchNativeColorModel tiffModel = BatchNativeColorModel::Unsupported;
                        std::vector<BYTE> tiffIcc;
                        check(savedCmykTiff &&
                            ReadSourceColorProfileForSave(wicFactory_, cmykTiffCopy, tiffModel, tiffIcc) &&
                            tiffModel == BatchNativeColorModel::Cmyk && tiffIcc == afterIcc,
                            L"Save Copy with CMYK color space writes verified CMYK TIFF with ICC profile");

                        // Save Copy as RGB JPEG from CMYK source writes normalized sRGB without CMYK ICC leak.
                        const std::wstring rgbJpgCopy = (fmtRoot / L"print_rgb_copy.jpg").wstring();
                        std::wstring rgbErr;
                        const bool savedRgbJpg = SaveImageToChosenPath(
                            *editedOpaque, rgbJpgCopy, GUID_ContainerFormatJpeg, cmykJpg, &rgbErr,
                            wicFactory_, &settings_, {}, nullptr, 92, false, 0u, {}, nullptr, nullptr);
                        BatchNativeColorModel rgbModel = BatchNativeColorModel::Unsupported;
                        std::vector<BYTE> rgbIcc;
                        check(savedRgbJpg &&
                            ReadSourceColorProfileForSave(wicFactory_, rgbJpgCopy, rgbModel, rgbIcc) &&
                            rgbModel == BatchNativeColorModel::Rgb &&
                            (rgbIcc.empty() || BatchColorModelForIcc(rgbIcc) == BatchNativeColorModel::Rgb),
                            L"Save Copy with RGB color space from CMYK source outputs verified RGB without CMYK ICC");
                    }
                }

                // 3) PromptSaveCopyOptions honors saveOpaqueAsJpeg and persists setAsEditDefaultFormat.
                const bool savedOpaqueJpegPref = settings_.saveOpaqueAsJpeg;
                const int savedEditDefaultFmt = settings_.editDefaultSaveFormat;
                const auto savedPromptHook = controlledSaveCopyOptionsPrompt_;
                settings_.saveOpaqueAsJpeg = false;
                settings_.editDefaultSaveFormat = fasticc::kEditDefaultSaveFormatAuto;
                const std::wstring opaquePngPath = (fmtRoot / L"opaque.png").wstring();
                fasticc::SaveCopyDialogInput observedInput{};
                controlledSaveCopyOptionsPrompt_ = [&](const fasticc::SaveCopyDialogInput& in,
                                                       fasticc::SaveCopyDialogResult& out) {
                    observedInput = in;
                    out.accepted = true;
                    out.format = fasticc::SaveFormat::Tiff;
                    out.colorSpace = fasticc::SaveCopyColorSpace::Rgb;
                    out.jpegQuality = 88;
                    out.setAsEditDefaultFormat = true;
                    out.customBaseName = L"custom_copy_name";
                    return true;
                };
                fasticc::SaveCopyOptions chosen{};
                const bool prompted = PromptSaveCopyOptions(opaquePngPath, false, chosen);
                check(prompted && observedInput.initialFormat == fasticc::SaveFormat::Png &&
                    chosen.explicitChoice && chosen.format == fasticc::SaveFormat::Tiff &&
                    chosen.customBaseName == L"custom_copy_name" &&
                    settings_.editDefaultSaveFormat == fasticc::PreferenceFromSaveFormat(fasticc::SaveFormat::Tiff),
                    L"PromptSaveCopyOptions honors unchecked saveOpaqueAsJpeg, customBaseName, and updates editDefaultSaveFormat");

                // 4) BuildUniquePathForBaseName preserves source & existing files cleanly.
                const std::wstring customTarget1 = BuildUniquePathForBaseName(
                    fmtRoot.wstring(), L"custom_copy_name", L".jpg", opaquePngPath);
                check(std::filesystem::path(customTarget1).filename().wstring() == L"custom_copy_name.jpg",
                    L"BuildUniquePathForBaseName uses requested stem when unused");
                {
                    std::ofstream occupy(std::filesystem::path(customTarget1), std::ios::binary);
                    occupy << "x";
                }
                const std::wstring customTarget2 = BuildUniquePathForBaseName(
                    fmtRoot.wstring(), L"custom_copy_name", L".jpg", opaquePngPath);
                check(std::filesystem::path(customTarget2).filename().wstring() == L"custom_copy_name_2.jpg",
                    L"BuildUniquePathForBaseName appends _2 when destination already exists");
                {
                    std::ofstream occupySrc(std::filesystem::path(opaquePngPath), std::ios::binary);
                    occupySrc << "src";
                }
                const std::wstring protectedTarget = BuildUniquePathForBaseName(
                    fmtRoot.wstring(), L"opaque", L".png", opaquePngPath);
                check(!SamePath(protectedTarget, opaquePngPath) &&
                    std::filesystem::path(protectedTarget).filename().wstring() == L"opaque_2.png",
                    L"BuildUniquePathForBaseName never collides with protected source path");
                controlledSaveCopyOptionsPrompt_ = savedPromptHook;
                settings_.saveOpaqueAsJpeg = savedOpaqueJpegPref;
                settings_.editDefaultSaveFormat = savedEditDefaultFmt;

                // 5) Format badge naming (U+00B7) + RGB -> CMYK conversion + Undo/Redo + overwrite save.
                check(FormatBadgeLabelWithColorMode(L"JPG", false) == L"JPG \u00B7 RGB" &&
                    FormatBadgeLabelWithColorMode(L"JPG", true) == L"JPG \u00B7 CMYK" &&
                    FormatBadgeLabelWithColorMode(L"TIFF", false) == L"TIFF \u00B7 RGB" &&
                    FormatBadgeLabelWithColorMode(L"TIFF", true) == L"TIFF \u00B7 CMYK" &&
                    FormatBadgeLabelWithColorMode(L"JPG", false).find(L'.') == std::wstring::npos,
                    L"FormatBadgeLabelWithColorMode formats RGB/CMYK with centered U+00B7 middle dot");

                if (SafeDefaultCmykProfile() != nullptr) {
                    const auto savedFiles2 = files_;
                    const auto savedIndex2 = currentIndex_;
                    const bool savedOverwrite2 = settings_.overwriteOriginal;
                    const std::wstring rgbJpgPath = (fmtRoot / L"opaque.jpg").wstring();
                    ResetEditSession();
                    files_ = {rgbJpgPath};
                    currentIndex_ = 0u;
                    LoadCurrent();
                    const bool rgbLoaded = waitFor([&] {
                        return currentImage_ && bitmap_ && currentImageMatchesSource_ &&
                            !imageLoad_.IsForegroundActive() && SamePath(CurrentSourcePath(), rgbJpgPath);
                    }, 15000u);
                    check(rgbLoaded && !CurrentImageEffectiveCmyk() && CanToggleImageColorModeFromBadge() &&
                        CanSwitchImageFormatBadge(),
                        L"loaded RGB JPG exposes RGB<->CMYK toggle on its format badge");
                    if (rgbLoaded) {
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        UpdateWindow(hwnd_);
                        check(lastMetadataHudFormat_ == L"JPG \u00B7 RGB",
                            L"RGB JPG draws JPG · RGB badge label");
                        ToggleCurrentImageColorMode();
                        const bool previewReady = waitFor([&] {
                            return !editWorkspaceRuntime_.RestoreRequestActive() &&
                                currentImage_ && currentImage_->sourceCmyk;
                        }, 15000u);
                        check(previewReady && CurrentImageEffectiveCmyk() && dirty_ &&
                            CanToggleImageColorModeFromBadge() && CanSwitchImageFormatBadge() &&
                            CurrentUnsavedEditsPromptSummary() == L"图片已转换为 CMYK，尚未保存。",
                            L"ToggleCurrentImageColorMode updates pixels, effective CMYK state, dirty, and prompt summary");
                        InvalidateRect(hwnd_, nullptr, FALSE);
                        UpdateWindow(hwnd_);
                        check(lastMetadataHudFormat_ == L"JPG \u00B7 CMYK",
                            L"converted JPG draws JPG · CMYK badge label");
                        ToggleCurrentImageColorMode();
                        const bool toggledBackReady = waitFor([&] {
                            return !editWorkspaceRuntime_.RestoreRequestActive() &&
                                currentImage_ && !currentImage_->sourceCmyk;
                        }, 15000u);
                        check(toggledBackReady && !CurrentImageEffectiveCmyk() && !dirty_,
                            L"clicking badge again toggles back to clean RGB");
                        ToggleCurrentImageColorMode();
                        waitFor([&] {
                            return !editWorkspaceRuntime_.RestoreRequestActive() &&
                                currentImage_ && currentImage_->sourceCmyk;
                        }, 15000u);
                        UndoEditSessionState();
                        const bool undoneReady = waitFor([&] {
                            return !editWorkspaceRuntime_.RestoreRequestActive() &&
                                currentImage_ && !currentImage_->sourceCmyk;
                        }, 15000u);
                        check(undoneReady && !CurrentImageEffectiveCmyk() && !dirty_,
                            L"Undo reverts CMYK conversion back to clean RGB");
                        RedoEditSessionState();
                        const bool redoneReady = waitFor([&] {
                            return !editWorkspaceRuntime_.RestoreRequestActive() &&
                                currentImage_ && currentImage_->sourceCmyk;
                        }, 15000u);
                        check(redoneReady && CurrentImageEffectiveCmyk() && dirty_,
                            L"Redo reapplies CMYK conversion and dirty state");
                        settings_.overwriteOriginal = true;
                        const bool saveQueued = SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
                        const bool savedDone = saveQueued && waitFor([&] {
                            return !dirty_ && recipeSave_.PendingCount() == 0u;
                        }, 15000u);
                        BatchNativeColorModel savedModel = BatchNativeColorModel::Unsupported;
                        std::vector<BYTE> savedIcc;
                        const bool probedCmyk = savedDone &&
                            ReadSourceColorProfileForSave(wicFactory_, rgbJpgPath, savedModel, savedIcc);
                        check(probedCmyk && savedModel == BatchNativeColorModel::Cmyk && !savedIcc.empty(),
                            L"saving CMYK-converted RGB JPG encodes real CMYK + ICC profile and clears dirty");

                        if (probedCmyk) {
                            ResetEditSession();
                            LoadCurrent();
                            const bool reloadedCmyk = waitFor([&] {
                                return currentImage_ && bitmap_ && currentImageMatchesSource_ &&
                                    !imageLoad_.IsForegroundActive() && SamePath(CurrentSourcePath(), rgbJpgPath);
                            }, 15000u);
                            if (reloadedCmyk) {
                                InvalidateRect(hwnd_, nullptr, FALSE);
                                UpdateWindow(hwnd_);
                            }
                            check(reloadedCmyk && CurrentImageEffectiveCmyk() &&
                                lastMetadataHudFormat_ == L"JPG \u00B7 CMYK" &&
                                !CanSwitchCmykProof() && !CanToggleImageColorModeFromBadge() &&
                                !CanSwitchImageFormatBadge(),
                                L"originally-CMYK image displays read-only JPG · CMYK badge without proof/toggle switch");
                        }

                        const auto whiteImg = makeSample(false, 255u, 255u, 255u);
                        const std::wstring whiteRgbPath = (fmtRoot / L"white_rgb.jpg").wstring();
                        std::wstring whiteErr;
                        const bool whiteSaved = SaveImageToChosenPath(
                            *whiteImg, whiteRgbPath, GUID_ContainerFormatJpeg, {}, &whiteErr, wicFactory_);
                        if (whiteSaved) {
                            ResetEditSession();
                            files_ = {whiteRgbPath};
                            currentIndex_ = 0u;
                            LoadCurrent();
                            const bool whiteLoaded = waitFor([&] {
                                return currentImage_ && bitmap_ && currentImageMatchesSource_ &&
                                    !imageLoad_.IsForegroundActive() && SamePath(CurrentSourcePath(), whiteRgbPath);
                            }, 15000u);
                            if (whiteLoaded) {
                                ToggleCurrentImageColorMode();
                                const bool whiteCmykReady = waitFor([&] {
                                    return !editWorkspaceRuntime_.RestoreRequestActive() &&
                                        currentImage_ && currentImage_->sourceCmyk &&
                                        currentImage_->srgbPixels.size() >= 4u;
                                }, 15000u);
                                bool neutralWhite = false;
                                if (whiteCmykReady) {
                                    const std::size_t cx = currentImage_->width / 2u;
                                    const std::size_t cy = currentImage_->height / 2u;
                                    const std::size_t off = (cy * currentImage_->width + cx) * 4u;
                                    if (off + 3u < currentImage_->srgbPixels.size()) {
                                        const int b = currentImage_->srgbPixels[off + 0u];
                                        const int g = currentImage_->srgbPixels[off + 1u];
                                        const int r = currentImage_->srgbPixels[off + 2u];
                                        neutralWhite = (r >= 240 && g >= 240 && b >= 240 && std::abs(r - b) <= 12);
                                    }
                                }
                                check(whiteCmykReady && neutralWhite,
                                    L"RGB->CMYK badge preview uses standard screen-adapted ICC transform without D50 yellowing");
                            }
                        }
                    }
                    ResetEditSession();
                    settings_.overwriteOriginal = savedOverwrite2;
                    files_ = savedFiles2;
                    currentIndex_ = savedIndex2 < files_.size() ? savedIndex2 : 0u;
                    LoadCurrent();
                    waitFor([&] {
                        return currentImage_ && bitmap_ && currentImageMatchesSource_ &&
                            !imageLoad_.IsForegroundActive();
                    }, 15000u);
                }
                std::filesystem::remove_all(fmtRoot, dirErr);
            }
        }
        fasticc::AppendDiagnosticLog(L"SESSION_ROTATION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }
