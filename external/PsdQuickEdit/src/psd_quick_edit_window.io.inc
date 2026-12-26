bool ConfirmPsdOutputTarget(const std::filesystem::path& target,
    fasticc::FileIdentityRecord& expected) {
    expected = fasticc::QueryFileIdentity(target.wstring(), false);
    const DWORD attributes = GetFileAttributesW(target.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            expected = {};
            return true;
        }
        PsdSaveMessageBox(g_hwnd, L"无法确认导出目标状态。", L"PSD 编辑", MB_OK | MB_ICONERROR);
        return false;
    }
    if (!expected.valid || !expected.hasStableFileId) {
        PsdSaveMessageBox(g_hwnd, L"无法确认覆盖目标身份。", L"PSD 编辑", MB_OK | MB_ICONERROR);
        return false;
    }
    const auto currentSource = fasticc::QueryFileIdentity(g_openPath, false);
    if (currentSource.valid && currentSource.hasStableFileId &&
        currentSource.volumeSerialNumber == expected.volumeSerialNumber && currentSource.fileIndex == expected.fileIndex) {
        PsdSaveMessageBox(g_hwnd, L"导出或另存副本不能覆盖源文件及其物理别名，请使用保存原文档。", L"PSD 编辑", MB_OK | MB_ICONWARNING);
        return false;
    }
    const auto message = L"确定覆盖以下最终目标吗？\n\n" + target.wstring();
    return PsdSaveMessageBox(g_hwnd, message.c_str(), L"确认覆盖", MB_YESNO | MB_ICONWARNING) == IDYES;
}

void ExportImageModulePreview() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    StoreCurrentLayerEdits();
    StoreCurrentImageEdits();
    const auto session = g_sessionGeneration;
    const auto document = g_documentGeneration;
    const auto revision = g_currentRevision;
    const auto preview = g_previewGeneration.load(std::memory_order_relaxed);
    const auto stillCurrent = [&] {
        return PsdCanMutate() && session == g_sessionGeneration &&
            document == g_documentGeneration && revision == g_currentRevision &&
            preview == g_previewGeneration.load(std::memory_order_relaxed);
    };
    bool any = g_doc->hasVisibilityEdit();
    bool complex = false;
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (li.dirty) {
            any = true;
            break;
        }
    }
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        const auto& ii = g_doc->imageInfo(i);
        if (!ii.dirty) continue;
        any = true;
        if (ii.hasLayerEffects || ii.hasPixelMask || ii.hasVectorMask || ii.blendMode != "norm" ||
            ii.opacity != 255 || ii.clipping != 0) complex = true;
    }
    if (!any) {
        PsdSaveMessageBox(g_hwnd, L"当前没有文字修改或图像替换需要渲染导出。", L"渲染导出", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (complex) {
        const int result = PsdSaveMessageBox(g_hwnd,
            L"当前修改图层包含 Photoshop 图层效果/蒙版/混合属性。\n\n"
            L"导出功能会输出“当前预览渲染”，不会复刻 Photoshop 的完整 FX renderer。\n"
            L"PSD 另存本身仍会保留这些图层数据。\n\n继续导出预览图吗？",
            L"预览渲染说明", MB_YESNO | MB_ICONWARNING);
        if (result != IDYES) return;
    }
    if (!stillCurrent()) return;

    std::string note;
    std::optional<psdtext::RgbRaster> exportRaster;
    {
        auto exportSnapshot = SnapshotPsdDocument();
        if (exportSnapshot) {
            qiewer::psdedit::ViewportResources exportResources;
            ITextDocument::ViewportPreparation exportViewport{
                exportResources, [] { return false; }, [](const auto&) {}, {}, std::nullopt, true};
            std::string renderNote;
            if (exportSnapshot->hasVisualTextEdit()) {
                (void)exportSnapshot->editedTextPreview(0, renderNote, nullptr, &exportViewport);
            } else {
                exportSnapshot->prepareViewport(exportViewport);
            }
            if (exportViewport.scene) {
                exportRaster = qiewer::psdedit::RenderViewportSceneFullResolution(
                    exportViewport.scene, renderNote, true, false);
            }
        }
    }
    if (!exportRaster) {
        auto full = NativeImagePreviewBase(note);
        if (!full) {
            PsdSaveMessageBox(g_hwnd,
                (L"无法生成包含当前文字修改的 PSD 复合预览：\n" + Utf8ToWide(note)).c_str(),
                L"渲染导出", MB_OK | MB_ICONERROR);
            return;
        }
        if (!CompositeImageEditsInto(*full)) {
            PsdSaveMessageBox(g_hwnd,
                (L"无法安全合成导出画面：\n" + g_imageStackApproxNote).c_str(),
                L"渲染导出", MB_OK | MB_ICONERROR);
            return;
        }
        exportRaster = std::move(full);
    }
    auto& full = exportRaster;

    std::filesystem::path src(g_openPath);
    std::filesystem::path exportPath;
    unsigned int exportFilterIndex = 0u;
    const bool controlledExport = ReadControlledRenderExportTarget(
        exportPath, exportFilterIndex);
    if (controlledExport) {
        // The controlled sequence supplies a project-local destination while
        // still entering this production export button and publishing through
        // the same staged output path. An empty path means the controlled
        // configuration was rejected or the test intentionally cancelled.
        if (exportPath.empty()) return;
        exportPath = qiewer::psdedit::detail::NormalizePreviewExportPath(
            exportPath, exportFilterIndex);
    } else {
        std::wstring initial = (src.parent_path() / (src.stem().wstring() + L"_render.png")).wstring();
        wchar_t fileBuf[32768]{};
        wcsncpy_s(fileBuf, initial.c_str(), _TRUNCATE);
        const wchar_t* filter =
            L"PNG 图像 (*.png)\0*.png\0"
            L"JPEG 图像 (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0"
            L"TIFF 图像 (*.tif;*.tiff)\0*.tif;*.tiff\0\0";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_EXPLORER;
        ofn.lpstrDefExt = L"png";
        if (!GetSaveFileNameW(&ofn)) return;
        exportFilterIndex = ofn.nFilterIndex;
        exportPath = qiewer::psdedit::detail::NormalizePreviewExportPath(
            fileBuf, exportFilterIndex);
    }
    fasticc::FileIdentityRecord targetIdentity{};
    if (!stillCurrent() || !ConfirmPsdOutputTarget(exportPath, targetIdentity) || !stillCurrent()) return;
    try {
        qiewer::psdedit::detail::PsdOutputStage stage(exportPath);
        if (full->alpha.size() == static_cast<size_t>(full->width) * full->height) {
            SaveRgbaImageWic(stage.Path(), full->rgb, full->alpha, full->width, full->height);
        } else {
            SaveRgbImageWic(stage.Path(), full->rgb, full->width, full->height);
        }
        const auto commit = stage.Publish(exportPath, targetIdentity.valid ? &targetIdentity : nullptr);
        if (!commit.committed) throw std::runtime_error(WideToUtf8(commit.error));
        if (controlledExport) {
            const auto rendered = LoadReplacementImageWic(exportPath);
            if (rendered.width != full->width || rendered.height != full->height ||
                rendered.rgba.empty()) {
                throw std::runtime_error("Controlled PSD render export did not reopen as a complete image.");
            }
            std::error_code sizeError;
            const auto bytes = std::filesystem::file_size(exportPath, sizeError);
            if (sizeError || bytes == 0u) {
                throw std::runtime_error("Controlled PSD render export has no published bytes.");
            }
            fasticc::AppendDiagnosticLog(
                L"PSD_CONTROLLED_RENDER_EXPORT",
                L"path=" + exportPath.wstring() + L" width=" +
                    std::to_wstring(rendered.width) + L" height=" +
                    std::to_wstring(rendered.height) + L" bytes=" +
                    std::to_wstring(bytes));
        }
        SetPsdOperationStatus(L"渲染导出完成：" + exportPath.wstring());
    } catch (const std::exception& e) {
        PsdSaveMessageBox(g_hwnd, (L"导出失败：\n" + Utf8ToWide(e.what())).c_str(),
            L"渲染导出", MB_OK | MB_ICONERROR);
    }
}

void StoreCurrentImageEdits() {
    if (!PsdCanMutate() || g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const std::wstring name = GetWindowTextString(g_imageNameEdit);
    if (name != ii.editedName) {
        ii.editedName = name;
        ii.nameChanged = ii.editedName != ii.originalName;
    }
    const int mode = static_cast<int>(SendMessageW(g_imageFitCombo, CB_GETCURSEL, 0, 0));
    if (mode >= 0 && mode <= static_cast<int>(ImageFitMode::Center)) ii.fitMode = static_cast<ImageFitMode>(mode);
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty() && ii.sourceImage) {
        PropagateSharedSmartObjectEditState(
            static_cast<size_t>(g_selectedImageLayer), false);
    }
}

std::wstring SanitizePsdExportFileStem(std::wstring value) {
    for (auto& c : value) {
        if (c < 32 || c == L'<' || c == L'>' || c == L':' || c == L'"' ||
            c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*') {
            c = L'_';
        }
    }
    while (!value.empty() && (value.back() == L'.' || value.back() == L' ')) {
        value.pop_back();
    }
    if (value.empty()) value = L"layer";
    if (value.size() > 80) value.resize(80);
    return value;
}

void ExportSelectedImageLayerBitmap() {
    if (!g_doc || g_closing || !PsdCanMutate()) return;
    if (g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        PsdSaveMessageBox(g_hwnd, L"请先选择一个像素图层或智能对象。", L"导出图片", MB_OK | MB_ICONINFORMATION);
        return;
    }
    FinishPsdImageInteraction();
    StoreCurrentImageEdits();
    const int selectedIdx = g_selectedImageLayer;
    if (selectedIdx < 0 || static_cast<size_t>(selectedIdx) >= g_doc->imageLayerCount()) return;
    const auto session = g_sessionGeneration;
    const auto document = g_documentGeneration;
    const auto revision = g_currentRevision;
    const auto stillCurrent = [&] {
        return g_doc && !g_closing && PsdCanMutate() &&
            session == g_sessionGeneration &&
            document == g_documentGeneration &&
            revision == g_currentRevision &&
            selectedIdx == g_selectedImageLayer;
    };

    const size_t idx = static_cast<size_t>(selectedIdx);
    const auto& ii = g_doc->imageInfo(idx);
    if (ii.curvesAdjustment) {
        PsdSaveMessageBox(g_hwnd, L"当前调整层不支持直接导出为图片。", L"导出图片", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (ii.emptyLayer && !ii.sourceImage) {
        PsdSaveMessageBox(g_hwnd, L"当前空图层没有可导出的像素内容。", L"导出图片", MB_OK | MB_ICONINFORMATION);
        return;
    }

    psdtext::ImageRaster raster;
    const bool editedPixels = ii.sourceImage || ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    try {
        if (!editedPixels) {
            auto original = g_doc->originalImageRaster(idx);
            if (!original) {
                PsdSaveMessageBox(g_hwnd,
                    L"无法读取该图层的位图像素（可能为不支持的色彩模式或空像素通道）。",
                    L"导出图片", MB_OK | MB_ICONWARNING);
                return;
            }
            raster = std::move(*original);
        } else if (ii.pendingRaster.has_value()) {
            raster = *ii.pendingRaster;
        } else {
            const int64_t width64 = static_cast<int64_t>(ii.right) - ii.left;
            const int64_t height64 = static_cast<int64_t>(ii.bottom) - ii.top;
            if (width64 <= 0 || height64 <= 0) {
                PsdSaveMessageBox(g_hwnd, L"当前图层尺寸无效，无法导出图片。", L"导出图片", MB_OK | MB_ICONWARNING);
                return;
            }
            ImageTransform transform;
            transform.fit_mode = ii.sourceImage ? ii.fitMode : ImageFitMode::Stretch;
            transform.scale = ii.userScale;
            transform.offset_x = ii.offsetX;
            transform.offset_y = ii.offsetY;
            transform.rotation_degrees = ii.imageRotation + ii.currentContainer.rotation;
            std::shared_ptr<DecodedReplacementImage> effectiveSource = ii.sourceImage;
            if (!effectiveSource) {
                auto original = g_doc->originalImageRaster(idx);
                if (!original) {
                    PsdSaveMessageBox(g_hwnd,
                        L"无法读取该图层的原始像素，无法导出图片。",
                        L"导出图片", MB_OK | MB_ICONWARNING);
                    return;
                }
                auto decoded = std::make_shared<DecodedReplacementImage>();
                decoded->width = original->width;
                decoded->height = original->height;
                decoded->rgba = std::move(original->rgba);
                effectiveSource = std::move(decoded);
            }
            raster = TransformReplacementImage(
                *effectiveSource,
                static_cast<uint32_t>(width64),
                static_cast<uint32_t>(height64),
                transform);
        }
    } catch (const std::exception& e) {
        PsdSaveMessageBox(g_hwnd, (L"读取图层图片失败：\n" + Utf8ToWide(e.what())).c_str(),
            L"导出图片", MB_OK | MB_ICONERROR);
        return;
    }

    const uint64_t pixels64 = static_cast<uint64_t>(raster.width) * raster.height;
    if (raster.width == 0 || raster.height == 0 ||
        pixels64 > static_cast<uint64_t>(std::numeric_limits<size_t>::max() / 4u) ||
        raster.rgba.size() != static_cast<size_t>(pixels64) * 4u) {
        PsdSaveMessageBox(g_hwnd, L"图层位图数据无效，无法导出。", L"导出图片", MB_OK | MB_ICONERROR);
        return;
    }
    if (!stillCurrent()) return;

    const std::filesystem::path src(g_openPath);
    const std::wstring layerStem = SanitizePsdExportFileStem(
        ii.editedName.empty() ? (L"layer_" + std::to_wstring(idx + 1)) : ii.editedName);
    const std::wstring defaultName =
        (src.stem().empty() ? L"psd" : src.stem().wstring()) + L"_" + layerStem + L".png";
    const std::wstring initial = (src.parent_path() / defaultName).wstring();
    wchar_t fileBuf[32768]{};
    wcsncpy_s(fileBuf, initial.c_str(), _TRUNCATE);
    const wchar_t* filter =
        L"PNG 图像 (*.png)\0*.png\0"
        L"JPEG 图像 (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0"
        L"TIFF 图像 (*.tif;*.tiff)\0*.tif;*.tiff\0\0";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_EXPLORER;
    ofn.lpstrDefExt = L"png";
    if (!GetSaveFileNameW(&ofn)) return;

    const std::filesystem::path exportPath =
        qiewer::psdedit::detail::NormalizePreviewExportPath(fileBuf, ofn.nFilterIndex);
    fasticc::FileIdentityRecord targetIdentity{};
    if (!stillCurrent() || !ConfirmPsdOutputTarget(exportPath, targetIdentity) || !stillCurrent()) return;

    try {
        const size_t pixels = static_cast<size_t>(pixels64);
        std::vector<uint8_t> rgb(pixels * 3u);
        std::vector<uint8_t> alpha(pixels);
        for (size_t px = 0; px < pixels; ++px) {
            rgb[px * 3u + 0u] = raster.rgba[px * 4u + 0u];
            rgb[px * 3u + 1u] = raster.rgba[px * 4u + 1u];
            rgb[px * 3u + 2u] = raster.rgba[px * 4u + 2u];
            alpha[px] = raster.rgba[px * 4u + 3u];
        }
        qiewer::psdedit::detail::PsdOutputStage stage(exportPath);
        SaveRgbaImageWic(stage.Path(), rgb, alpha, raster.width, raster.height);
        const auto commit = stage.Publish(exportPath, targetIdentity.valid ? &targetIdentity : nullptr);
        if (!commit.committed) throw std::runtime_error(WideToUtf8(commit.error));
        SetPsdOperationStatus(L"图片导出完成：" + exportPath.wstring());
    } catch (const std::exception& e) {
        PsdSaveMessageBox(g_hwnd, (L"导出图片失败：\n" + Utf8ToWide(e.what())).c_str(),
            L"导出图片", MB_OK | MB_ICONERROR);
    }
}

std::wstring BuildImageStatus(const ImageLayerUiInfo& ii) {
    const int64_t w = static_cast<int64_t>(ii.right) - ii.left;
    const int64_t h = static_cast<int64_t>(ii.bottom) - ii.top;
    std::wstring out;
    bool canReplace = ii.replaceSupported;
    std::wstring replReason = ii.unsupportedReason;
    std::wstring contentTransformReason;
    std::wstring containerTransformReason;
    if (g_doc && g_selectedImageLayer >= 0 && static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
        const size_t index = static_cast<size_t>(g_selectedImageLayer);
        const auto replaceCapability = g_doc->imageSourceReplacementCapability(index);
        const auto contentCapability = g_doc->imageContentTransformCapability(index);
        const auto containerCapability = g_doc->imageContainerTransformCapability(index);
        canReplace = replaceCapability.supported;
        if (!replaceCapability.supported && !replaceCapability.reason.empty()) replReason = replaceCapability.reason;
        if (!contentCapability.supported) contentTransformReason = contentCapability.reason;
        if (!containerCapability.supported) containerTransformReason = containerCapability.reason;
    }
    if (ii.emptyLayer && !ii.sourceImage) {
        out = canReplace ? L"空图层 · 可改名、导入图片" : L"空图层 · 可改名";
    } else if (ii.smartObject && ii.smartObjectEmbedded && canReplace) {
        out = L"嵌入智能对象 · 真替换源内容（保留原置入变换）";
        const size_t sharedCount = SharedEmbeddedSmartObjectInstanceCount(ii);
        if (sharedCount > 1) {
            out += L" · 共享实例 " + std::to_wstring(sharedCount);
        }
    } else if (ii.smartObjectExternal) {
        out = L"链接智能对象 · 当前只读（尚未实现重链接）";
    } else if (ii.shapeLayer) {
        out = canReplace ? L"形状层 · 可移动/缩放/替换" : L"形状层 · 只读";
    } else {
        out = canReplace ? L"普通像素层 · 可替换" : L"当前层只读 · 暂不替换";
    }
    out += L" · " + std::to_wstring(w) + L"×" + std::to_wstring(h);
    if (ii.protectionFlags & 0x80000000u) out += L" · 完全锁定";
    else {
        if (ii.protectionFlags & 0x01u) out += L" · 透明度锁定";
        if (ii.protectionFlags & 0x02u) out += L" · 复合内容锁定";
        if (ii.protectionFlags & 0x04u) out += L" · 位置锁定";
    }
    if (ii.smartObject) out += L" · 智能对象";
    if (ii.smartObjectEmbedded && ii.smartObjectSourceWidth > 0 && ii.smartObjectSourceHeight > 0) {
        out += L" · 源 " + std::to_wstring(ii.smartObjectSourceWidth) + L"×" +
               std::to_wstring(ii.smartObjectSourceHeight);
    }
    if (ii.adjustmentOrFill) out += L" · 调整/填充/形状层";
    if (ii.hasAlpha) out += L" · Alpha";
    if (ii.hasPixelMask) out += L" · 像素蒙版保留";
    if (ii.hasVectorMask) out += L" · 矢量蒙版保留";
    if (ii.hasLayerEffects) {
        out += L" · 图层效果保留";
        if (!ii.layerEffectNames.empty()) {
            out += L":";
            for (size_t i = 0; i < ii.layerEffectNames.size(); ++i) {
                if (i) out += L"/";
                out += ii.layerEffectNames[i];
            }
        }
    }
    if (ii.opacity != 255) out += L" · 不透明度 " + std::to_wstring(ii.opacity);
    if (ii.blendMode != "norm") out += L" · 混合:" + Utf8ToWide(ii.blendMode);
    if (ii.clipping != 0) {
        const std::wstring baseName = g_doc ? FindClippingBaseName(*g_doc, ii.stackIndex) : L"";
        out += baseName.empty() ? L" · 剪贴层" : (L" · 剪贴附属于：" + baseName);
    } else if (g_doc) {
        const auto attached = CollectAttachedChildrenForBase(*g_doc, ii.stackIndex);
        const size_t totalAttached = attached.imageIndices.size() + attached.textIndices.size();
        if (totalAttached > 0) out += L" · 联动 " + std::to_wstring(totalAttached) + L" 个剪贴层";
    }
    if (!canReplace && !replReason.empty()) out += L" · 替换只读：" + replReason;
    if (!contentTransformReason.empty()) out += L" · 内容变换只读：" + contentTransformReason;
    if (!containerTransformReason.empty()) out += L" · 容器变换只读：" + containerTransformReason;
    if (ii.sourceImage) {
        out += L" · ✓ 已载入替换图 " + std::to_wstring(ii.sourceWidth) + L"×" +
               std::to_wstring(ii.sourceHeight);
        out += L" · 缩放 " + std::to_wstring(static_cast<int>(std::lround(ii.userScale * 100.0))) + L"%";
        out += L" · X " + std::to_wstring(static_cast<int>(std::lround(ii.offsetX))) +
               L" / Y " + std::to_wstring(static_cast<int>(std::lround(ii.offsetY)));
    }
    return out;
}

void LoadImageLayerIntoUi(int idx) {
    if (!g_doc || idx < 0 || static_cast<size_t>(idx) >= g_doc->imageLayerCount()) return;
    if (g_imageInteractionBaseline) EndFastImageInteraction(true);
    g_loadingUi = true;
    g_selectedImageLayer = idx;
    g_selectedLayer = -1;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(idx));
    SetWindowTextW(g_imageNameEdit, ii.editedName.c_str());
    SetWindowTextW(g_imagePathEdit, ii.replacementPath.c_str());
    SendMessageW(g_imageFitCombo, CB_SETCURSEL, static_cast<WPARAM>(ii.fitMode), 0);
    std::wstring status = BuildImageStatus(ii);
    {
        UnifiedLayerRef capabilityRef;
        capabilityRef.kind = UnifiedLayerKind::Image;
        capabilityRef.sourceIndex = static_cast<size_t>(idx);
        capabilityRef.stackIndex = ii.stackIndex;
        const auto projected = DescribePsdLayerCapabilities(*g_doc, capabilityRef);
        status += std::wstring(L" · 能力：预览") + (projected.canPreview ? L"✓" : L"—") +
            L" / 提交" + (projected.canCommitEdit ? L"✓" : L"—") +
            L" / 保存" + (projected.canSavePSD ? L"✓" : L"—") +
            L" / 导出" + (projected.canExportFlattened ? L"✓" : L"—");
        if (!projected.reason.empty() && !projected.canCommitEdit) status += L"（" + projected.reason + L"）";
    }
    SetPsdDynamicLabelText(g_imageStatus, status);
    const BOOL canEdit = PsdCanMutate() ? TRUE : FALSE;
    const auto replCap = g_doc->imageSourceReplacementCapability(static_cast<size_t>(idx));
    const auto contCap = g_doc->imageContainerTransformCapability(static_cast<size_t>(idx));
    const auto contentCap = g_doc->imageContentTransformCapability(static_cast<size_t>(idx));
    const bool interactionSourceReady = ii.sourceImage || ii.interactionSourcePreview ||
        ii.curvesAdjustment || static_cast<bool>(ResolveActiveViewportScene());
    for (HWND field : {g_containerXEdit, g_containerYEdit, g_containerWEdit,
                       g_containerHEdit, g_containerRotationEdit}) {
        if (field) SendMessageW(field, EM_SETREADONLY, FALSE, 0);
    }
    if (ii.curvesAdjustment && !contCap) {
        if (g_containerXEdit) SendMessageW(g_containerXEdit, EM_SETREADONLY, TRUE, 0);
        if (g_containerYEdit) SendMessageW(g_containerYEdit, EM_SETREADONLY, TRUE, 0);
    }
    EnableWindow(g_imageNameEdit, canEdit);
    EnableWindow(g_imagePathEdit, canEdit);
    const bool canFreeBounds = !ii.smartObject || g_doc->canRewriteSmartObjectBounds(static_cast<size_t>(idx));
    EnableWindow(g_imageChooseButton, (canEdit && replCap && canFreeBounds) ? TRUE : FALSE);
    if (g_imageChooseFrameButton)
        EnableWindow(g_imageChooseFrameButton, (canEdit && replCap) ? TRUE : FALSE);
    if (g_imageBoundaryFreeButton)
        EnableWindow(g_imageBoundaryFreeButton, (canEdit && interactionSourceReady && contCap && canFreeBounds) ? TRUE : FALSE);
    if (g_imageBoundaryFrameButton)
        EnableWindow(g_imageBoundaryFrameButton, (canEdit && interactionSourceReady && (contCap || ii.containerMode == ContainerMode::Removed)) ? TRUE : FALSE);
    for (HWND fitBtn : {g_imageFitOpt0Button, g_imageFitOpt1Button, g_imageFitOpt2Button}) {
        if (fitBtn) EnableWindow(fitBtn, (canEdit && replCap && ii.sourceImage != nullptr) ? TRUE : FALSE);
    }
    if (g_imageExportBitmapButton) {
        const bool canExportBitmap = canEdit && !ii.curvesAdjustment &&
            (!ii.emptyLayer || ii.sourceImage);
        EnableWindow(g_imageExportBitmapButton, canExportBitmap ? TRUE : FALSE);
    }
    EnableWindow(g_imageFitCombo, (canEdit && replCap) ? TRUE : FALSE);
    EnableWindow(g_imageScaleTrack,
        (canEdit && interactionSourceReady &&
         (contentCap || (contCap && ii.containerMode == ContainerMode::Removed))) ? TRUE : FALSE);
    if (g_imageScaleEdit) EnableWindow(g_imageScaleEdit,
        (canEdit && interactionSourceReady &&
         (contentCap || (contCap && ii.containerMode == ContainerMode::Removed))) ? TRUE : FALSE);
    EnableWindow(g_imageResetButton, (canEdit && (replCap || ii.dirty)) ? TRUE : FALSE);
    EnableWindow(g_imageExportButton, canEdit);
    if (g_imageOffsetXEdit) EnableWindow(g_imageOffsetXEdit, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_imageOffsetYEdit) EnableWindow(g_imageOffsetYEdit, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_imageRotationEdit) EnableWindow(g_imageRotationEdit, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_imageRotationTrack) EnableWindow(g_imageRotationTrack, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_containerAdjustButton) {
        SetWindowTextW(g_containerAdjustButton, g_imageContentAdjustMode ? L"完成构图" : L"拖动框内构图");
        EnableWindow(g_containerAdjustButton, (g_imageContentAdjustMode || (canEdit && interactionSourceReady && contentCap && ii.containerMode != ContainerMode::Removed)) ? TRUE : FALSE);
    }
    if (g_containerRemoveButton)
        EnableWindow(g_containerRemoveButton, (canEdit && interactionSourceReady && contCap && ii.containerMode != ContainerMode::Removed) ? TRUE : FALSE);
    if (g_containerRestoreButton)
        EnableWindow(g_containerRestoreButton, (canEdit && interactionSourceReady && ii.containerMode == ContainerMode::Removed) ? TRUE : FALSE);
    if (g_containerXEdit) EnableWindow(g_containerXEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerYEdit) EnableWindow(g_containerYEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerWEdit) EnableWindow(g_containerWEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerHEdit) EnableWindow(g_containerHEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerRotationEdit) EnableWindow(g_containerRotationEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerRotationTrack) EnableWindow(g_containerRotationTrack, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerLockButton) EnableWindow(g_containerLockButton, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_renderToImageButton) EnableWindow(g_renderToImageButton, canEdit);
    EnableWindow(g_saveButton, canEdit);
    UpdateImageTransformUi();
    LoadContainerControls();
    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
    g_loadingUi = false;
    const bool needsSourceProxy = !ii.interactionSourcePreview &&
        (!ii.sourceImage || !ii.originalRaster);
    if (needsSourceProxy && !ii.curvesAdjustment && !ii.smartObjectExternal && (contentCap || contCap)) {
        UnifiedLayerRef sourceRef;
        sourceRef.kind = UnifiedLayerKind::Image;
        sourceRef.sourceIndex = static_cast<size_t>(idx);
        sourceRef.stackIndex = ii.stackIndex;
        RequestLayerThumbAsync(sourceRef, true);
        RequestImageInteractionSourcesForRegion(static_cast<size_t>(idx));
        SetPsdOperationStatus(L"正在后台准备当前图层及重叠图层的交互预览；准备完成后可进行变换。");
    } else if (contentCap || contCap) {
        RequestImageInteractionSourcesForRegion(static_cast<size_t>(idx));
    }
    UpdateDirtyStatus();
}


void SetDoubleControl(HWND edit, double value) {
    if (!edit) return;
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.2f", value);
    SetWindowTextW(edit, buffer);
}

bool ParseDoubleControl(HWND edit, double& value) {
    if (!edit) return false;
    const std::wstring text = GetWindowTextString(edit);
    wchar_t* end = nullptr;
    const double parsed = wcstod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(parsed)) return false;
    value = parsed;
    return true;
}

void LoadContainerControls() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const auto& c = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).currentContainer;
    g_loadingUi = true;
    SetDoubleControl(g_containerXEdit, c.x);
    SetDoubleControl(g_containerYEdit, c.y);
    SetDoubleControl(g_containerWEdit, c.width);
    SetDoubleControl(g_containerHEdit, c.height);
    SetDoubleControl(g_containerRotationEdit, c.rotation);
    g_loadingUi = false;
}

void UpdateGroupTransformUi() {
    if (!g_doc) return;
    const auto sel = CurrentUnifiedSelectionRef();
    if (!sel || !sel->group) return;
    const auto gb = ComputeGroupBounds(*g_doc, *sel);
    if (!gb) return;
    const bool wasLoading = g_loadingUi;
    g_loadingUi = true;
    SetDoubleControl(g_containerXEdit, gb->x);
    SetDoubleControl(g_containerYEdit, gb->y);
    SetDoubleControl(g_containerWEdit, gb->width);
    SetDoubleControl(g_containerHEdit, gb->height);
    if (g_imageScaleTrack && g_groupInteractionBaselineBounds &&
        g_groupInteractionBaselineBounds->width > 0.0) {
        const int pct = std::clamp(static_cast<int>(std::lround(gb->width * 100.0 / g_groupInteractionBaselineBounds->width)), 25, 400);
        SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, pct);
        if (g_imageScaleEdit && GetFocus() != g_imageScaleEdit) {
            const std::wstring pctText = std::to_wstring(pct);
            SetWindowTextW(g_imageScaleEdit, pctText.c_str());
        }
    }
    g_loadingUi = wasLoading;
}

void LoadGroupLayerIntoUi(const UnifiedLayerRef& group) {
    if (!g_doc || !group.group) return;
    const auto raw = g_doc->rawLayerInfo(group.sourceIndex);
    const bool passThrough = raw.blend_mode == "pass";
    std::wstring moveReason, scaleReason;
    const bool canMove = GroupMoveCapability(group, &moveReason);
    const bool canScale = GroupScaleCapability(group, &scaleReason);
    const auto projected = DescribePsdLayerCapabilities(*g_doc, group);
    std::wstring status = passThrough ? L"穿透组" : L"隔离组";
    status += L" · 能力：预览" + std::wstring(projected.canPreview ? L"✓" : L"—") +
        L" / 提交" + (projected.canCommitEdit ? L"✓" : L"—") +
        L" / 保存" + (projected.canSavePSD ? L"✓" : L"—") +
        L" / 导出" + (projected.canExportFlattened ? L"✓" : L"—");
    if (!canMove && !moveReason.empty()) status += L" · 移动不可用：" + moveReason;
    if (!canScale && !scaleReason.empty()) status += L" · 缩放不可用：" + scaleReason;
    SetPsdDynamicLabelText(g_layerFeatureStatus, status);
    const bool wasLoading = g_loadingUi;
    g_loadingUi = true;
    if (const auto gb = ComputeGroupBounds(*g_doc, group)) {
        SetDoubleControl(g_containerXEdit, gb->x);
        SetDoubleControl(g_containerYEdit, gb->y);
        SetDoubleControl(g_containerWEdit, gb->width);
        SetDoubleControl(g_containerHEdit, gb->height);
    }
    if (g_imageScaleTrack) SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
    if (g_imageScaleEdit) SetWindowTextW(g_imageScaleEdit, L"100");
    g_loadingUi = wasLoading;
    const BOOL canEdit = PsdCanMutate() ? TRUE : FALSE;
    for (HWND field : {g_containerXEdit, g_containerYEdit}) {
        if (field) {
            SendMessageW(field, EM_SETREADONLY, FALSE, 0);
            EnableWindow(field, (canEdit && canMove) ? TRUE : FALSE);
        }
    }
    for (HWND field : {g_containerWEdit, g_containerHEdit}) {
        if (field) {
            SendMessageW(field, EM_SETREADONLY, FALSE, 0);
            EnableWindow(field, (canEdit && canScale) ? TRUE : FALSE);
        }
    }
    if (g_imageScaleTrack) EnableWindow(g_imageScaleTrack, (canEdit && canScale) ? TRUE : FALSE);
    if (g_imageScaleEdit) EnableWindow(g_imageScaleEdit, (canEdit && canScale) ? TRUE : FALSE);
}

bool ApplyContainerControlsAsOperation() {
    if (!g_doc) return false;
    if (g_editorMode == 2) {
        const auto sel = CurrentUnifiedSelectionRef();
        if (!sel || !sel->group) return false;
        double x = 0, y = 0, w = 0, h = 0;
        if (!ParseDoubleControl(g_containerXEdit, x) || !ParseDoubleControl(g_containerYEdit, y) ||
            !ParseDoubleControl(g_containerWEdit, w) || !ParseDoubleControl(g_containerHEdit, h) ||
            w < 1.0 || h < 1.0) return false;
        const auto oldBounds = ComputeGroupBounds(*g_doc, *sel);
        if (!oldBounds) return false;
        const bool scaling = std::fabs(w - oldBounds->width) > 1e-6 || std::fabs(h - oldBounds->height) > 1e-6;
        if (!BeginPsdGroupInteractionTransaction(*sel, scaling)) return false;
        if (scaling) {
            ScaleGroupDescendantsFromBaseline(*sel, *g_imageInteractionBaseline,
                *g_groupInteractionBaselineBounds, LayerContainerState{x, y, w, h, 0.0});
        } else {
            ShiftGroupDescendantsFromBaseline(*sel, *g_imageInteractionBaseline,
                x - g_groupInteractionBaselineBounds->x, y - g_groupInteractionBaselineBounds->y);
        }
        UpdateViewportDragPreview();
        EndFastImageInteraction(true);
        return true;
    }
    if (g_editorMode == 0 && g_selectedLayer >= 0 &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const size_t idx = static_cast<size_t>(g_selectedLayer);
        const auto& li = g_doc->info(idx);
        double x = 0.0, y = 0.0, w = 0.0, h = 0.0, rotation = li.rotationDegrees;
        const bool hasXY = ParseDoubleControl(g_containerXEdit, x) && ParseDoubleControl(g_containerYEdit, y);
        const bool canScale = PsdTextGeometryScaleEnabled(*g_doc, idx) && li.originalBounds.has_value();
        const bool hasWH = ParseDoubleControl(g_containerWEdit, w) && ParseDoubleControl(g_containerHEdit, h) &&
            w >= 1.0 && h >= 1.0;
        const bool hasRot = canScale && ParseDoubleControl(g_containerRotationEdit, rotation);
        bool moved = false;
        double nextTx = li.translationX, nextTy = li.translationY;
        if (hasXY && li.originalBounds && g_doc->textContainerTransformCapability(idx)) {
            nextTx = x - static_cast<double>((*li.originalBounds)[1]);
            nextTy = y - static_cast<double>((*li.originalBounds)[0]);
            moved = std::fabs(nextTx - li.translationX) >= 0.5 || std::fabs(nextTy - li.translationY) >= 0.5;
        }
        if (canScale && (hasWH || hasRot)) {
            const auto& ob = *li.originalBounds;
            const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
            const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
            double nextSx = li.scaleX, nextSy = li.scaleY;
            if (hasWH) {
                const double curW = origW * li.scaleX;
                const double curH = origH * li.scaleY;
                const bool wChanged = std::fabs(w - curW) >= 0.5;
                const bool hChanged = std::fabs(h - curH) >= 0.5;
                if (wChanged || hChanged) {
                    nextSx = std::clamp(w / origW, 0.05, 20.0);
                    nextSy = std::clamp(h / origH, 0.05, 20.0);
                    if (li.aspectLocked) {
                        if (wChanged && !hChanged) nextSy = nextSx;
                        else if (hChanged && !wChanged) nextSx = nextSy;
                        else nextSy = nextSx;
                    }
                }
            }
            const double nextRot = hasRot ? std::clamp(rotation, -180.0, 180.0) : li.rotationDegrees;
            const bool geomChanged = std::fabs(nextSx - li.scaleX) > 1e-4 ||
                                     std::fabs(nextSy - li.scaleY) > 1e-4 ||
                                     std::fabs(nextRot - li.rotationDegrees) > 1e-4;
            if (geomChanged || moved) {
                auto baseline = SnapshotPsdDocument(g_selectedLayer);
                if (!baseline) return false;
                auto& cur = g_doc->info(idx);
                if (moved) SetTextMoveDraft(cur, nextTx, nextTy);
                cur.scaleX = nextSx;
                cur.scaleY = nextSy;
                cur.rotationDegrees = nextRot;
                RecomputeTextLayerDirty(cur);
                g_loadingUi = true;
                SetDoubleControl(g_containerWEdit, origW * cur.scaleX);
                SetDoubleControl(g_containerHEdit, origH * cur.scaleY);
                SetDoubleControl(g_containerRotationEdit, cur.rotationDegrees);
                if (g_containerRotationTrack) {
                    SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE,
                        std::clamp(static_cast<int>(std::lround(cur.rotationDegrees)), -180, 180));
                }
                g_loadingUi = false;
                CommitOperationFromBaseline(std::move(baseline),
                    (std::fabs(nextRot - li.rotationDegrees) > 1e-4) ? L"旋转文字" : L"缩放文字");
                RefreshTextOverflowWarningUi();
                RebuildImagePreviewCache();
                return true;
            }
        }
        if (!moved) return false;
        if (!BeginPsdTextMoveTransaction()) return false;
        SetTextMoveDraft(g_doc->info(idx), nextTx, nextTy);
        UpdateViewportDragPreview();
        EndFastImageInteraction(true);
        return true;
    }
    if (g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    if (!g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) return false;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked && ii.clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc, ii.stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return false;
        }
    }
    double x=0, y=0, w=0, h=0, rotation=0;
    if (!ParseDoubleControl(g_containerXEdit, x) || !ParseDoubleControl(g_containerYEdit, y) ||
        !ParseDoubleControl(g_containerWEdit, w) || !ParseDoubleControl(g_containerHEdit, h) ||
        !ParseDoubleControl(g_containerRotationEdit, rotation) || w < 1.0 || h < 1.0) return false;
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline) return false;
    const LayerContainerState prevContainer = ii.currentContainer;
    if (ii.containerAspectLocked && ii.currentContainer.width > 0.0 && ii.currentContainer.height > 0.0) {
        const double aspect = ii.currentContainer.width / ii.currentContainer.height;
        const bool widthChanged = std::fabs(w - ii.currentContainer.width) > 1e-6;
        const bool heightChanged = std::fabs(h - ii.currentContainer.height) > 1e-6;
        if (widthChanged && !heightChanged) h = std::max(1.0, w / aspect);
        else if (heightChanged && !widthChanged) w = std::max(1.0, h * aspect);
        else if (widthChanged && heightChanged) h = std::max(1.0, w / aspect);
        SetDoubleControl(g_containerWEdit, w);
        SetDoubleControl(g_containerHEdit, h);
    }
    ii.currentContainer = LayerContainerState{x, y, w, h, rotation};
    if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
    SyncImageBoundsFromContainer(ii);
    ii.pendingRaster.reset();
    ii.dirty = true;
    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    CommitOperationFromBaseline(std::move(baseline), L"调整容器");
    UpdateImageTransformUi();
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    RebuildImagePreviewCache();
    RefreshUnifiedLayerRow(UnifiedLayerKind::Image, static_cast<size_t>(g_selectedImageLayer));
    UpdateDirtyStatus();
    return true;
}

void SwitchCurrentImageBoundaryMode(bool freeBounds) {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const size_t idx = static_cast<size_t>(g_selectedImageLayer);
    auto& check = g_doc->imageInfo(idx);
    if (freeBounds && check.smartObject) {
        std::string why;
        if (!g_doc->canRewriteSmartObjectBounds(idx, &why)) {
            SetPsdOperationStatus(why.empty()
                ? L"该智能对象暂仅支持框内裁切（共享源或含变形）。"
                : (L"该智能对象暂仅支持框内裁切：" + Utf8ToWide(why)));
            return;
        }
    }
    const bool currentlyFree = check.containerMode == ContainerMode::Removed;
    if (freeBounds == currentlyFree) return;
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked && check.clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc, check.stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return;
        }
    }
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline) return;
    auto& ii = g_doc->imageInfo(idx);
    const LayerContainerState prevContainer = ii.currentContainer;
    if (freeBounds) {
        if (g_imageContentAdjustMode) g_imageContentAdjustMode = false;
        if (ii.sourceImage) {
            const ImageFitMode nextFit = (ii.fitMode == ImageFitMode::Stretch) ? ImageFitMode::Contain : ii.fitMode;
            ApplyFreeBoundsFitPlacement(ii, nextFit, true);
        } else {
            BakeImageIntoRemovedContainer(ii);
        }
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
        ii.dirty = true;
        CommitOperationFromBaseline(std::move(baseline), L"切换为整图显示");
    } else {
        const ImageFitMode savedFit = (ii.fitMode == ImageFitMode::Center) ? ImageFitMode::Contain : ii.fitMode;
        const bool hadReplacement = ii.sourceImage != nullptr;
        ii.currentContainer = ii.originalContainer;
        ii.containerMode = ContainerMode::Original;
        if (ii.emptyLayer && ii.sourceImage) PrepareEmptyLayerImport(ii, *ii.sourceImage);
        ii.removedBaseValid = false;
        ii.removedScale = 1.0;
        ii.fitMode = hadReplacement ? savedFit : ImageFitMode::Contain;
        ii.userScale = 1.0;
        ii.offsetX = ii.offsetY = 0.0;
        ii.imageRotation = 0.0;
        SyncImageBoundsFromContainer(ii);
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
        ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContentTransformChanged(ii);
        CommitOperationFromBaseline(std::move(baseline), L"切换为框内裁切");
    }
    LoadContainerControls();
    UpdateImageTransformUi();
    RebuildImagePreviewCache();
    if (g_hwnd) Layout(g_hwnd);
}

void ApplyCurrentImageFitMode(ImageFitMode mode) {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const bool fast = BeginFastImageInteraction();
    if (!g_imageInteractionBaseline) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    if (ii.containerMode == ContainerMode::Removed && ii.sourceImage) {
        ApplyFreeBoundsFitPlacement(ii, mode, true);
    } else {
        ii.fitMode = mode;
        ii.userScale = 1.0;
        ii.offsetX = ii.offsetY = 0.0;
        ii.imageRotation = 0.0;
    }
    ii.pendingRaster.reset();
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectEditState(
            static_cast<size_t>(g_selectedImageLayer), false);
    }
    SendMessageW(g_imageFitCombo, CB_SETCURSEL, static_cast<WPARAM>(ii.fitMode), 0);
    UpdateImageTransformUi();
    LoadContainerControls();
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    (void)fast;
    UpdateViewportDragPreview();
    EndFastImageInteraction(true);
    UpdateDirtyStatus();
    if (g_hwnd) Layout(g_hwnd);
}

void RemoveCurrentContainer() {
    SwitchCurrentImageBoundaryMode(true);
}

void RestoreCurrentContainer() {
    SwitchCurrentImageBoundaryMode(false);
}

enum class PsdNumericField : uint8_t {
    None,
    FontSize,
    ImageOffsetX,
    ImageOffsetY,
    ImageRotation,
    ContainerX,
    ContainerY,
    ContainerW,
    ContainerH,
    ContainerRotation,
};

struct PsdNumericScrubState {
    PsdNumericField field = PsdNumericField::None;
    bool active = false;
    bool imageTransaction = false;
    bool textBoxTransaction = false;
    std::shared_ptr<ITextDocument> textBoxBaseline;
};
PsdNumericScrubState g_numericScrubState{};

void ClearPsdImageNumericScrubState() noexcept {
    if (g_numericScrubState.imageTransaction) g_numericScrubState = {};
}

bool IsPsdImageNumericField(PsdNumericField field) noexcept {
    return field != PsdNumericField::None && field != PsdNumericField::FontSize;
}

bool PsdNumericFieldCanInteract(PsdNumericField field) noexcept {
    if (!PsdCanMutate() || !g_doc || g_loadingUi) return false;
    if (field == PsdNumericField::FontSize) {
        return g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
            (!g_textEditPending ||
             g_pendingTextLayerIndex == static_cast<size_t>(g_selectedLayer));
    }
    if (g_editorMode == 2 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH)) {
        const auto sel = CurrentUnifiedSelectionRef();
        if (!sel || !sel->group) return false;
        return (field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH)
            ? GroupScaleCapability(*sel) : GroupMoveCapability(*sel);
    }
    if (g_editorMode == 0 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation)) {
        if (g_selectedLayer < 0 || static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return false;
        const size_t idx = static_cast<size_t>(g_selectedLayer);
        if (g_textEditPending && g_pendingTextLayerIndex != idx) return false;
        const auto& li = g_doc->info(idx);
        if (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY) {
            return li.originalBounds.has_value() && g_doc->textContainerTransformCapability(idx).supported;
        }
        return li.originalBounds.has_value() && PsdTextGeometryScaleEnabled(*g_doc, idx);
    }
    if (!IsPsdImageNumericField(field) || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    const size_t index = static_cast<size_t>(g_selectedImageLayer);
    const auto& ii = g_doc->imageInfo(index);
    if (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation) {
        return g_doc->imageContainerTransformCapability(index).supported;
    }
    const bool ownsContainer = ii.containerMode == ContainerMode::Removed;
    return ownsContainer ? g_doc->imageContainerTransformCapability(index).supported
                         : g_doc->imageContentTransformCapability(index).supported;
}

fasticc::numeric_scrub::NumericScrubStepSpec PsdNumericFieldSpec(PsdNumericField field) {
    fasticc::numeric_scrub::NumericScrubStepSpec spec{};
    spec.minValue = -100000.0;
    spec.maxValue = 100000.0;
    spec.normalStep = 1.0;
    spec.shiftStep = 10.0;
    spec.ctrlStep = 0.1;
    spec.normalPixelsPerStepDip = 3.0;
    spec.shiftPixelsPerStepDip = 10.0;
    spec.ctrlPixelsPerStepDip = 8.0;
    if (field == PsdNumericField::FontSize) {
        spec.minValue = 0.1;
        spec.maxValue = 10000.0;
        spec.defaultValue = 12.0;
        spec.shiftStep = 5.0;
    } else if (field == PsdNumericField::ImageRotation || field == PsdNumericField::ContainerRotation) {
        spec.minValue = -3600.0;
        spec.maxValue = 3600.0;
        spec.shiftStep = 15.0;
    } else if (field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH) {
        spec.minValue = 1.0;
        spec.maxValue = 100000.0;
        spec.defaultValue = 1.0;
    }
    return spec;
}

double PsdNumericFieldValue(PsdNumericField field) {
    if (!g_doc) return 0.0;
    if (field == PsdNumericField::FontSize && g_selectedLayer >= 0 &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        return g_doc->info(static_cast<size_t>(g_selectedLayer)).editedFontSize;
    }
    if (g_editorMode == 2 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH)) {
        const auto sel = CurrentUnifiedSelectionRef();
        if (sel && sel->group) {
            if (const auto gb = ComputeGroupBounds(*g_doc, *sel)) {
                if (field == PsdNumericField::ContainerX) return gb->x;
                if (field == PsdNumericField::ContainerY) return gb->y;
                if (field == PsdNumericField::ContainerW) return gb->width;
                if (field == PsdNumericField::ContainerH) return gb->height;
            }
        }
        return 0.0;
    }
    if (g_editorMode == 0 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation)) {
        if (g_selectedLayer < 0 || static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return 0.0;
        const size_t idx = static_cast<size_t>(g_selectedLayer);
        const auto& li = g_doc->info(idx);
        if (field == PsdNumericField::ContainerRotation) return li.rotationDegrees;
        if (field == PsdNumericField::ContainerX) {
            return li.originalBounds ? static_cast<double>((*li.originalBounds)[1] + li.translationX) : 0.0;
        }
        if (field == PsdNumericField::ContainerY) {
            return li.originalBounds ? static_cast<double>((*li.originalBounds)[0] + li.translationY) : 0.0;
        }
        if (li.originalBounds) {
            return field == PsdNumericField::ContainerW
                ? static_cast<double>((*li.originalBounds)[3] - (*li.originalBounds)[1]) * li.scaleX
                : static_cast<double>((*li.originalBounds)[2] - (*li.originalBounds)[0]) * li.scaleY;
        }
        return 0.0;
    }
    if (!IsPsdImageNumericField(field) || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return 0.0;
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool ownsContainer = ii.containerMode == ContainerMode::Removed;
    switch (field) {
        case PsdNumericField::ImageOffsetX:
            return ownsContainer ? ii.currentContainer.x : ii.offsetX;
        case PsdNumericField::ImageOffsetY:
            return ownsContainer ? ii.currentContainer.y : ii.offsetY;
        case PsdNumericField::ImageRotation:
            return ownsContainer ? ii.currentContainer.rotation : ii.imageRotation;
        case PsdNumericField::ContainerX: return ii.currentContainer.x;
        case PsdNumericField::ContainerY: return ii.currentContainer.y;
        case PsdNumericField::ContainerW: return ii.currentContainer.width;
        case PsdNumericField::ContainerH: return ii.currentContainer.height;
        case PsdNumericField::ContainerRotation: return ii.currentContainer.rotation;
        default: return 0.0;
    }
}

psdtext::LayerOperation PsdImageNumericOperation(PsdNumericField field, const ImageLayerUiInfo& image) {
    const bool movesContainer = image.containerMode == ContainerMode::Removed ||
        field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation;
    return movesContainer ? PsdMoveOperation(*g_doc, image.stackIndex) : psdtext::LayerOperation::TransformContent;
}

void ApplyPsdNumericFieldValue(PsdNumericField field, double value) {
    if (!std::isfinite(value) || !PsdNumericFieldCanInteract(field) || !g_doc) return;
    if (field == PsdNumericField::FontSize) {
        const size_t index = static_cast<size_t>(g_selectedLayer);
        auto& li = g_doc->info(index);
        value = std::clamp(value, 0.1, 10000.0);
        li.editedFontSize = value;
        RecomputeTextLayerDirty(li);
        g_loadingUi = true;
        if (g_fontSizeEdit) {
            const auto text = FormatFontSize(value);
            SetWindowTextW(g_fontSizeEdit, text.c_str());
        }
        g_loadingUi = false;
        UpdateFontStatusForLayer(li);
        RefreshUnifiedLayerRow(UnifiedLayerKind::Text, index);
        RefreshTextOverflowWarningUi();
        UpdateDirtyStatus();
        ScheduleExactPreviewAsync();
        return;
    }
    if (g_editorMode == 2 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH)) {
        const auto sel = CurrentUnifiedSelectionRef();
        if (!sel || !sel->group || !g_imageInteractionBaseline || !g_groupInteractionBaselineBounds) return;
        const auto base = *g_groupInteractionBaselineBounds;
        const auto cur = ComputeGroupBounds(*g_doc, *sel).value_or(base);
        LayerContainerState next = cur;
        if (field == PsdNumericField::ContainerX) next.x = value;
        else if (field == PsdNumericField::ContainerY) next.y = value;
        else if (field == PsdNumericField::ContainerW) next.width = std::max(1.0, value);
        else if (field == PsdNumericField::ContainerH) next.height = std::max(1.0, value);
        if (field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH)
            ScaleGroupDescendantsFromBaseline(*sel, *g_imageInteractionBaseline, base, next);
        else
            ShiftGroupDescendantsFromBaseline(*sel, *g_imageInteractionBaseline, next.x - base.x, next.y - base.y);
        UpdateViewportDragPreview();
        UpdateGroupTransformUi();
        UpdateDirtyStatus();
        if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
        return;
    }
    if (g_editorMode == 0 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation)) {
        if (g_selectedLayer < 0 || static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return;
        const size_t idx = static_cast<size_t>(g_selectedLayer);
        auto& cur = g_doc->info(idx);
        if (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY) {
            if (!cur.originalBounds || !g_imageInteractionBaseline) return;
            const auto& before = g_imageInteractionBaseline->info(idx);
            const double nextTx = field == PsdNumericField::ContainerX
                ? (value - static_cast<double>((*cur.originalBounds)[1]))
                : static_cast<double>(cur.translationX);
            const double nextTy = field == PsdNumericField::ContainerY
                ? (value - static_cast<double>((*cur.originalBounds)[0]))
                : static_cast<double>(cur.translationY);
            SetTextMoveDraft(cur, nextTx, nextTy);
            if (cur.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked) {
                TranslateAttachedChildrenFromBaseline(
                    *g_doc, *g_imageInteractionBaseline, cur.stackIndex,
                    static_cast<double>(cur.translationX - before.translationX),
                    static_cast<double>(cur.translationY - before.translationY));
            }
            UpdateViewportDragPreview();
            g_loadingUi = true;
            SetDoubleControl(g_containerXEdit, static_cast<double>((*cur.originalBounds)[1] + cur.translationX));
            SetDoubleControl(g_containerYEdit, static_cast<double>((*cur.originalBounds)[0] + cur.translationY));
            g_loadingUi = false;
            UpdateDirtyStatus();
            if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
            return;
        }
        if (!g_numericScrubState.textBoxBaseline) return;
        if (PsdTextGeometryScaleEnabled(*g_doc, idx) && cur.originalBounds) {
            const auto& ob = *cur.originalBounds;
            const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
            const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
            if (field == PsdNumericField::ContainerRotation) {
                cur.rotationDegrees = std::clamp(value, -180.0, 180.0);
                if (g_containerRotationTrack) {
                    SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE,
                        std::clamp(static_cast<int>(std::lround(cur.rotationDegrees)), -180, 180));
                }
            } else if (field == PsdNumericField::ContainerW) {
                const double nextSx = std::clamp(std::max(1.0, value) / origW, 0.05, 20.0);
                cur.scaleX = nextSx;
                if (cur.aspectLocked) cur.scaleY = nextSx;
            } else if (field == PsdNumericField::ContainerH) {
                const double nextSy = std::clamp(std::max(1.0, value) / origH, 0.05, 20.0);
                cur.scaleY = nextSy;
                if (cur.aspectLocked) cur.scaleX = nextSy;
            }
            RecomputeTextLayerDirty(cur);
            g_loadingUi = true;
            SetDoubleControl(g_containerWEdit, origW * cur.scaleX);
            SetDoubleControl(g_containerHEdit, origH * cur.scaleY);
            SetDoubleControl(g_containerRotationEdit, cur.rotationDegrees);
            g_loadingUi = false;
            UpdateViewportDragPreview();
            UpdateDirtyStatus();
            if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
            return;
        }
        if (!CanEditParagraphTextBox(cur)) return;
        if (auto spec = g_doc->textRenderSpec(idx)) {
            const double sx = std::max(1e-6, std::hypot(spec->transform_xx, spec->transform_xy));
            const double sy = std::max(1e-6, std::hypot(spec->transform_yx, spec->transform_yy));
            const double curW = (spec->text_box_right - spec->text_box_left) * sx;
            const double curH = (spec->text_box_bottom - spec->text_box_top) * sy;
            const double nextW = field == PsdNumericField::ContainerW ? std::max(1.0, value) : curW;
            const double nextH = field == PsdNumericField::ContainerH ? std::max(1.0, value) : curH;
            const std::array<double, 4> nextBox{
                spec->text_box_left, spec->text_box_top,
                spec->text_box_left + nextW / sx, spec->text_box_top + nextH / sy};
            cur.editedTextBox = nextBox;
            cur.textBoxChanged = true;
            cur.textBoxLeft = nextBox[0];
            cur.textBoxTop = nextBox[1];
            cur.textBoxRight = nextBox[2];
            cur.textBoxBottom = nextBox[3];
            RecomputeTextLayerDirty(cur);
            g_loadingUi = true;
            SetDoubleControl(g_containerWEdit, nextW);
            SetDoubleControl(g_containerHEdit, nextH);
            g_loadingUi = false;
            RefreshTextOverflowWarningUi();
            UpdateDirtyStatus();
            if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
        }
        return;
    }
    if (g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const size_t index = static_cast<size_t>(g_selectedImageLayer);
    auto& ii = g_doc->imageInfo(index);
    const bool ownsContainer = ii.containerMode == ContainerMode::Removed;
    if (g_imageInteractionBaseline && !CheckPsdInteractionCoverage(ii.stackIndex, PsdImageNumericOperation(field, ii))) return;
    const LayerContainerState prevContainer = ii.currentContainer;
    switch (field) {
        case PsdNumericField::ImageOffsetX:
            if (ownsContainer) ii.currentContainer.x = value; else ii.offsetX = value;
            break;
        case PsdNumericField::ImageOffsetY:
            if (ownsContainer) ii.currentContainer.y = value; else ii.offsetY = value;
            break;
        case PsdNumericField::ImageRotation:
            if (ownsContainer) ii.currentContainer.rotation = value; else ii.imageRotation = value;
            break;
        case PsdNumericField::ContainerX:
            ii.currentContainer.x = value;
            break;
        case PsdNumericField::ContainerY:
            ii.currentContainer.y = value;
            break;
        case PsdNumericField::ContainerW: {
            const double aspect = ii.currentContainer.height > 0.0
                ? ii.currentContainer.width / ii.currentContainer.height : 1.0;
            ii.currentContainer.width = std::max(1.0, value);
            if (ii.containerAspectLocked) ii.currentContainer.height = std::max(1.0, ii.currentContainer.width / aspect);
            break;
        }
        case PsdNumericField::ContainerH: {
            const double aspect = ii.currentContainer.height > 0.0
                ? ii.currentContainer.width / ii.currentContainer.height : 1.0;
            ii.currentContainer.height = std::max(1.0, value);
            if (ii.containerAspectLocked) ii.currentContainer.width = std::max(1.0, ii.currentContainer.height * aspect);
            break;
        }
        case PsdNumericField::ContainerRotation:
            ii.currentContainer.rotation = value;
            break;
        default:
            return;
    }
    if (ownsContainer || field == PsdNumericField::ContainerX ||
        field == PsdNumericField::ContainerY || field == PsdNumericField::ContainerW ||
        field == PsdNumericField::ContainerH || field == PsdNumericField::ContainerRotation) {
        SyncImageBoundsFromContainer(ii);
        if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
    }
    ii.pendingRaster.reset();
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr ||
        ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectTransformFast(index);
    }
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked && ii.clipping == 0 &&
        !SameContainerState(ii.currentContainer, prevContainer)) {
        RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    }
    UpdateViewportDragPreview();
    g_loadingUi = true;
    UpdateImageTransformUi();
    LoadContainerControls();
    g_loadingUi = false;
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    UpdateDirtyStatus();
    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
}

void BeginPsdNumericFieldScrub(PsdNumericField field) {
    if (g_numericScrubState.active || !PsdNumericFieldCanInteract(field)) return;
    if (field == PsdNumericField::FontSize) {
        if (!BeginPendingTextEdit(true)) return;
        g_numericScrubState = PsdNumericScrubState{field, true, false};
        return;
    }
    if (g_editorMode == 0 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation)) {
        if (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY) {
            if (!BeginPsdTextMoveTransaction()) return;
            g_numericScrubState = PsdNumericScrubState{field, true, true, false, nullptr};
            return;
        }
        auto baseline = SnapshotPsdDocument(g_selectedLayer);
        if (!baseline) return;
        g_imageInteractionBaseline = baseline;
        g_imageInteractionLayer = TextInteractionIdentity(g_selectedLayer);
        PrepareViewportDragPreviewBaseFrom(true, ResolveActiveViewportScene());
        g_numericScrubState = PsdNumericScrubState{field, true, false, true, std::move(baseline)};
        return;
    }
    if (g_editorMode == 2) {
        const auto sel = CurrentUnifiedSelectionRef();
        if (!sel || !sel->group) return;
        const bool scaling = field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH;
        if (!BeginPsdGroupInteractionTransaction(*sel, scaling)) return;
        g_numericScrubState = PsdNumericScrubState{field, true, true};
        return;
    }
    const auto& image = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    std::shared_ptr<const qiewer::psdedit::ViewportScene> activeViewportScene;
    if (!BeginPsdImageInteractionTransaction(PsdImageNumericOperation(field, image), &activeViewportScene)) return;
    PrepareViewportDragPreviewBaseFrom(
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH,
        std::move(activeViewportScene));
    g_numericScrubState = PsdNumericScrubState{field, true, true};
}

void FinishPsdNumericFieldScrub(bool commit, bool changed) {
    if (!g_numericScrubState.active) return;
    const PsdNumericScrubState finished = g_numericScrubState;
    g_numericScrubState = {};
    if (finished.imageTransaction) {
        if (commit && changed) {
            EndFastImageInteraction(false);
            CommitImageInteractionUiFeedback();
            UpdateImageTransformUi();
            LoadContainerControls();
        } else {
            CancelPsdImageInteraction();
            if (g_doc) {
                UpdateImageTransformUi();
                LoadContainerControls();
                if (g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount())
                    SetPsdDynamicLabelText(g_imageStatus,
                        BuildImageStatus(g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer))));
            }
        }
    } else if (finished.textBoxTransaction) {
        g_imageInteractionBaseline.reset();
        g_imageInteractionLayer = -1;
        g_viewportDragPreview = {};
        if (commit && changed && finished.textBoxBaseline) {
            CommitOperationFromBaseline(std::move(finished.textBoxBaseline),
                finished.field == PsdNumericField::ContainerRotation ? L"旋转文字" : L"缩放文字");
            RefreshTextOverflowWarningUi();
            ScheduleExactPreviewAsync();
        } else if (finished.textBoxBaseline) {
            g_doc = std::move(finished.textBoxBaseline);
            if (g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                LoadLayerIntoUi(g_selectedLayer);
            }
            if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
            UpdateDirtyStatus();
        }
    } else if (finished.field == PsdNumericField::FontSize) {
        if (commit && changed) ConfirmPendingTextEdit();
        else CancelPendingTextEdit();
    }
}

void ResetPsdNumericFieldFromScrub(PsdNumericField field) {
    if (!PsdNumericFieldCanInteract(field)) return;
    if (field == PsdNumericField::FontSize) {
        if (g_selectedLayer < 0) return;
        if (!g_textEditPending && !BeginPendingTextEdit(true)) return;
        auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        li.editedFontSize = li.originalFontSize;
        RecomputeTextLayerDirty(li);
        UpdateFontStatusForLayer(li);
        RefreshUnifiedLayerRow(UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
        ConfirmPendingTextEdit();
        return;
    }
    if (g_editorMode == 0 && (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY)) {
        if (!g_doc || g_selectedLayer < 0 || static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return;
        const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        if (!li.originalBounds) return;
        const double value = field == PsdNumericField::ContainerX
            ? static_cast<double>((*li.originalBounds)[1])
            : static_cast<double>((*li.originalBounds)[0]);
        if (std::fabs(PsdNumericFieldValue(field) - value) <= 1e-6) return;
        BeginPsdNumericFieldScrub(field);
        if (!g_numericScrubState.active || g_numericScrubState.field != field) return;
        ApplyPsdNumericFieldValue(field, value);
        FinishPsdNumericFieldScrub(true, true);
        return;
    }
    if (g_editorMode == 2 || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const auto& image = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool ownsContainer = image.containerMode == ContainerMode::Removed;
    const auto& base = ownsContainer && image.removedBaseValid
        ? image.removedBaseContainer : image.originalContainer;
    double value = 0.0;
    switch (field) {
        case PsdNumericField::ImageOffsetX: value = ownsContainer ? base.x : 0.0; break;
        case PsdNumericField::ImageOffsetY: value = ownsContainer ? base.y : 0.0; break;
        case PsdNumericField::ImageRotation: value = ownsContainer ? base.rotation : 0.0; break;
        case PsdNumericField::ContainerX: value = base.x; break;
        case PsdNumericField::ContainerY: value = base.y; break;
        case PsdNumericField::ContainerW: value = base.width; break;
        case PsdNumericField::ContainerH: value = base.height; break;
        case PsdNumericField::ContainerRotation: value = base.rotation; break;
        default: return;
    }
    if (std::fabs(PsdNumericFieldValue(field) - value) <= 1e-6) return;
    BeginPsdNumericFieldScrub(field);
    if (!g_numericScrubState.active || g_numericScrubState.field != field) return;
    ApplyPsdNumericFieldValue(field, value);
    FinishPsdNumericFieldScrub(true, true);
}

void AttachPsdNumericScrubControls() {
    const auto attach = [](HWND control, PsdNumericField field) {
        if (!control) return;
        fasticc::numeric_scrub::NumericScrubCallbacks cb{};
        cb.canInteract = [field] { return PsdNumericFieldCanInteract(field); };
        cb.getSpec = [field] { return PsdNumericFieldSpec(field); };
        cb.getValue = [field] { return PsdNumericFieldValue(field); };
        cb.onBeginScrub = [field] { BeginPsdNumericFieldScrub(field); };
        cb.onScrubValue = [field](double value, fasticc::numeric_scrub::ScrubModifier) {
            if (g_numericScrubState.active && g_numericScrubState.field == field)
                ApplyPsdNumericFieldValue(field, value);
        };
        cb.onEndScrub = [field](bool commit, bool changed, double) {
            if (g_numericScrubState.active && g_numericScrubState.field == field)
                FinishPsdNumericFieldScrub(commit, changed);
        };
        cb.onReset = [field] { ResetPsdNumericFieldFromScrub(field); };
        cb.unfocusTarget = g_hwnd;
        fasticc::numeric_scrub::AttachNumericScrubEdit(control, std::move(cb));
    };
    attach(g_fontSizeEdit, PsdNumericField::FontSize);
    attach(g_imageOffsetXEdit, PsdNumericField::ImageOffsetX);
    attach(g_imageOffsetYEdit, PsdNumericField::ImageOffsetY);
    attach(g_imageRotationEdit, PsdNumericField::ImageRotation);
    attach(g_containerXEdit, PsdNumericField::ContainerX);
    attach(g_containerYEdit, PsdNumericField::ContainerY);
    attach(g_containerWEdit, PsdNumericField::ContainerW);
    attach(g_containerHEdit, PsdNumericField::ContainerH);
    attach(g_containerRotationEdit, PsdNumericField::ContainerRotation);
}


void PrepareReplacementForCurrentImage(const std::wstring& path, bool directReplace = false) {
    if (!PsdCanMutate() || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    StoreCurrentImageEdits();
    if (!g_doc->imageSourceReplacementCapability(static_cast<size_t>(g_selectedImageLayer))) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    auto operationBaseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!operationBaseline) return;
    try {
        auto decoded = std::make_shared<DecodedReplacementImage>(
            LoadReplacementImageWic(std::filesystem::path(path)));
        if (!ii.originalRaster) {
            auto original = g_doc->originalImageRaster(static_cast<size_t>(g_selectedImageLayer));
            if (original) ii.originalRaster = std::make_shared<psdtext::ImageRaster>(std::move(*original));
        }
        const bool wasEmpty = ii.emptyLayer;
        if (!ii.sourceImage) PrepareEmptyLayerImport(ii, *decoded);
        ii.sourceImage = decoded;
        ii.pendingRaster.reset();
        ii.cachedReplacementViewportPixels.reset();
        ii.replacementPath = path;
        ii.sourceWidth = decoded->width;
        ii.sourceHeight = decoded->height;
        ii.userScale = 1.0;
        ii.offsetX = 0.0;
        ii.offsetY = 0.0;
        ii.imageRotation = 0.0;
        // Dual-mode defaults:
        // - Direct replace (整图显示, raster only): Contain (long edge fit), clip = nullopt.
        // - Framed replace (框内裁切): Cover (short edge fill) inside original container.
        // - Initial empty-layer import: keep Contain at native imported size.
        const bool canFreeBounds = !ii.smartObject ||
            g_doc->canRewriteSmartObjectBounds(static_cast<size_t>(g_selectedImageLayer));
        const bool useFreeBounds = directReplace && canFreeBounds && !wasEmpty;
        if (useFreeBounds) {
            g_imageContentAdjustMode = false;
            ApplyFreeBoundsFitPlacement(ii, ImageFitMode::Contain, false);
        } else {
            if (!wasEmpty) {
                ii.currentContainer = ii.originalContainer;
                ii.containerMode = ContainerMode::Original;
                ii.removedBaseValid = false;
                ii.removedScale = 1.0;
                SyncImageBoundsFromContainer(ii);
                ii.fitMode = ImageFitMode::Cover;
            } else {
                ii.fitMode = ImageFitMode::Contain;
            }
        }
        SendMessageW(g_imageFitCombo, CB_SETCURSEL, static_cast<WPARAM>(ii.fitMode), 0);
        ii.dirty = true;

        // Replace Contents is source-scoped. Multiple placed Smart Object
        // layers may share one embedded Idnt; Photoshop updates all of them.
        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
            PropagateSharedSmartObjectEditState(
                static_cast<size_t>(g_selectedImageLayer), true);
            for (size_t sharedIndex :
                 SharedEmbeddedSmartObjectInstances(static_cast<size_t>(g_selectedImageLayer))) {
                auto& shared = g_doc->imageInfo(sharedIndex);
                if (!shared.originalRaster) {
                    auto original = g_doc->originalImageRaster(sharedIndex);
                    if (original) {
                        shared.originalRaster =
                            std::make_shared<psdtext::ImageRaster>(std::move(*original));
                    }
                }
            }
        }

        SetWindowTextW(g_imagePathEdit, path.c_str());
        EnableWindow(g_imageScaleTrack, TRUE);
        EnableWindow(g_imageResetButton, TRUE);
        UpdateImageTransformUi();
        LoadContainerControls();
        const std::wstring status = BuildImageStatus(ii);
        SetPsdDynamicLabelText(g_imageStatus, status);
        CommitOperationFromBaseline(std::move(operationBaseline),
            wasEmpty ? L"导入图片" : (useFreeBounds ? L"直接替换图片" : L"框内替换图片"));
        RebuildImagePreviewCache();
        RefreshUnifiedLayerRowsPreserveSelection();
        UpdateDirtyStatus();
        if (g_hwnd) Layout(g_hwnd);
    } catch (const std::exception& e) {
        std::wstring m = L"替换图片读取失败：\n" + Utf8ToWide(e.what());
        MessageBoxW(g_hwnd, m.c_str(), L"图像替换", MB_OK | MB_ICONERROR);
    }
}

void ChooseReplacementImage(bool directReplace = false) {
    if (!g_doc || g_selectedImageLayer < 0) return;
    wchar_t fileBuf[32768]{};
    const wchar_t* filter =
        L"常用图片 (*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0"
        L"所有文件 (*.*)\0*.*\0\0";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) PrepareReplacementForCurrentImage(fileBuf, directReplace);
}

void SetEditorMode(int mode) {
    mode = mode == 1 ? 1 : (mode == 2 ? 2 : 0);
    FinishPsdImageInteraction();
    StoreCurrentPsdInspectorEdits();
    g_editorMode = mode;
    if (mode == 2) {
        g_selectedLayer = -1;
        g_selectedImageLayer = -1;
    }
    // Visibility is owned by Layout() so the same controls can migrate between
    // the fixed top option bar and right layer float without creating another UI.
    if (g_hwnd) Layout(g_hwnd);
}

std::wstring HeaderDescription(const PsdHeader& h) {
    std::wstring mode;
    switch (h.colorMode) {
        case 1: mode = L"灰度"; break;
        case 3: mode = L"RGB"; break;
        case 4: mode = L"CMYK"; break;
        case 7: mode = L"多通道"; break;
        case 9: mode = L"Lab"; break;
        default: mode = L"ColorMode " + std::to_wstring(h.colorMode); break;
    }
    return (h.version == 2 ? L"PSB" : L"PSD") + std::wstring(L" · ") +
           std::to_wstring(h.depth) + L"bit · " + mode;
}

bool PostPsdOpenAsyncResult(HWND hwnd, std::unique_ptr<PsdOpenAsyncResult> result) {
    if (!hwnd || !result) return false;
    const auto context = PsdMetricsContext(
        result->sessionGeneration,
        result->documentGeneration,
        result->requestGeneration,
        result->layer,
        result->revision);
    auto* raw = result.release();
    if (!PostMessageW(hwnd, WM_APP_PSD_OPEN_READY, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
        EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdOpen, context, L"post_failed");
        return false;
    }
    EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdOpen, context, L"posted");
    return true;
}

bool PostPsdInitialPreviewAsyncResult(
    HWND hwnd, std::unique_ptr<PsdInitialPreviewAsyncResult> result) {
    if (!hwnd || !result) return false;
    const auto context = PsdMetricsContext(
        result->sessionGeneration,
        result->documentGeneration,
        result->requestGeneration,
        result->layer,
        result->revision);
    auto* raw = result.release();
    if (!PostMessageW(hwnd, WM_APP_PSD_PREVIEW_READY, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdExactPreview, context, L"post_failed");
        return false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdExactPreview, context, L"posted");
    return true;
}

PsdAsyncPostStatus PostPsdOpenResultIfCurrent(
    const PsdOpenAsyncJob& job,
    std::unique_ptr<PsdOpenAsyncResult> result) {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration)
        return PsdAsyncPostStatus::Stale;
    if (!PostPsdOpenAsyncResult(job.notify, std::move(result))) {
        StorePsdOpenDeliveryFailureLocked(
            job, PsdOpenDeliveryFailureKind::OpenResult,
            L"PSD 解析结果未能投递到工作区；请重新打开文件。");
        return PsdAsyncPostStatus::DeliveryFailed;
    }
    return PsdAsyncPostStatus::Posted;
}

PsdAsyncPostStatus PostPsdInitialPreviewIfCurrent(
    const PsdOpenAsyncJob& job,
    std::unique_ptr<PsdInitialPreviewAsyncResult> result) {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration)
        return PsdAsyncPostStatus::Stale;
    if (!PostPsdInitialPreviewAsyncResult(job.notify, std::move(result))) {
        StorePsdOpenDeliveryFailureLocked(
            job, PsdOpenDeliveryFailureKind::InitialPreview,
            L"PSD 初始预览结果未能投递到工作区；当前只能只读浏览。");
        return PsdAsyncPostStatus::DeliveryFailed;
    }
    return PsdAsyncPostStatus::Posted;
}

void NotifyHostPsdReady(bool success, bool allowSynchronousFallback = true) {
    if (g_closing || !g_hwnd || !IsWindow(g_hwnd) || g_readyNotified) return;
    g_readyNotificationSuccess = success;
    if (!g_parentHwnd || !IsWindow(g_parentHwnd)) {
        g_readyNotified = true;
        g_readyNotificationPending = false;
        return;
    }
    const WPARAM generation = static_cast<WPARAM>(g_sessionGeneration);
    const LPARAM result = success ? 1 : 0;
    if (PostMessageW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditReady, generation, result)) {
        g_readyNotified = true;
        g_readyNotificationPending = false;
        return;
    }
    if (allowSynchronousFallback) {
        DWORD_PTR sendResult = 0;
        if (SendMessageTimeoutW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditReady,
                generation, result, SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &sendResult)) {
            g_readyNotified = true;
            g_readyNotificationPending = false;
            return;
        }
    }
    g_readyNotificationPending = true;
    if (g_hwnd) SetTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY, 100, nullptr);
    SetPsdOperationStatus(L"PSD 工作区已完成处理，正在重试宿主就绪通知。");
}

void HandlePsdAsyncDeliveryRecovery() {
    std::optional<PsdOpenDeliveryFailure> openFailure;
    std::optional<PreviewAsyncFailure> previewFailure;
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        if (g_psdOpenDeliveryFailure) {
            openFailure = std::move(g_psdOpenDeliveryFailure);
            g_psdOpenDeliveryFailure.reset();
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        if (g_previewDeliveryFailure) {
            previewFailure = std::move(g_previewDeliveryFailure);
            g_previewDeliveryFailure.reset();
        }
    }

    bool handled = false;
    if (openFailure && !g_closing &&
        openFailure->sessionGeneration == g_sessionGeneration &&
        openFailure->documentGeneration == g_documentGeneration &&
        openFailure->requestGeneration == g_psdOpenGeneration.load(std::memory_order_relaxed)) {
        if (openFailure->kind == PsdOpenDeliveryFailureKind::InitialPreview && !g_doc) {
            std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
            if (g_psdOpenGeneration.load(std::memory_order_relaxed) == openFailure->requestGeneration)
                g_psdOpenDeliveryFailure = std::move(openFailure);
            return;
        }
        handled = true;
        g_psdOpenBusy = false;
        g_psdDocumentViewportReady = false;
        if (openFailure->kind == PsdOpenDeliveryFailureKind::OpenResult) {
            g_psdReadiness = PsdWorkspaceReadiness::Failed;
            g_psdWorkspaceReadyInfoText.clear();
            const std::wstring message = openFailure->reason.empty()
                ? L"PSD 解析结果未能送达工作区。请重新打开文件。"
                : openFailure->reason;
            SetPsdDynamicLabelText(g_infoLabel, message);
            SetPsdOperationStatus(message);
            NotifyHostPsdReady(false);
        } else {
            g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
            g_imagePreviewSourceNote = openFailure->reason.empty()
                ? L"PSD 初始预览未能送达工作区；当前只能只读浏览。"
                : openFailure->reason;
            UpdateImagePreviewHint();
            if (g_infoLabel) {
                std::wstring message = g_psdWorkspaceReadyInfoText;
                message += L" · 初始预览不可用，当前为只读浏览";
                SetPsdDynamicLabelText(g_infoLabel, message);
            }
            SetPsdOperationStatus(g_imagePreviewSourceNote);
            NotifyHostPsdReady(true);
        }
        UpdatePsdWorkspaceReadinessUiState();
    }

    const bool currentPreviewRequest = previewFailure && !g_closing && g_doc &&
        previewFailure->generation == g_previewGeneration.load(std::memory_order_relaxed) &&
        previewFailure->sessionGeneration == g_sessionGeneration &&
        previewFailure->documentGeneration == g_documentGeneration &&
        previewFailure->requestGeneration == previewFailure->generation;
    if (currentPreviewRequest && previewFailure->isBatchTrial) {
        if (previewFailure->revision == g_currentRevision &&
            g_workspaceTool == PsdWorkspaceTool::Batch &&
            previewFailure->batchDraftSequence == g_batchSession.draftSequence) {
            handled = true;
            g_previewAsyncPending = false;
            g_batchSession.trialBusy = false;
            g_batchSession.trialPreviewReady = false;
            g_batchSession.statusHint = previewFailure->reason;
            for (const auto& [key, edit] : g_batchPending) {
                if (edit.enabled) g_batchSession.diagnostics[key].push_back(
                    {true, L"试排失败", previewFailure->reason});
            }
            UpdateBatchFooterAndHeaderUi();
            if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
        }
    }
    if (currentPreviewRequest && !previewFailure->isBatchTrial && previewFailure->revision != g_currentRevision &&
        g_previewAsyncPending && PsdCanMutate()) {
        ScheduleExactPreviewAsync();
    }
    if (currentPreviewRequest && !previewFailure->isBatchTrial && previewFailure->revision == g_currentRevision) {
        handled = true;
        g_previewAsyncPending = false;
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        g_viewportScene.reset();
        g_viewportDragPreview = {};
        g_viewportCompositor.Reset();
        g_imagePreviewSourceNote = previewFailure->reason.empty()
            ? L"PSD 精确预览失败；当前修改已保留，编辑已暂停。"
            : previewFailure->reason;
        UpdateImagePreviewHint();
        if (g_infoLabel) {
            std::wstring message = g_psdWorkspaceReadyInfoText;
            message += L" · 精确预览失败，当前为只读浏览";
            SetPsdDynamicLabelText(g_infoLabel, message);
        }
        SetPsdOperationStatus(g_imagePreviewSourceNote);
        UpdatePsdWorkspaceReadinessUiState();
    }

    if (g_readyNotificationPending && !handled)
        NotifyHostPsdReady(g_readyNotificationSuccess, false);
    if (!g_psdOpenBusy && !PsdPreviewPending() && !g_previewAsyncPending &&
        !g_readyNotificationPending && g_hwnd)
        KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
}

void ProcessPsdOpenJob(const PsdOpenAsyncJob& job) {
    // Interactive document metadata loading should not suffer background-mode
    // I/O throttling; still yield to the active Viewer thread.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const auto stale = [&]() noexcept {
        return g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration;
    };
    const auto metricsContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"job");
    fasticc::ScopedPerformanceStage jobTiming(
        fasticc::PerformanceStage::PsdOpen, metricsContext);
    const auto headerContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"header");
    const auto parseContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"parse");
    const auto previewContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"preview");
    const auto markStale = [&]() noexcept {
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdOpen, metricsContext, L"stale");
    };
    auto result = std::make_unique<PsdOpenAsyncResult>();
    bool modelPosted = false;
    result->sessionGeneration = job.sessionGeneration;
    result->documentGeneration = job.documentGeneration;
    result->requestGeneration = job.requestGeneration;
    result->revision = job.revision;
    result->layer = job.layer;
    result->path = job.path;
    PsdFileVersion fileBeforeParse{};
    try {
        result->openedIdentity = fasticc::QueryFileIdentity(job.path, false);
        if (!result->openedIdentity.valid || !result->openedIdentity.hasStableFileId)
            throw std::runtime_error("Cannot establish the opened PSD file version.");
        if (!ReadPsdFileVersion(job.path, fileBeforeParse)) {
            throw std::runtime_error("Cannot identify original PSD before parse.");
        }
        const auto h = [&]() {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdOpen, headerContext);
            return ReadPsdHeader(job.path);
        }();
        result->version = h.version;
        result->depth = h.depth;
        result->colorMode = h.colorMode;
        if (h.depth != 8 && h.depth != 16 && h.depth != 32) {
            throw std::runtime_error("Only 8/16/32-bit PSD/PSB is supported by this Demo.");
        }
        if (stale()) {
            markStale();
            return;
        }

        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdOpen, parseContext);
            result->document = std::make_shared<TextDocument>(job.path);
        }
        if (!fasticc::SameFileIdentity(result->openedIdentity, fasticc::QueryFileIdentity(job.path, false)))
            throw std::runtime_error("PSD source changed while opening the document.");
        if (stale()) {
            markStale();
            return;
        }
        {
            const auto context = PsdMetricsContext(
                job.sessionGeneration,
                job.documentGeneration,
                job.requestGeneration,
                job.layer,
                job.revision,
                L"refs");
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdLayerIndex, context);
            result->unifiedLayers = BuildUnifiedLayerRefs(*result->document);
        }
        if (!ReadPsdFileVersion(job.path, result->sourceVersion) ||
            !SamePsdFileVersion(fileBeforeParse, result->sourceVersion)) {
            throw std::runtime_error("PSD changed while loading. Reopen latest source.");
        }
        if (stale()) {
            markStale();
            return;
        }

        const std::shared_ptr<ITextDocument> document = result->document;
        const std::shared_ptr<ITextDocument> previewDocument = document->snapshot();
        if (!previewDocument) throw std::runtime_error("Cannot snapshot PSD for initial preview.");
        auto openResult = std::move(result);
        const auto openPostStatus = PostPsdOpenResultIfCurrent(job, std::move(openResult));
        if (openPostStatus != PsdAsyncPostStatus::Posted) {
            if (openPostStatus == PsdAsyncPostStatus::Stale) markStale();
            else EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"post_failed");
            return;
        }
        modelPosted = true;

        auto previewResult = std::make_unique<PsdInitialPreviewAsyncResult>();
        previewResult->sessionGeneration = job.sessionGeneration;
        previewResult->documentGeneration = job.documentGeneration;
        previewResult->requestGeneration = job.requestGeneration;
        previewResult->revision = job.revision;
        previewResult->layer = job.layer;
        previewResult->path = job.path;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdExactPreview, previewContext);
            try {
                std::string note;
                auto base = previewDocument->mergedPreview(job.previewEdge, note);
                if (!base && job.compositeDecoder && !stale()) {
                    psdtext::RgbRaster decoded;
                    if (job.compositeDecoder(job.path, job.previewEdge, decoded, note, stale))
                        base = std::move(decoded);
                }
                if (!base) {
                    const std::string mergedFailure = note;
                    std::string fallbackNote;
                    base = LoadPsdEmbeddedThumbnailWic(
                        std::filesystem::path(job.path), job.previewEdge, fallbackNote);
                    if (base) {
                        note = fallbackNote;
                        if (!mergedFailure.empty()) note += " / merged composite: " + mergedFailure;
                    }
                }
                if (base) previewResult->preview = std::move(*base);
                previewResult->previewNote = Utf8ToWide(note);
            } catch (const std::exception& e) {
                previewResult->previewNote = L"PSD 编辑预览生成失败：" + Utf8ToWide(e.what());
            } catch (...) {
                previewResult->previewNote = L"PSD 编辑预览生成失败";
            }
        }
        if (previewResult->preview.rgb.empty()) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
        }
        if (stale()) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
            markStale();
            return;
        }
        const auto previewPostStatus = PostPsdInitialPreviewIfCurrent(job, std::move(previewResult));
        if (previewPostStatus != PsdAsyncPostStatus::Posted) {
            if (previewPostStatus == PsdAsyncPostStatus::Stale) markStale();
            else EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"post_failed");
            return;
        }
        return;
    } catch (const std::exception& e) {
        if (result) result->error = Utf8ToWide(e.what());
        else if (modelPosted && !stale())
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::InitialPreview,
                L"PSD 初始预览工作线程异常终止。");
    } catch (...) {
        if (result) result->error = L"未知 PSD 解析错误";
        else if (modelPosted && !stale())
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::InitialPreview,
                L"PSD 初始预览工作线程发生未知错误。");
    }
    if (stale()) {
        markStale();
        return;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdOpen, metricsContext, L"failed");
    if (result) {
        const auto postStatus = PostPsdOpenResultIfCurrent(job, std::move(result));
        if (postStatus == PsdAsyncPostStatus::Stale) markStale();
        else if (postStatus == PsdAsyncPostStatus::DeliveryFailed)
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"post_failed");
    }
}

void PsdOpenWorkerMain() {
    for (;;) {
        PsdOpenAsyncJob job;
        {
            std::unique_lock<std::mutex> lock(g_psdOpenWorkerMutex);
            g_psdOpenWorkerCv.wait(lock, [] {
                return g_psdOpenWorkerStop || g_psdOpenPendingJob.has_value();
            });
            if (g_psdOpenWorkerStop) return;
            job = std::move(*g_psdOpenPendingJob);
            g_psdOpenPendingJob.reset();
        }
        try {
            ProcessPsdOpenJob(job);
        } catch (const std::exception& error) {
            const std::wstring reason = L"PSD 解析工作线程异常：" + Utf8ToWide(error.what());
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::OpenResult, reason.c_str());
        } catch (...) {
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::OpenResult,
                L"PSD 解析工作线程发生未知异常。");
        }
    }
}

bool EnsurePsdOpenWorker() {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenWorker.joinable()) return true;
    try {
        g_psdOpenWorkerStop = false;
        g_psdOpenWorker = std::thread(PsdOpenWorkerMain);
        return true;
    } catch (...) {
        return false;
    }
}

bool QueuePsdOpenJob(PsdOpenAsyncJob job) {
    if (!EnsurePsdOpenWorker()) return false;
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        // Latest request wins. At most one heavy parse can be in-flight and one can
        // be queued; repeated open/close actions can no longer create an unbounded
        // detached-thread pile-up.
        g_psdOpenPendingJob = std::move(job);
    }
    g_psdOpenWorkerCv.notify_one();
    return true;
}

void CancelPsdOpenWork() {
    if (g_hwnd) KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed);
    g_psdOpenPendingJob.reset();
    g_psdOpenDeliveryFailure.reset();
}

void ShutdownPsdOpenWorker() {
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed);
        g_psdOpenWorkerStop = true;
        g_psdOpenPendingJob.reset();
        g_psdOpenDeliveryFailure.reset();
    }
    g_psdOpenWorkerCv.notify_all();
    if (g_psdOpenWorker.joinable()) g_psdOpenWorker.join();
}

void OpenPsd(const std::wstring& path, bool retainHostEntryPreview = false) {
    SaveLayerViewPreferences();
    if (PsdCanMutate()) StoreCurrentLayerEdits();
    FinishPsdImageInteraction();
    CancelExactPreviewWork();
    g_psdDocumentViewportReady = false;
    g_psdReadiness = PsdWorkspaceReadiness::Parsing;
    g_psdWorkspaceReadyInfoText.clear();
    if (!retainHostEntryPreview) {
        ClearHostEntryPreview();
        g_hostImageRectValid = false;
    }

    // Opening/replacing a PSD used to parse the complete document and decode its
    // merged composite synchronously immediately after CreateWindowEx returned.
    // While that work ran the child editor could not paint or dispatch input,
    // producing the observed half-empty workspace and apparent lock-up. Invalidate
    // the previous document immediately, paint the complete editor shell, then do
    // parsing + bounded preview hydration on a low-priority worker.
    std::uint64_t requestGeneration = 0;
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        requestGeneration =
            g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed) + 1u;
        g_psdOpenDeliveryFailure.reset();
    }
    CancelLayerThumbWork();
    ++g_documentGeneration;
    if (g_documentGeneration == 0) ++g_documentGeneration;
    g_doc.reset();
    g_openVersion = {};
    ClearDocumentUi();
    UpdatePsdWorkspaceReadinessUiState();
    g_openPath = path;
    g_openIdentity = {};
    g_psdOpenBusy = true;
    SetWindowTextW(g_pathLabel, path.c_str());
    SetPsdDynamicLabelText(g_infoLabel, L"正在解析 PSD / PSB…");
    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);

    if (!SetTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY, 100, nullptr)) {
        g_psdOpenBusy = false;
        g_psdReadiness = PsdWorkspaceReadiness::Failed;
        UpdatePsdWorkspaceReadinessUiState();
        SetPsdOperationStatus(L"无法启动 PSD 加载恢复定时器，请重新打开文件。");
        NotifyHostPsdReady(false);
        return;
    }
    const HWND notify = g_hwnd;
    const std::uint64_t sessionGeneration = g_sessionGeneration;
    const uint32_t previewEdge = CurrentPreviewBudgetEdge();

    const auto metricsContext = PsdMetricsContext(
        sessionGeneration,
        g_documentGeneration,
        requestGeneration,
        g_selectedLayer,
        g_currentRevision);
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdOpen, metricsContext);
        PsdOpenAsyncJob job;
        job.path = path;
        job.notify = notify;
        job.sessionGeneration = sessionGeneration;
        job.documentGeneration = g_documentGeneration;
        job.requestGeneration = requestGeneration;
        job.revision = 0;
        job.layer = g_selectedLayer;
        job.previewEdge = previewEdge;
        job.compositeDecoder = g_compositePreviewDecoder;
        if (!QueuePsdOpenJob(std::move(job))) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"failed");
            KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
            g_psdOpenBusy = false;
            g_psdReadiness = PsdWorkspaceReadiness::Failed;
            UpdatePsdWorkspaceReadinessUiState();
            SetPsdDynamicLabelText(g_infoLabel, L"无法启动 PSD 解析线程");
            NotifyHostPsdReady(false);
        }
    }
}

bool ValidateFontsBeforeSave() {
    if (!PsdCanMutate()) return false;
    const auto metricsContext = CurrentPsdMetricsContext(
        g_psdOpenGeneration.load(std::memory_order_relaxed), g_selectedLayer);
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdFontCheck, metricsContext);
    StoreCurrentLayerEdits();

    std::wstring hardProblems;
    bool anyVisualDirty = false;
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (HasTextRasterChange(li)) {
            anyVisualDirty = true;
            break;
        }
    }
    if (anyVisualDirty && !g_fontCatalogReady) {
        hardProblems += L"• 系统字体目录尚未就绪，无法校验文字像素修改。\n";
    }
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (HasTextTranslation(li)) {
            const auto moveCapability = g_doc->textContainerTransformCapability(i);
            if (!moveCapability) hardProblems += L"• " + li.editedName + L"：" + moveCapability.reason + L"\n";
        }
        const bool visualDirty = HasTextRasterChange(li);
        if (!visualDirty) continue;
        const auto capability = TextVisualEditCapability(*g_doc, i);
        if (!capability) {
            hardProblems += L"• " + li.editedName + L"：" + capability.reason + L"\n";
            continue;
        }
        if (!g_fontCatalogReady) continue;

        if (!li.fontChanged && li.originalFonts.size() != 1) {
            hardProblems +=
                L"• " + li.editedName +
                L"：当前文字层包含多个实际字体；当前版本不会猜测新文字应继承哪一段样式。"
                L"如果确实要统一整层，请主动从字体下拉框选择一个字体。\n";
            continue;
        }

        std::wstring effectiveFont;
        if (li.fontChanged && li.chosenFontPs.has_value()) {
            effectiveFont = *li.chosenFontPs;
        } else if (!li.originalFonts.empty()) {
            effectiveFont = li.originalFonts.front();
        }

        auto fontIndex = FindInstalledFontIndex(effectiveFont);
        if (effectiveFont.empty() || !fontIndex) {
            hardProblems +=
                L"• " + li.editedName + L"：" +
                (effectiveFont.empty() ? L"无法确定当前字体" : HumanizePostScriptName(effectiveFont) + L" 未安装/未被 Windows 确认") +
                L"\n";
            continue;
        }

        const GlyphCoverage coverage = AnalyzeGlyphCoverage(*fontIndex, li.editedText);
        if (!coverage.faceAvailable) {
            hardProblems += L"• " + li.editedName + L"：Windows 无法创建这个字体的可绘制 FontFace。\n";
            continue;
        }
        if (!coverage.missingCodepoints.empty()) {
            hardProblems +=
                L"• " + li.editedName + L"：字体缺少当前文字所需的 " +
                std::to_wstring(coverage.missingCodepoints.size()) + L" 个字形：" +
                MissingGlyphPreview(coverage.missingCodepoints) + L"\n";
        }
    }

    if (!hardProblems.empty()) {
        std::wstring msg =
            L"v36 会在保存时直接刷新文字层像素，所以不能把已知不兼容情况静默写进 PSD。\n\n" +
            hardProblems +
            L"\n请修正字体/文字，或换成当前支持的普通横排文字层后再保存。";
        PsdSaveMessageBox(g_hwnd, msg.c_str(), L"无法安全生成同步文字像素", MB_OK | MB_ICONWARNING);
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdFontCheck, metricsContext, L"failed");
        return false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdFontCheck, metricsContext, L"validated");
    return true;
}

std::wstring DefaultSavePath() {
    std::filesystem::path p(g_openPath);
    std::wstring ext = p.extension().wstring();
    std::wstring stem = p.stem().wstring();
    return (p.parent_path() / (stem + L"_edited" + ext)).wstring();
}

bool PsdControlledGuiValidationMode() noexcept {
    wchar_t value[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length > 0u && length < std::size(value) && value[0] != L'0';
}

bool ReadPsdControlledEnvironment(const wchar_t* name, std::wstring& out) {
    out.clear();
    if (!name) return false;
    wchar_t value[32768]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        name, value, static_cast<DWORD>(std::size(value)));
    if (!length || length >= std::size(value)) return false;
    out.assign(value, length);
    return true;
}

bool PsdControlledPathInRoot(
    const std::filesystem::path& path,
    const std::filesystem::path& root) {
    const auto normalizedPath = path.lexically_normal();
    const auto normalizedRoot = root.lexically_normal();
    if (normalizedPath.empty() || normalizedRoot.empty() ||
        normalizedPath.filename().empty()) return false;
    const auto parent = normalizedPath.parent_path();
    return !_wcsicmp(parent.c_str(), normalizedRoot.c_str());
}

int PsdSaveMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type) {
    if (g_controlledSaveSequenceActive && PsdControlledGuiValidationMode()) {
        std::wstring record = L"caption=";
        record += caption ? caption : L"";
        record += L" type=" + std::to_wstring(type);
        record += L" text=";
        record += text ? text : L"";
        fasticc::AppendDiagnosticLog(L"PSD_CONTROLLED_DIALOG", record);
        switch (type & MB_TYPEMASK) {
        case MB_YESNO:
        case MB_YESNOCANCEL:
            return IDYES;
        case MB_OKCANCEL:
        case MB_RETRYCANCEL:
            return IDOK;
        default:
            return IDOK;
        }
    }
    return MessageBoxW(owner, text, caption, type);
}

bool ReadControlledSaveAsTarget(std::wstring& out) {
    out.clear();
    if (!g_controlledSaveSequenceActive || !PsdControlledGuiValidationMode()) return false;

    std::wstring cancel;
    if (ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", cancel) &&
        cancel == L"1") {
        fasticc::AppendDiagnosticLog(
            L"PSD_CONTROLLED_SAVE_CANCEL", L"save-copy dialog returned cancel");
        return true;
    }

    std::wstring rootText;
    std::wstring targetText;
    if (!ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText) ||
        !ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", targetText)) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 保存缺少测试根目录或保存目标。",
            L"PSD 保存测试配置错误",
            MB_OK | MB_ICONERROR);
        return true;
    }

    try {
        const std::filesystem::path root = std::filesystem::path(rootText).lexically_normal();
        const std::filesystem::path target = std::filesystem::path(targetText).lexically_normal();
        const auto extension = Lower(target.extension().wstring());
        if (root.empty() || target.empty() ||
            !_wcsicmp(root.c_str(), target.c_str()) ||
            !PsdControlledPathInRoot(target, root) ||
            (extension != L".psd" && extension != L".psb")) {
            PsdSaveMessageBox(
                g_hwnd,
                L"受控 PSD 保存目标必须位于 QIEWER_CONTROLLED_GUI_TEST_ROOT 根目录内，且扩展名为 .psd 或 .psb。",
                L"PSD 保存测试配置错误",
                MB_OK | MB_ICONERROR);
            return true;
        }
        out = target.wstring();
        std::wstring record = L"path=" + out;
        fasticc::AppendDiagnosticLog(L"PSD_CONTROLLED_SAVE_DIALOG", record);
    } catch (...) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 保存目标路径无法解析。",
            L"PSD 保存测试配置错误",
            MB_OK | MB_ICONERROR);
    }
    return true;
}

bool ReadControlledRenderExportTarget(
    std::filesystem::path& out, unsigned int& filterIndex) {
    out.clear();
    filterIndex = 0u;
    if (!g_controlledSaveSequenceActive || !PsdControlledGuiValidationMode()) return false;

    std::wstring rootText;
    std::wstring targetText;
    if (!ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText) ||
        !ReadPsdControlledEnvironment(
            L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", targetText)) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 渲染导出缺少测试根目录或导出目标。",
            L"PSD 渲染导出测试配置错误",
            MB_OK | MB_ICONERROR);
        return true;
    }

    try {
        const std::filesystem::path root = std::filesystem::path(rootText).lexically_normal();
        const std::filesystem::path target = std::filesystem::path(targetText).lexically_normal();
        const auto extension = Lower(target.extension().wstring());
        const bool isPng = extension == L".png";
        const bool isJpeg = extension == L".jpg" || extension == L".jpeg";
        const bool isTiff = extension == L".tif" || extension == L".tiff";
        const DWORD attributes = GetFileAttributesW(target.c_str());
        const DWORD attributeError = attributes == INVALID_FILE_ATTRIBUTES
            ? GetLastError() : ERROR_SUCCESS;
        const bool targetMissing = attributes == INVALID_FILE_ATTRIBUTES &&
            (attributeError == ERROR_FILE_NOT_FOUND || attributeError == ERROR_PATH_NOT_FOUND);
        if (root.empty() || target.empty() ||
            !_wcsicmp(root.c_str(), target.c_str()) ||
            !PsdControlledPathInRoot(target, root) ||
            (!isPng && !isJpeg && !isTiff) || !targetMissing) {
            PsdSaveMessageBox(
                g_hwnd,
                L"受控 PSD 渲染导出目标必须是根目录内尚不存在的 PNG/JPEG/TIFF 文件。",
                L"PSD 渲染导出测试配置错误",
                MB_OK | MB_ICONERROR);
            return true;
        }
        filterIndex = isJpeg ? 2u : (isTiff ? 3u : 1u);
        out = target;
        fasticc::AppendDiagnosticLog(
            L"PSD_CONTROLLED_RENDER_EXPORT_TARGET", L"path=" + out.wstring());
    } catch (...) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 渲染导出目标路径无法解析。",
            L"PSD 渲染导出测试配置错误",
            MB_OK | MB_ICONERROR);
    }
    return true;
}

void NotifyQuickEditSaved(bool originalFile) {
    if (g_parentHwnd && IsWindow(g_parentHwnd)) {
        PostMessageW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditSaved,
                     static_cast<WPARAM>(g_sessionGeneration), originalFile ? 1 : 0);
    }
}

void RenderAsImageAndEdit() {
    if (!g_doc || !g_parentHwnd || !PsdCanMutate()) return;
    FinishPsdImageInteraction();
    if (g_textEditPending) {
        MessageBoxW(g_hwnd, L"请先确定或取消当前文字修改。", L"PSD 编辑", MB_OK | MB_ICONINFORMATION);
        return;
    }
    try {
        std::string note;
        auto full = NativeImagePreviewBase(note);
        if (!full) throw std::runtime_error("Cannot build flattened PSD preview: " + note);
        if (!CompositeImageEditsInto(*full))
            throw std::runtime_error(WideToUtf8(g_imageStackApproxNote));
        wchar_t tempDir[MAX_PATH + 2]{};
        if (!GetTempPathW(static_cast<DWORD>(std::size(tempDir)), tempDir))
            throw std::runtime_error("Cannot resolve temporary folder.");
        std::filesystem::path dir = std::filesystem::path(tempDir) / L"Qiewer" / L"PsdRender";
        std::filesystem::create_directories(dir);
        std::filesystem::path src(g_openPath);
        std::filesystem::path out = dir / (src.stem().wstring() + L"_" +
            std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L".png");
        if (full->alpha.size() == static_cast<size_t>(full->width) * full->height) {
            SaveRgbaImageWic(out, full->rgb, full->alpha, full->width, full->height);
        } else {
            SaveRgbImageWic(out, full->rgb, full->width, full->height);
        }
        HWND parent = g_parentHwnd;
        const std::uint64_t generation = g_sessionGeneration;
        auto* path = new std::wstring(out.wstring());
        g_forceClose = true;
        DestroyWindow(g_hwnd);
        if (!PostMessageW(parent, qiewer::psdedit::kMessageQuickEditRenderAsImage,
                          static_cast<WPARAM>(generation), reinterpret_cast<LPARAM>(path))) {
            delete path;
        }
    } catch (const std::exception& e) {
        MessageBoxW(g_hwnd, (L"渲染为图片失败：\n" + Utf8ToWide(e.what())).c_str(),
                    L"PSD 编辑", MB_OK | MB_ICONERROR);
    }
}

std::filesystem::path TransactionTempPath(const std::filesystem::path& target) {
    const std::wstring stem = target.stem().wstring();
    const std::wstring ext = target.extension().wstring();
    const std::wstring unique = L"." + stem + L".qiewer-psdedit-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + ext;
    return target.parent_path() / unique;
}

bool ValidateWritebackCapabilitiesBeforeSave() {
    if (!PsdCanMutate() || !g_doc) return false;
    std::wstring blocked;
    bool suggestExport = false;
    const auto addProblem = [&](const std::wstring& layerName, const psdtext::OperationCapability& cap) {
        const std::string& reason = !cap.saveReason.empty() ? cap.saveReason : cap.commitReason;
        blocked += L"• " + layerName + L"：" + Utf8ToWide(reason) + L"\n";
        if (cap.canExportFlattened) suggestExport = true;
    };
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (!li.dirty) continue;
        if (li.nameChanged && li.editedName != li.originalName) {
            const auto cap = g_doc->operationCapability(li.stackIndex, psdtext::LayerOperation::Rename);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(li.editedName, cap);
        }
        if (HasTextTranslation(li)) {
            const auto cap = g_doc->operationCapability(li.stackIndex, psdtext::LayerOperation::MoveContainer);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(li.editedName, cap);
        }
        if (HasTextRasterChange(li)) {
            const auto cap = g_doc->operationCapability(li.stackIndex, psdtext::LayerOperation::EditText);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(li.editedName, cap);
        }
    }
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        const auto& ii = g_doc->imageInfo(i);
        if (!ii.dirty) continue;
        if (ii.nameChanged && ii.editedName != ii.originalName) {
            const auto cap = g_doc->operationCapability(ii.stackIndex, psdtext::LayerOperation::Rename);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(ii.editedName, cap);
        }
        if (ii.sourceImage) {
            const auto op = ii.emptyLayer
                ? psdtext::LayerOperation::ImportContent : psdtext::LayerOperation::ReplaceSource;
            const auto cap = g_doc->operationCapability(ii.stackIndex, op);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(ii.editedName, cap);
        }
        if (ImageContentTransformChanged(ii)) {
            const auto cap = g_doc->operationCapability(ii.stackIndex, psdtext::LayerOperation::TransformContent);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(ii.editedName, cap);
        }
        if (ImageContainerChanged(ii)) {
            const auto cap = g_doc->operationCapability(ii.stackIndex, psdtext::LayerOperation::MoveContainer);
            if (!cap.canCommitEdit || !cap.canSavePSD) addProblem(ii.editedName, cap);
        }
    }
    if (!blocked.empty()) {
        std::wstring msg = L"当前编辑包含不支持原生 PSD 写回的图层，已中止保存以保护原文件：\n\n" + blocked;
        if (suggestExport) {
            msg += L"\n可改用“导出”输出扁平 PNG/JPG，或在 Photoshop 中保存原 PSD。";
        }
        PsdSaveMessageBox(g_hwnd, msg.c_str(), L"PSD 写回能力限制", MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

void SaveDocument() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    StoreCurrentImageEdits();
    StoreCurrentLayerEdits();
    if (!g_doc || !ValidateFontsBeforeSave() || !ValidateWritebackCapabilitiesBeforeSave()) return;
    const auto session = g_sessionGeneration;
    const auto document = g_documentGeneration;
    const auto revision = g_currentRevision;
    const auto preview = g_previewGeneration.load(std::memory_order_relaxed);

    wchar_t fileBuf[32768]{};
    std::wstring controlledTarget;
    const bool controlledSaveAs = ReadControlledSaveAsTarget(controlledTarget);
    if (controlledSaveAs) {
        // ReadControlledSaveAsTarget intentionally returns true even for a
        // rejected test configuration, after showing the captured diagnostic
        // dialog. Keep the production file dialog unreachable in that case.
        if (controlledTarget.empty()) return;
        if (controlledTarget.size() >= std::size(fileBuf)) return;
        wcsncpy_s(fileBuf, controlledTarget.c_str(), _TRUNCATE);
    } else {
        const std::wstring initial = DefaultSavePath();
        wcsncpy_s(fileBuf, initial.c_str(), _TRUNCATE);
        const wchar_t* filter =
            L"Photoshop 文件 (*.psd;*.psb)\0*.psd;*.psb\0"
            L"所有文件 (*.*)\0*.*\0\0";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        ofn.lpstrDefExt = L"psd";
        if (!GetSaveFileNameW(&ofn)) return;
    }
    if (!PsdCanMutate() || session != g_sessionGeneration ||
        document != g_documentGeneration || revision != g_currentRevision ||
        preview != g_previewGeneration.load(std::memory_order_relaxed)) return;

    const std::filesystem::path target(fileBuf);
    const DWORD targetAttributes = GetFileAttributesW(target.c_str());
    const DWORD targetError = targetAttributes == INVALID_FILE_ATTRIBUTES
        ? GetLastError() : ERROR_SUCCESS;
    // "Save Copy" cannot silently become a second overwrite operation. An
    // existing path includes the original PSD and its hardlink aliases.
    if (targetAttributes != INVALID_FILE_ATTRIBUTES ||
        (targetError != ERROR_FILE_NOT_FOUND && targetError != ERROR_PATH_NOT_FOUND)) {
        PsdSaveMessageBox(g_hwnd,
            L"保存副本不能安全覆盖已有文件。请选择一个尚未使用的新文件名。",
            L"PSD 保存目标冲突", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::filesystem::path temp = TransactionTempPath(target);
    const auto metricsContext = CurrentPsdMetricsContextWithBytes(
        g_psdOpenGeneration.load(std::memory_order_relaxed), g_selectedLayer, 0);
    fasticc::PerformanceStage savePhase = fasticc::PerformanceStage::PsdSaveTotal;
    PsdFileVersion ownedStageVersion{};
    psdtext::SaveReport savedReport{};
    try {
        const auto snapshot = SnapshotPsdDocument();
        if (!snapshot) throw std::runtime_error("Cannot capture the current PSD edits.");
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveTotal, metricsContext);
            savedReport = snapshot->saveAs(temp.wstring());
            ownedStageVersion = PsdVersionFromCommittedIdentity(savedReport.stagedIdentity);
        }
        if (!ownedStageVersion.valid || !PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion))
            throw std::runtime_error("PSD creator stage identity unavailable or changed.");
        std::error_code metricsFileSizeError;
        const auto metricsBytes = std::filesystem::file_size(temp, metricsFileSizeError);
        const auto verifyContext = CurrentPsdMetricsContextWithBytes(
            g_psdOpenGeneration.load(std::memory_order_relaxed),
            g_selectedLayer,
            metricsFileSizeError ? 0u : static_cast<std::uint64_t>(metricsBytes));
        savePhase = fasticc::PerformanceStage::PsdSaveVerify;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveVerify, verifyContext);
            auto verify = psdtext::Document::load(temp);
            if (verify.width() != snapshot->documentWidth() ||
                verify.height() != snapshot->documentHeight() ||
                verify.depth() != snapshot->depth() ||
                verify.colorMode() != snapshot->colorMode() ||
                verify.layerRecordCount() != snapshot->rawLayerCount() ||
                verify.textLayerCount() != snapshot->layerCount() ||
                verify.imageLayerCount() != snapshot->imageLayerCount()) {
                // Preserve uncertain staging objects; never delete a path that may have been reclaimed.
                throw std::runtime_error("Saved PSD copy structure verification failed.");
            }
            if (savedReport.merged_composite_refreshed) {
                std::string verifyNote;
                const auto reopenedMerged = verify.mergedCompositePreview(0, verifyNote);
                const uint64_t expectedPixels =
                    static_cast<uint64_t>(snapshot->documentWidth()) * snapshot->documentHeight();
                if (!reopenedMerged ||
                    reopenedMerged->width != snapshot->documentWidth() ||
                    reopenedMerged->height != snapshot->documentHeight() ||
                    reopenedMerged->rgb.size() != static_cast<size_t>(expectedPixels) * 3u) {
                    throw std::runtime_error("Saved PSD merged composite pixel verification failed.");
                }
            }
        }
        savePhase = fasticc::PerformanceStage::PsdSavePublish;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSavePublish, verifyContext);
            // A non-replacing rename is the publication. The filename can be
            // claimed while serialization runs, but can never be overwritten.
            // Use the version captured immediately after our serialization,
            // not a newly accepted object that may have claimed the stage path.
            if (!PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion))
                throw std::runtime_error("PSD copy staging object changed during verification.");
            const auto expectedStaged = PsdVersionAsFileIdentity(ownedStageVersion);
            const auto published = fasticc::FileCommitTransaction::PublishNew(
                temp.wstring(), target.wstring(), &expectedStaged);
            if (!published.committed || !published.committedIdentity.hasStableFileId) {
                if (!published.committed && published.recoveryPath.empty() && !published.publicationUnknown) {
                    const auto cleanupId = published.retainedStagedIdentity.valid
                        ? published.retainedStagedIdentity : expectedStaged;
                    fasticc::FileCommitTransaction::DeleteOwnedFile(temp.wstring(), cleanupId);
                }
                throw std::runtime_error("PSD copy publish was rejected, Win32 error " +
                    std::to_string(published.errorCode));
            }
        }
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, fileBuf, nullptr);
        // The host receives the existing nonmodal save notification. Do not
        // add a second blocking success dialog after publication.
        if (g_controlledSaveSequenceActive) {
            fasticc::AppendDiagnosticLog(
                L"PSD_CONTROLLED_SAVE_COPY", L"path=" + target.wstring());
        }
        NotifyQuickEditSaved(false);
    } catch (const std::exception& e) {
        EmitPsdMetricsOutcome(savePhase, metricsContext, L"failed");
        // Only an actual, verified staging object may be deleted.
        // Uncertain publication keeps both its recovery record and stage.
        if (savePhase != fasticc::PerformanceStage::PsdSavePublish &&
            ownedStageVersion.valid) {
            const auto ownedIdentity = PsdVersionAsFileIdentity(ownedStageVersion);
            fasticc::FileCommitTransaction::DeleteOwnedFile(temp.wstring(), ownedIdentity);
        }
        fasticc::AppendDiagnosticLog(L"PSD_RECOVERY",
            L"PSD save did not finish; inspect stage if present: " + temp.wstring());
        PsdSaveMessageBox(g_hwnd, (L"保存副本失败：\n" + Utf8ToWide(e.what())).c_str(),
                    L"PSD 编辑", MB_OK | MB_ICONERROR);
    }
}

void SaveOriginalDocument() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    StoreCurrentImageEdits();
    StoreCurrentLayerEdits();
    if (!g_doc || g_openPath.empty() || !ValidateFontsBeforeSave() || !ValidateWritebackCapabilitiesBeforeSave()) return;
    if (!PsdSourceStillAtVersion(g_openPath, g_openVersion)) {
        PsdSaveMessageBox(g_hwnd,
            L"原 PSD 已被其他程序修改或替换。未覆盖外部修改，请使用“保存副本”保留当前编辑。",
            L"PSD 保存冲突", MB_OK | MB_ICONWARNING);
        return;
    }
    if (!fasticc::SameFileIdentity(g_openIdentity,
            fasticc::QueryFileIdentity(g_openPath, false))) {
        PsdSaveMessageBox(g_hwnd,
            L"原 PSD 文件身份已变化。未覆盖外部修改，请使用保存副本保留当前编辑。",
            L"PSD 保存冲突", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::filesystem::path target(g_openPath);
    const std::filesystem::path temp = TransactionTempPath(target);
    const auto metricsContext = CurrentPsdMetricsContextWithBytes(
        g_psdOpenGeneration.load(std::memory_order_relaxed), g_selectedLayer, 0);
    fasticc::PerformanceStage savePhase = fasticc::PerformanceStage::PsdSaveTotal;
    PsdFileVersion ownedStageVersion{};
    psdtext::SaveReport savedReport{};
    try {
        const auto snapshot = SnapshotPsdDocument();
        if (!snapshot) throw std::runtime_error("Cannot capture the current PSD edits.");
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveTotal, metricsContext);
            savedReport = snapshot->saveAs(temp.wstring());
            ownedStageVersion = PsdVersionFromCommittedIdentity(savedReport.stagedIdentity);
        }
        if (!ownedStageVersion.valid || !PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion))
            throw std::runtime_error("PSD creator stage identity unavailable or changed.");
        std::error_code metricsFileSizeError;
        const auto metricsBytes = std::filesystem::file_size(temp, metricsFileSizeError);
        const auto verifyContext = CurrentPsdMetricsContextWithBytes(
            g_psdOpenGeneration.load(std::memory_order_relaxed),
            g_selectedLayer,
            metricsFileSizeError ? 0u : static_cast<std::uint64_t>(metricsBytes));
        savePhase = fasticc::PerformanceStage::PsdSaveVerify;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveVerify, verifyContext);
            // Re-open before replacement so a serialization failure never touches
            // the original Qiewer file.
            auto verify = psdtext::Document::load(temp);
            if (verify.width() != snapshot->documentWidth() ||
                verify.height() != snapshot->documentHeight() ||
                verify.depth() != snapshot->depth() ||
                verify.colorMode() != snapshot->colorMode() ||
                verify.layerRecordCount() != snapshot->rawLayerCount() ||
                verify.textLayerCount() != snapshot->layerCount() ||
                verify.imageLayerCount() != snapshot->imageLayerCount()) {
                throw std::runtime_error("Saved PSD structure verification failed.");
            }
            if (savedReport.merged_composite_refreshed) {
                std::string verifyNote;
                const auto reopenedMerged = verify.mergedCompositePreview(0, verifyNote);
                const uint64_t expectedPixels =
                    static_cast<uint64_t>(snapshot->documentWidth()) * snapshot->documentHeight();
                if (!reopenedMerged ||
                    reopenedMerged->width != snapshot->documentWidth() ||
                    reopenedMerged->height != snapshot->documentHeight() ||
                    reopenedMerged->rgb.size() != static_cast<size_t>(expectedPixels) * 3u) {
                    throw std::runtime_error("Saved PSD merged composite pixel verification failed.");
                }
            }
        }
        const PsdFileVersion preparedVersion = ownedStageVersion;
        if (!PsdSourceStillAtVersion(temp.wstring(), preparedVersion))
            throw std::runtime_error("PSD stage changed after serialization.");
        savePhase = fasticc::PerformanceStage::PsdSavePublish;
        const auto sourceExpected = g_openIdentity;
        const auto stageExpected = PsdVersionAsFileIdentity(preparedVersion);
        fasticc::FileCommitPublishResult published{};
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSavePublish, verifyContext);
            // Source and staged identities stay bound to held DELETE handles
            // across two no-overwrite renames. A new filename occupant can
            // never be overwritten by a late ReplaceFileW / MoveFileExW retry.
            published = fasticc::FileCommitTransaction::ReplaceSource(
                g_openPath, temp.wstring(), &sourceExpected, false, &stageExpected);
            if (!published.committed) {
                // A failed multi-step publication can leave the original in
                // its durable .recovery path. Show the transaction's precise
                // recovery instructions, not only a generic Win32 error code.
                if (published.recoveryPath.empty() && !published.publicationUnknown) {
                    const auto cleanupId = published.retainedStagedIdentity.valid
                        ? published.retainedStagedIdentity : stageExpected;
                    fasticc::FileCommitTransaction::DeleteOwnedFile(temp.wstring(), cleanupId);
                }
                EmitPsdMetricsOutcome(savePhase, metricsContext, L"failed");
                const std::wstring failure = published.error.empty()
                    ? L"PSD 原件提交失败；暂存副本已保留，请核对文件位置。"
                    : published.error;
                fasticc::AppendDiagnosticLog(L"PSD_RECOVERY", failure);
                PsdSaveMessageBox(g_hwnd, failure.c_str(),
                    L"PSD 保存与恢复状态", MB_OK | MB_ICONERROR);
                return;
            }
        }
        PsdFileVersion committedVersion =
            PsdVersionFromCommittedIdentity(published.committedIdentity);
        if (!committedVersion.valid ||
            committedVersion.fileId != preparedVersion.fileId ||
            committedVersion.volumeSerial != preparedVersion.volumeSerial) {
            // Do not adopt a fresh pathname identity as the next Ctrl+S
            // authorization. Keep the active edit session dirty.
            throw std::runtime_error("PSD committed object identity unconfirmed; keep edits.");
        }
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, target.c_str(), nullptr);
        g_openVersion = committedVersion;
        g_openIdentity = published.committedIdentity;
        // Our own confirmed publication preserves stack order; carry the
        // presentation configuration to the newly admitted file version.
        if (g_layerViewPreferencesDirty || !g_layerAliases.empty() || !g_quickTargetOverrides.empty()) {
            g_layerViewPreferencesDirty = true;
            SaveLayerViewPreferences();
        }
        // Save is a checkpoint. Record the committed revision before any modal warning.
        // History and the immutable source still let Undo/Redo cross the save point.
        g_savedRevision = g_currentRevision;
        UpdateDirtyStatus();
        if (!published.error.empty()) {
            fasticc::AppendDiagnosticLog(L"PSD_RECOVERY", published.error);
            PsdSaveMessageBox(g_hwnd, published.error.c_str(),
                L"PSD 恢复件需要检查", MB_OK | MB_ICONWARNING);
        }
        NotifyQuickEditSaved(true);
    } catch (const std::exception& e) {
        EmitPsdMetricsOutcome(savePhase, metricsContext, L"failed");
        // Only an actual, verified staging object may be deleted.
        // Uncertain publication keeps both its recovery record and stage.
        if (savePhase != fasticc::PerformanceStage::PsdSavePublish &&
            ownedStageVersion.valid) {
            const auto ownedIdentity = PsdVersionAsFileIdentity(ownedStageVersion);
            fasticc::FileCommitTransaction::DeleteOwnedFile(temp.wstring(), ownedIdentity);
        }
        fasticc::AppendDiagnosticLog(L"PSD_RECOVERY",
            L"PSD save did not finish; inspect stage if present: " + temp.wstring());
        PsdSaveMessageBox(g_hwnd, (L"保存原 PSD 失败或发布结果未确认；磁盘可能已变化，请核对并保留当前编辑：\n" + Utf8ToWide(e.what())).c_str(),
                    L"PSD 编辑", MB_OK | MB_ICONERROR);
    }
}
