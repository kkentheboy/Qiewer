void ClearDocumentUi() {
    EndBatchInlineEdit(false);
    ClearBatchDropHover();
    g_viewportScene.reset();
    g_originalViewportScene.reset();
    g_viewportDragPreview = {};
    g_viewportCompositor.Reset();
    CancelExactPreviewWork();
    g_canvasZoom = 1.0;
    g_clippingMoveMode = PsdClippingMoveMode::Independent;
    g_imageContentAdjustMode = false;
    g_leftRailDividerY = 0;
    g_hasDocHeader = false;
    g_inspectorCardItems.clear();
    g_propertyCardFontSearchLinkRect = RECT{};
    g_propertyCardStatusClickRect = RECT{};
    g_batchPending.clear();
    g_batchSession.compareBefore = false;
    g_batchSession.typeFilter = 0;
    g_batchSession.reviewFilter = 0;
    g_batchSession.draftSequence = 0;
    g_batchSession.trialReadySequence = 0;
    g_batchSession.trialBusy = false;
    g_batchSession.trialPreviewReady = false;
    g_batchSession.propertyViewExpanded = false;
    g_batchSession.layoutChangedWarning = false;
    g_batchSession.statusHint.clear();
    g_batchSession.baselineDoc.reset();
    g_batchSession.trialDoc.reset();
    g_batchSession.baselineOverflowWarnings.clear();
    g_batchSession.trialOverflowWarnings.clear();
    g_batchSession.trialBgra.clear();
    g_batchSession.trialWidth = 0;
    g_batchSession.trialHeight = 0;
    g_batchSession.trialViewportScene.reset();
    g_batchSession.decodedAssetCache.clear();
    g_batchSession.diagnostics.clear();
    g_batchSession.checkedForExport.clear();
    g_batchSession.autoClampByKey.clear();
    g_batchSession.selectedKeys.clear();
    g_batchSession.activeKey.reset();
    g_batchSession.groupPaths.clear();
    g_batchSession.visibleKeys.clear();
    g_batchSession.importGeneration.fetch_add(1, std::memory_order_relaxed);
    g_batchSession.importBusy = false;
    g_inspectorMetaLeft.clear();
    g_inspectorMetaRight.clear();
    if (g_containerAdjustButton) SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
    g_loadingUi = true;
    SendMessageW(g_layerList, LB_RESETCONTENT, 0, 0);
    g_unifiedLayers.clear();
    g_allUnifiedLayers.clear();
    ResetLayerViewState();
    SetWindowTextW(g_layerNameEdit, L"");
    SetWindowTextW(g_textEdit, L"");
    SendMessageW(g_fontCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    SetWindowTextW(g_fontCombo, L"");
    SetPsdDynamicLabelText(g_fontStatus, L"字体：—");
    if (g_fontSizeEdit) SetWindowTextW(g_fontSizeEdit, L"");
    SetPsdDynamicLabelText(g_layerFeatureStatus, L"图层特性：—");
    SetWindowTextW(g_imageNameEdit, L"");
    SetWindowTextW(g_imagePathEdit, L"");
    SetPsdDynamicLabelText(g_imageStatus, L"图像图层：—");
    SetWindowTextW(g_imageTransformStatus, L"缩放/位置：—");
    SendMessageW(g_imageFitCombo, CB_SETCURSEL, 0, 0);
    if (g_imageScaleTrack) SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
    if (g_imageScaleEdit) SetWindowTextW(g_imageScaleEdit, L"");
    if (g_imageRotationTrack) SendMessageW(g_imageRotationTrack, TBM_SETPOS, TRUE, 0);
    if (g_containerRotationTrack) SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE, 0);
    if (g_fontSizeTrack) SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, 16);
    g_imageNativeBasePreview = {};
    g_imageBasePreview = {};
    g_imageCompositedPreview = {};
    g_imagePreviewBgra.clear();
    g_imagePreviewSourceNote.clear();
    g_imageStackApproxNote.clear();
    g_previewDragging = false;
    g_gapCycle.Reset();
    g_previewResizeHandle = PsdResizeHandle::None;
    g_groupInteractionBaselineBounds.reset();
    g_groupInteractionScaling = false;
    KillImagePreviewSettleTimer(g_hwnd);
    ReleasePreviewD2DTarget();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, TRUE);
    g_fontSearchName.clear();
    SetFontSearchButtonsEnabled(false);
    SetPsdDynamicLabelText(g_infoLabel, L"把 PSD / PSB 拖进窗口");
    EnableWindow(g_layerNameEdit, FALSE);
    EnableWindow(g_textEdit, FALSE);
    EnableWindow(g_fontCombo, FALSE);
    if (g_fontSizeEdit) EnableWindow(g_fontSizeEdit, FALSE);
    if (g_fontSizeTrack) EnableWindow(g_fontSizeTrack, FALSE);
    if (g_fontSizeMinusButton) EnableWindow(g_fontSizeMinusButton, FALSE);
    if (g_fontSizePlusButton) EnableWindow(g_fontSizePlusButton, FALSE);
    EnableWindow(g_imageNameEdit, FALSE);
    EnableWindow(g_imageChooseButton, FALSE);
    if (g_imageExportBitmapButton) EnableWindow(g_imageExportBitmapButton, FALSE);
    EnableWindow(g_imageFitCombo, FALSE);
    EnableWindow(g_imageScaleTrack, FALSE);
    if (g_imageScaleEdit) EnableWindow(g_imageScaleEdit, FALSE);
    if (g_imageRotationTrack) EnableWindow(g_imageRotationTrack, FALSE);
    if (g_containerRotationTrack) EnableWindow(g_containerRotationTrack, FALSE);
    EnableWindow(g_imageResetButton, FALSE);
    EnableWindow(g_imageExportButton, FALSE);
    EnableWindow(g_saveButton, FALSE);
    if (g_saveOriginalButton) EnableWindow(g_saveOriginalButton, FALSE);
    if (g_dirtyStatus) SetWindowTextW(g_dirtyStatus, L"未修改");
    g_selectedLayer = -1;
    g_selectedImageLayer = -1;
    g_loadingUi = false;
}

void PopulateFontCombo() {
    SendMessageW(g_fontCombo, CB_RESETCONTENT, 0, 0);
    for (const auto& f : g_fonts) {
        std::wstring row = f.display;
        if (_wcsicmp(f.display.c_str(), f.postscript.c_str()) != 0) {
            row += L"  [" + f.postscript + L"]";
        }
        LRESULT idx = SendMessageW(g_fontCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (idx >= 0) SendMessageW(g_fontCombo, CB_SETITEMDATA, idx, static_cast<LPARAM>(&f - g_fonts.data()));
    }
}

void PopulateFontComboFiltered(const std::wstring& query) {
    if (!g_fontCatalogReady) return;
    std::wstring selectedPs;
    if (g_doc && g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        if (li.fontChanged && li.chosenFontPs) selectedPs = *li.chosenFontPs;
        else if (li.originalFonts.size() == 1) selectedPs = li.originalFonts.front();
    }

    std::unordered_set<size_t> psdFontIndices;
    if (g_doc) {
        for (size_t layer = 0; layer < g_doc->layerCount(); ++layer) {
            const auto& li = g_doc->info(layer);
            for (const auto& ps : li.originalFonts) {
                if (auto idx = FindInstalledFontIndex(ps)) psdFontIndices.insert(*idx);
            }
            if (li.chosenFontPs) {
                if (auto idx = FindInstalledFontIndex(*li.chosenFontPs)) psdFontIndices.insert(*idx);
            }
        }
    }
    std::unordered_map<size_t, size_t> recentRank;
    for (size_t rank = 0; rank < g_recentFontPs.size(); ++rank) {
        if (auto idx = FindInstalledFontIndex(g_recentFontPs[rank]); !idx) continue;
        else if (!recentRank.count(*idx)) recentRank.emplace(*idx, rank);
    }

    const std::wstring q = Lower(query);
    std::vector<size_t> indices;
    indices.reserve(g_fonts.size());
    for (size_t i = 0; i < g_fonts.size(); ++i) {
        const auto& f = g_fonts[i];
        if (!q.empty()) {
            std::wstring hay = Lower(f.display + L" " + f.postscript + L" " + f.family);
            if (hay.find(q) == std::wstring::npos) continue;
        }
        indices.push_back(i);
    }
    std::stable_sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
        const bool aPsd = psdFontIndices.count(a) != 0;
        const bool bPsd = psdFontIndices.count(b) != 0;
        if (aPsd != bPsd) return aPsd > bPsd;
        const auto ar = recentRank.find(a);
        const auto br = recentRank.find(b);
        const bool aRecent = ar != recentRank.end();
        const bool bRecent = br != recentRank.end();
        if (aRecent != bRecent) return aRecent > bRecent;
        if (aRecent && bRecent && ar->second != br->second) return ar->second < br->second;
        return _wcsicmp(g_fonts[a].display.c_str(), g_fonts[b].display.c_str()) < 0;
    });

    g_loadingUi = true;
    SendMessageW(g_fontCombo, CB_RESETCONTENT, 0, 0);
    for (size_t i : indices) {
        const auto& f = g_fonts[i];
        std::wstring row;
        if (psdFontIndices.count(i)) row += L"[PSD] ";
        else if (recentRank.count(i)) row += L"[最近] ";
        row += f.display;
        if (_wcsicmp(f.display.c_str(), f.postscript.c_str()) != 0) row += L"  [" + f.postscript + L"]";
        LRESULT idx = SendMessageW(g_fontCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (idx >= 0) SendMessageW(g_fontCombo, CB_SETITEMDATA, idx, static_cast<LPARAM>(i));
    }
    g_loadingUi = false;
    if (!selectedPs.empty()) SelectFontInCombo(selectedPs);
}

std::wstring FormatFontSize(double value) {
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.2f", value);
    std::wstring out = buffer;
    while (out.size() > 1 && out.back() == L'0') out.pop_back();
    if (!out.empty() && out.back() == L'.') out.pop_back();
    return out;
}

bool ParseFontSizeText(const std::wstring& text, double& out) {
    if (text.empty()) return false;
    wchar_t* tail = nullptr;
    const double value = std::wcstod(text.c_str(), &tail);
    if (tail == text.c_str() || (tail && *tail != L'\0') || !std::isfinite(value) ||
        value <= 0.0 || value > 10000.0) return false;
    out = value;
    return true;
}

bool CanEditParagraphTextBox(const LayerInfo& li) noexcept {
    return li.paragraphText && li.hasTextBox &&
        !li.rotatedOrSkewed && !li.pathText && !li.warpedText && !li.verticalText &&
        li.textBoxRight > li.textBoxLeft + 1.0 && li.textBoxBottom > li.textBoxTop + 1.0;
}

void RecomputeTextLayerDirty(LayerInfo& li) {
    li.fontSizeChanged = std::fabs(li.editedFontSize - li.originalFontSize) > 1e-6;
    li.colorChanged =
        std::fabs(li.editedFillR - li.originalFillR) > 1e-6 ||
        std::fabs(li.editedFillG - li.originalFillG) > 1e-6 ||
        std::fabs(li.editedFillB - li.originalFillB) > 1e-6;
    li.alignmentChanged = li.editedJustification != li.originalJustification;
    li.dirty = li.nameChanged || HasVisualTextChange(li);
}

void ApplySelectedFontSize(double value, bool updateControl) {
    if (!g_doc || g_selectedLayer < 0 || !std::isfinite(value)) return;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdTextInput,
        CurrentPsdMetricsContext(
            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
    value = std::clamp(value, 0.1, 10000.0);
    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    if (std::fabs(li.editedFontSize - value) <= 1e-6) return;
    if (!BeginPendingTextEdit()) return;
    li.editedFontSize = value;
    RecomputeTextLayerDirty(li);
    if (updateControl && g_fontSizeEdit) {
        g_loadingUi = true;
        const auto text = FormatFontSize(value);
        SetWindowTextW(g_fontSizeEdit, text.c_str());
        if (g_fontSizeTrack) {
            const int minPt = std::min(6, static_cast<int>(std::floor(value)));
            const int maxPt = std::max(200, static_cast<int>(std::ceil(value)));
            SendMessageW(g_fontSizeTrack, TBM_SETRANGE, FALSE, MAKELPARAM(minPt, maxPt));
            SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(value)), minPt, maxPt));
        }
        g_loadingUi = false;
    }
    RefreshUnifiedLayerRow(UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
    UpdateDirtyStatus();
    RefreshTextOverflowWarningUi();
    ScheduleExactPreviewAsync();
}

void StoreCurrentLayerEdits() {
    if (!PsdCanMutate() || g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return;

    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));

    std::wstring nowName = GetWindowTextString(g_layerNameEdit);
    if (nowName != li.editedName) {
        li.editedName = nowName;
        li.nameChanged = li.editedName != li.originalName;
        li.dirty = li.dirty || li.nameChanged;
    }

    std::wstring now = EditControlToPsdText(GetWindowTextString(g_textEdit));
    const bool canStoreVisual = g_fontCatalogReady &&
        TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer));
    if (canStoreVisual && now != li.editedText) {
        li.editedText = now;
        li.dirty = true;
    }

    if (canStoreVisual && g_fontSizeEdit) {
        const std::wstring fontSizeText = GetWindowTextString(g_fontSizeEdit);
        // The inspector intentionally formats the native PSD value for
        // display. Preserve the full value when the control still contains
        // that display representation; otherwise a layer-name-only edit on a
        // document such as 257.60999pt would become a synthetic 257.61pt
        // visual edit during the save preflight. A genuinely changed control
        // is still parsed below and remains subject to the normal dirty/guard
        // checks.
        const bool representsCurrentValue =
            fontSizeText == FormatFontSize(li.editedFontSize) ||
            (!li.fontSizeChanged && fontSizeText == FormatFontSize(li.originalFontSize));
        if (!representsCurrentValue) {
            double fontSize = 0.0;
            if (ParseFontSizeText(fontSizeText, fontSize)) {
                li.editedFontSize = fontSize;
            }
        }
    }

    // IMPORTANT: Never infer a font edit from the combo's current selection here.
    // Loading a PSD may resolve its original font alias to a different Windows
    // PostScript spelling for preview/rasterization. That is display state, not
    // user intent. Only CBN_SELCHANGE is allowed to set fontChanged.
    RecomputeTextLayerDirty(li);
}

void StoreCurrentPsdInspectorEdits() {
    if (g_editorMode == 0) StoreCurrentLayerEdits();
    else if (g_editorMode == 1) StoreCurrentImageEdits();
}

void SetFontSearchButtonsEnabled(bool enabled) {
    EnableWindow(g_fontAdobeButton, enabled ? TRUE : FALSE);
    EnableWindow(g_fontGoogleButton, enabled ? TRUE : FALSE);
    EnableWindow(g_fontWebButton, enabled ? TRUE : FALSE);
}

std::wstring BuildLayerFeatureSummary(const LayerInfo& li) {
    std::vector<std::wstring> parts;
    if (li.protectionFlags & 0x80000000u) parts.push_back(L"完全锁定");
    else {
        if (li.protectionFlags & 0x01u) parts.push_back(L"透明度锁定");
        if (li.protectionFlags & 0x02u) parts.push_back(L"复合内容锁定");
        if (li.protectionFlags & 0x04u) parts.push_back(L"位置锁定");
    }
    parts.push_back(li.paragraphText ? L"段落文字/自动换行" : L"点文字");
    if (li.hasLayerEffects) {
        std::wstring fx = L"图层效果已保留";
        if (!li.layerEffectNames.empty()) {
            fx += L":";
            for (size_t i = 0; i < li.layerEffectNames.size(); ++i) {
                if (i) fx += L"/";
                fx += li.layerEffectNames[i];
            }
        }
        parts.push_back(std::move(fx));
    }
    if (li.hasPixelMask) parts.push_back(L"像素蒙版已保留");
    if (li.hasVectorMask) parts.push_back(L"矢量蒙版已保留");
    if (li.opacity != 255) parts.push_back(L"图层不透明度");
    if (li.blendMode != "norm") parts.push_back(L"混合模式:" + Utf8ToWide(li.blendMode));
    if (li.clipping != 0) parts.push_back(L"剪贴层");
    if (li.multipleFonts) parts.push_back(L"多字体");
    if (li.multipleStyleRuns) parts.push_back(L"多字符样式段(可改文字，按首段样式重排)");
    if (li.multipleParagraphRuns) parts.push_back(L"多段落样式(可改文字/移动)");
    if (li.advancedTextStyle) parts.push_back(L"高级文字几何样式(安全保留/暂不重画)");
    if (li.pathText) parts.push_back(L"路径文字(暂不栅格化)");
    if (li.verticalText) parts.push_back(L"竖排(暂不栅格化)");
    if (li.warpedText) parts.push_back(L"文字变形(暂不栅格化)");
    if (li.rotatedOrSkewed) parts.push_back(L"旋转/斜切/翻转(暂不栅格化)");
    else if (li.nontrivialTransform) parts.push_back(L"轴向缩放(支持)");

    std::wstring out = L"图层特性：";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += L" · ";
        out += parts[i];
    }
    return out;
}

void UpdateFontStatusForLayer(const LayerInfo& li) {
    g_fontSearchName.clear();
    SetFontSearchButtonsEnabled(false);

    if (li.originalFonts.size() > 1 && !li.fontChanged) {
        size_t missing = 0;
        for (const auto& f : li.originalFonts) if (!IsFontInstalled(f)) ++missing;
        std::wstring status = L"字体：多个实际字体";
        if (missing == 0) status += L"，均已安装";
        else status += L"，Windows 未确认 " + std::to_wstring(missing) + L" 个";
        status += L"；改文字/字体时按当前首选字体重排";
        SetPsdDynamicLabelText(g_fontStatus, status);
        return;
    }

    std::wstring effectivePs;
    if (li.fontChanged && li.chosenFontPs.has_value()) effectivePs = *li.chosenFontPs;
    else if (li.originalFonts.size() == 1) effectivePs = li.originalFonts.front();

    if (effectivePs.empty()) {
        SetPsdDynamicLabelText(g_fontStatus, L"字体：PSD 未返回可识别字体");
        return;
    }

    auto index = FindInstalledFontIndex(effectivePs);
    if (!index) {
        g_fontSearchName = HumanizePostScriptName(effectivePs);
        SetFontSearchButtonsEnabled(true);
        const std::wstring status =
            L"⚠ 字体未在 Windows 确认：" + g_fontSearchName +
            L"  [PSD PostScript: " + effectivePs + L"]";
        SetPsdDynamicLabelText(g_fontStatus, status);
        return;
    }

    const auto& installed = g_fonts[*index];
    g_fontSearchName = installed.display.empty() ? HumanizePostScriptName(effectivePs) : installed.display;
    const GlyphCoverage coverage = AnalyzeGlyphCoverage(*index, li.editedText);

    std::wstring status = L"字体：" + g_fontSearchName;
    if (_wcsicmp(installed.postscript.c_str(), effectivePs.c_str()) != 0) {
        status += L"  [PSD: " + effectivePs + L"]";
    }
    if (!coverage.faceAvailable) {
        status += L" · ⚠ 无法创建字体 face";
        SetFontSearchButtonsEnabled(true);
    } else if (!coverage.missingCodepoints.empty()) {
        status += L" · ⚠ 当前文字缺 " + std::to_wstring(coverage.missingCodepoints.size()) +
                  L" 个字形：" + MissingGlyphPreview(coverage.missingCodepoints);
        SetFontSearchButtonsEnabled(true);
    } else {
        status += L" · ✓ 当前文字全部有字形";
    }
    if (coverage.cjkUnifiedIdeographCount == 0) {
        status += L" · ⚠ 中文：不支持";
    } else {
        status += L" · 中文：支持（基础汉字 cmap " +
                  std::to_wstring(coverage.cjkUnifiedIdeographCount) + L"）";
    }
    SetPsdDynamicLabelText(g_fontStatus, status);
}

void SelectFontInCombo(const std::wstring& ps) {
    SendMessageW(g_fontCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    auto resolved = FindInstalledPostScript(ps);
    auto it = resolved ? g_fontIndexLower.find(Lower(*resolved)) : g_fontIndexLower.end();
    if (it == g_fontIndexLower.end()) {
        SetWindowTextW(g_fontCombo, ps.c_str());
        return;
    }
    size_t wantedIndex = it->second;
    int count = static_cast<int>(SendMessageW(g_fontCombo, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        LRESULT data = SendMessageW(g_fontCombo, CB_GETITEMDATA, i, 0);
        if (data >= 0 && static_cast<size_t>(data) == wantedIndex) {
            SendMessageW(g_fontCombo, CB_SETCURSEL, i, 0);
            return;
        }
    }
}

void LoadLayerIntoUi(int idx) {
    if (!g_doc || idx < 0 || static_cast<size_t>(idx) >= g_doc->layerCount()) return;

    // A selection never waits for DirectWrite's system collection enumeration.
    if (!g_fontCatalogReady) {
        if (PollFontCatalog()) PopulateFontCombo();
        else StartFontCatalogLoad(g_hwnd);
    }
    if (g_fontCatalogReady && g_hwnd) KillTimer(g_hwnd, IDT_PSD_FONT_CATALOG);

    g_loadingUi = true;
    g_selectedLayer = idx;
    g_selectedImageLayer = -1;
    auto& li = g_doc->info(static_cast<size_t>(idx));
    SetWindowTextW(g_layerNameEdit, li.editedName.c_str());
    {
        const std::wstring editText = PsdTextToEditControl(li.editedText);
        SetWindowTextW(g_textEdit, editText.c_str());
    }
    if (g_fontSizeEdit) {
        const auto sizeText = FormatFontSize(li.editedFontSize);
        SetWindowTextW(g_fontSizeEdit, sizeText.c_str());
        if (g_fontSizeTrack) {
            const int minPt = std::min(6, static_cast<int>(std::floor(li.editedFontSize)));
            const int maxPt = std::max(200, static_cast<int>(std::ceil(li.editedFontSize)));
            SendMessageW(g_fontSizeTrack, TBM_SETRANGE, FALSE, MAKELPARAM(minPt, maxPt));
            SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(li.editedFontSize)), minPt, maxPt));
        }
    }
    if (li.originalBounds) {
        const auto& b = *li.originalBounds;
        const double origW = static_cast<double>(b[3] - b[1]);
        const double origH = static_cast<double>(b[2] - b[0]);
        SetDoubleControl(g_containerXEdit, static_cast<double>(b[1] + li.translationX));
        SetDoubleControl(g_containerYEdit, static_cast<double>(b[0] + li.translationY));
        SetDoubleControl(g_containerWEdit, origW * li.scaleX);
        SetDoubleControl(g_containerHEdit, origH * li.scaleY);
        SetDoubleControl(g_containerRotationEdit, li.rotationDegrees);
        if (g_containerRotationTrack) {
            SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE,
                std::clamp(static_cast<int>(std::lround(li.rotationDegrees)), -180, 180));
        }
    }
    // X/Y translate natively via TySh tx/ty; W/H/Rotation drive unified text
    // geometry scale + 2x2 affine rotation when TextGeometryScale is supported.
    const bool canMoveText = idx >= 0 && g_doc->textContainerTransformCapability(static_cast<size_t>(idx)).supported;
    const bool canScaleText = idx >= 0 && PsdTextGeometryScaleEnabled(*g_doc, static_cast<size_t>(idx));
    const bool canEditBox = CanEditParagraphTextBox(li) && TextVisualEditCapability(*g_doc, static_cast<size_t>(idx)).supported;
    if (g_containerXEdit) SendMessageW(g_containerXEdit, EM_SETREADONLY, canMoveText ? FALSE : TRUE, 0);
    if (g_containerYEdit) SendMessageW(g_containerYEdit, EM_SETREADONLY, canMoveText ? FALSE : TRUE, 0);
    if (g_containerWEdit) SendMessageW(g_containerWEdit, EM_SETREADONLY, (canScaleText || canEditBox) ? FALSE : TRUE, 0);
    if (g_containerHEdit) SendMessageW(g_containerHEdit, EM_SETREADONLY, (canScaleText || canEditBox) ? FALSE : TRUE, 0);
    if (g_containerRotationEdit) SendMessageW(g_containerRotationEdit, EM_SETREADONLY, canScaleText ? FALSE : TRUE, 0);
    if (g_containerRotationTrack) EnableWindow(g_containerRotationTrack, canScaleText ? TRUE : FALSE);
    if (g_containerLockButton) {
        EnableWindow(g_containerLockButton, canScaleText ? TRUE : FALSE);
        InvalidateRect(g_containerLockButton, nullptr, FALSE);
    }
    if (g_textAlignCombo) {
        int align = li.editedJustification == 1 ? 2 : (li.editedJustification == 2 ? 1 : 0);
        SendMessageW(g_textAlignCombo, CB_SETCURSEL, align, 0);
    }

    if (li.fontChanged && li.chosenFontPs.has_value()) {
        SelectFontInCombo(*li.chosenFontPs);
    } else if (li.originalFonts.size() == 1) {
        SelectFontInCombo(li.originalFonts[0]);
    } else {
        SendMessageW(g_fontCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
        SetWindowTextW(g_fontCombo, li.originalFonts.size() > 1 ? L"(多个字体)" : L"");
    }

    if (!g_fontCatalogReady) {
        SetPsdDynamicLabelText(g_fontStatus, g_fontCatalogFailed
            ? L"字体目录不可用：文字像素修改暂不可用，请重新打开编辑器重试。"
            : L"正在后台加载系统字体；可以浏览图层。" );
        g_fontSearchName.clear();
        SetFontSearchButtonsEnabled(false);
    } else {
        UpdateFontStatusForLayer(li);
    }
    const auto capability = TextVisualEditCapability(*g_doc, static_cast<size_t>(idx));
    std::wstring featureSummary = BuildLayerFeatureSummary(li);
    if (!capability) featureSummary += L" · 内容：" + capability.reason;
    const auto moveCapability = g_doc->textContainerTransformCapability(static_cast<size_t>(idx));
    if (!moveCapability) featureSummary += L" · 移动：" + moveCapability.reason;
    else {
        const size_t moveIndex = static_cast<size_t>(idx);
        RequestTextMoveProxy(moveIndex);
        if (!TextMoveProxyCurrent(moveIndex))
            featureSummary += L" · 正在后台验证文字移动预览";
        else if (!g_textMoveProxy)
            featureSummary += L" · 移动：原始合成验证失败，需使用 Photoshop";
        else
            featureSummary += L" · 可移动文字（拖动像素预览；松开后精确合成）";
    }
    if (!PsdTextGeometryScaleEnabled(*g_doc, static_cast<size_t>(idx))) {
        featureSummary += L" · 缩放/旋转：当前文字图层受限只读";
    }
    {
        UnifiedLayerRef capabilityRef;
        capabilityRef.kind = UnifiedLayerKind::Text;
        capabilityRef.sourceIndex = static_cast<size_t>(idx);
        capabilityRef.stackIndex = li.stackIndex;
        const auto projected = DescribePsdLayerCapabilities(*g_doc, capabilityRef);
        featureSummary += std::wstring(L" · 能力：预览") + (projected.canPreview ? L"✓" : L"—") +
            L" / 提交" + (projected.canCommitEdit ? L"✓" : L"—") +
            L" / 保存" + (projected.canSavePSD ? L"✓" : L"—") +
            L" / 导出" + (projected.canExportFlattened ? L"✓" : L"—");
        if (!projected.reason.empty() && !projected.canCommitEdit) featureSummary += L"（" + projected.reason + L"）";
    }
    SetPsdDynamicLabelText(g_layerFeatureStatus, featureSummary);
    const BOOL canEdit = PsdCanMutate() ? TRUE : FALSE;
    const BOOL visualEdit = canEdit && g_fontCatalogReady && capability;
    EnableWindow(g_layerNameEdit, canEdit);
    EnableWindow(g_textEdit, visualEdit);
    EnableWindow(g_fontSearchEdit, visualEdit);
    EnableWindow(g_fontCombo, visualEdit);
    if (g_fontSizeEdit) EnableWindow(g_fontSizeEdit, visualEdit);
    if (g_fontSizeTrack) EnableWindow(g_fontSizeTrack, visualEdit);
    if (g_fontSizeMinusButton) EnableWindow(g_fontSizeMinusButton, visualEdit);
    if (g_fontSizePlusButton) EnableWindow(g_fontSizePlusButton, visualEdit);
    if (g_textColorButton) {
        EnableWindow(g_textColorButton, visualEdit);
        InvalidateRect(g_textColorButton, nullptr, FALSE);
    }
    const bool canAutoFitSingle = li.paragraphText && li.hasTextBox && visualEdit;
    if (g_textAutoFitCheck) {
        EnableWindow(g_textAutoFitCheck, canAutoFitSingle ? TRUE : FALSE);
        SendMessageW(g_textAutoFitCheck, BM_SETCHECK,
            (canAutoFitSingle && li.autoFitEnabled) ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (g_textAutoFitMinEdit) {
        const double minPt = li.autoFitMinFontSize >= 6.0
            ? li.autoFitMinFontSize
            : std::max(6.0, std::floor(li.originalFontSize * 0.85));
        SetWindowTextW(g_textAutoFitMinEdit, qiewer::psdbatch::FormatBatchFontSize(minPt).c_str());
        EnableWindow(g_textAutoFitMinEdit, (canAutoFitSingle && li.autoFitEnabled) ? TRUE : FALSE);
    }
    if (g_textAlignCombo) EnableWindow(g_textAlignCombo, visualEdit);
    for (HWND alignBtn : {g_textAlignLeftButton, g_textAlignCenterButton, g_textAlignRightButton}) {
        if (alignBtn) {
            EnableWindow(alignBtn, visualEdit);
            InvalidateRect(alignBtn, nullptr, FALSE);
        }
    }
    if (g_replaceEdit) EnableWindow(g_replaceEdit, visualEdit);
    if (g_replaceCurrentButton) EnableWindow(g_replaceCurrentButton, visualEdit);
    if (g_replaceAllButton) EnableWindow(g_replaceAllButton, visualEdit);
    if (g_renderToImageButton) EnableWindow(g_renderToImageButton, canEdit);
    if (!canEdit) SetFontSearchButtonsEnabled(false);
    EnableWindow(g_saveButton, canEdit);
    g_loadingUi = false;
    RefreshTextOverflowWarningUi();
    UpdateDirtyStatus();
}


void RefreshTextOverflowWarningUi() {
    if (!g_doc || g_selectedLayer < 0 || static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return;
    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    std::wstring originalPreview = li.originalText;
    std::replace(originalPreview.begin(), originalPreview.end(), L'\r', L' ');
    std::replace(originalPreview.begin(), originalPreview.end(), L'\n', L' ');
    if (originalPreview.size() > 28) originalPreview = originalPreview.substr(0, 28) + L"…";
    std::wstring label = L"原文字：" + originalPreview;
    if (CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) label += L"  ·  超出原框";
    SetPsdDynamicLabelText(g_textContentLabel, label);
    if (g_imagePreview && g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
}

std::wstring BuildUnifiedLayerRow(const UnifiedLayerRef& ref) {
    if (!g_doc) return {};
    std::wstring row(ref.depth * 2u, L' ');
    bool visible = true;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        visible = li.visible;
        row += L"[文字] ";
        row += li.editedName.empty() ? L"(未命名文字层)" : li.editedName;
        std::wstring preview = li.editedText;
        std::replace(preview.begin(), preview.end(), L'\r', L' ');
        std::replace(preview.begin(), preview.end(), L'\n', L' ');
        if (preview.size() > 22) preview = preview.substr(0, 22) + L"…";
        if (!preview.empty()) row += L"    " + preview;
        if (li.protectionFlags) row += L" [受保护]";
        if (!TextVisualEditCapability(*g_doc, ref.sourceIndex))
            row += L" [文字只读]";
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        visible = ii.visible;
        if (ii.curvesAdjustment) {
            row += L"[调整] ";
        } else if (ii.smartObjectEmbedded && g_doc->imageSourceReplacementCapability(ref.sourceIndex)) {
            const size_t sharedCount = SharedEmbeddedSmartObjectInstanceCount(ii);
            row += sharedCount > 1
                ? (L"[智能对象×" + std::to_wstring(sharedCount) + L"] ")
                : L"[智能对象] ";
        } else if (ii.smartObjectExternal) {
            row += L"[链接智能对象] ";
        } else if (ii.smartObject) {
            row += L"[智能对象] ";
        } else {
            row += L"[图像] ";
        }
        row += ii.editedName.empty() ? L"(未命名图层)" : ii.editedName;
        if (ii.sourceImage) row += L"  [已替换]";
        if (ii.protectionFlags) row += L" [受保护]";
    } else {
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        visible = raw.visible;
        if (ref.group) {
            row += L"[组] ";
        } else if (raw.adjustment_or_fill) {
            row += L"[调整] ";
        } else if (raw.smart_object) {
            row += L"[智能对象] ";
        } else {
            row += L"[图层] ";
        }
        row += raw.name_utf8.empty() ? L"(未命名图层)" : Utf8ToWide(raw.name_utf8);
        if (!ref.group) row += L"  [只读]";
    }
    const auto alias = g_layerAliases.find(ref.stackIndex);
    if (alias != g_layerAliases.end()) row = alias->second + L"  |  " + row;
    const auto target = g_quickTargetOverrides.find(ref.stackIndex);
    if (target != g_quickTargetOverrides.end()) row += target->second ? L" [常用]" : L" [已排除]";
    if (g_revealedLayerStack == ref.stackIndex) row += L" [定位]";
    if (ref.kind == UnifiedLayerKind::Text && ref.sourceIndex < g_doc->layerCount() &&
        g_doc->info(ref.sourceIndex).clipping != 0) {
        row += L"  [剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex) + L"]";
    } else if (ref.kind == UnifiedLayerKind::Image && ref.sourceIndex < g_doc->imageLayerCount() &&
               g_doc->imageInfo(ref.sourceIndex).clipping != 0) {
        row += L"  [剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex) + L"]";
    } else if (ref.kind == UnifiedLayerKind::Other && !ref.group &&
               ref.sourceIndex < g_doc->rawLayerCount() &&
               g_doc->rawLayerInfo(ref.sourceIndex).clipping != 0) {
        row += L"  [剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex) + L"]";
    }
    return std::wstring(visible ? L"● " : L"○ ") + row;
}

std::wstring UnifiedLayerPrimaryName(const UnifiedLayerRef& ref) {
    if (!g_doc) return {};
    std::wstring name;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        name = li.editedName.empty() ? L"(未命名文字层)" : li.editedName;
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        name = ii.editedName.empty() ? L"(未命名图层)" : ii.editedName;
    } else {
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        name = raw.name_utf8.empty() ? L"(未命名图层)" : Utf8ToWide(raw.name_utf8);
    }
    const auto alias = g_layerAliases.find(ref.stackIndex);
    if (alias != g_layerAliases.end() && !alias->second.empty()) name = alias->second + L"  |  " + name;
    return name;
}

bool UnifiedLayerRowVisible(const UnifiedLayerRef& ref);

std::wstring UnifiedLayerDetailLine(const UnifiedLayerRef& ref) {
    if (!g_doc) return {};
    std::wstring detail;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        detail = L"文字";
        {
            std::wstring preview = li.editedText;
            std::replace(preview.begin(), preview.end(), L'\r', L' ');
            std::replace(preview.begin(), preview.end(), L'\n', L' ');
            std::wstring compact;
            compact.reserve(preview.size());
            bool prevSpace = false;
            for (wchar_t ch : preview) {
                const bool isSpace = (ch == L' ' || ch == L'\t');
                if (isSpace) {
                    if (!compact.empty() && !prevSpace) compact.push_back(L' ');
                    prevSpace = true;
                } else {
                    compact.push_back(ch);
                    prevSpace = false;
                }
            }
            while (!compact.empty() && compact.back() == L' ') compact.pop_back();
            if (compact.size() > 28) compact = compact.substr(0, 28) + L"…";
            detail = compact.empty() ? L"文字：（空）" : (L"文字：" + compact);
        }
        if (li.hasLayerEffects) detail += L" · fx";
        if (li.hasPixelMask) detail += L" · 像素蒙版";
        if (li.hasVectorMask) detail += L" · 矢量蒙版";
        if (li.protectionFlags) detail += L" · 受保护";
        if (li.clipping != 0) detail += L"  ↳ 剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex);
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        detail = ii.smartObject ? L"智能对象" : (ii.adjustmentOrFill ? L"调整/填充" : L"像素图层");
        if (ii.opacity != 255) detail += L" · " + std::to_wstring((ii.opacity * 100u + 127u) / 255u) + L"%";
        if (ii.blendMode != "norm") detail += L" · " + Utf8ToWide(ii.blendMode);
        if (ii.hasLayerEffects) detail += L" · fx";
        if (ii.hasPixelMask) detail += L" · 像素蒙版";
        if (ii.hasVectorMask) detail += L" · 矢量蒙版";
        if (ii.protectionFlags) detail += L" · 受保护";
        if (ii.clipping != 0) detail += L"  ↳ 剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex);
    } else {
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        if (ref.group) detail = L"图层组";
        else if (raw.image_index && *raw.image_index < g_doc->imageLayerCount() &&
                 g_doc->imageInfo(*raw.image_index).shapeLayer) detail = L"矢量形状";
        else if (raw.adjustment_or_fill) detail = L"调整/填充";
        else if (raw.smart_object) detail = L"智能对象";
        else detail = L"图层";
        if (raw.has_layer_effects) detail += L" · fx";
        if (raw.has_pixel_mask) detail += L" · 像素蒙版";
        if (raw.has_vector_mask) detail += L" · 矢量蒙版";
        if (raw.protection_flags) detail += L" · 受保护";
        if (!ref.group) detail += L" · 只读";
        if (raw.clipping != 0) detail += L"  ↳ 剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex);
    }
    const auto target = g_quickTargetOverrides.find(ref.stackIndex);
    if (target != g_quickTargetOverrides.end()) detail += target->second ? L" · 常用" : L" · 已排除";
    if (!UnifiedLayerRowVisible(ref)) detail += L" · 已隐藏";
    if (g_revealedLayerStack == ref.stackIndex) detail += L" · 定位";
    return detail;
}

bool UnifiedLayerRowVisible(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).visible;
    if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).visible;
    return g_doc->rawLayerInfo(ref.sourceIndex).visible;
}

bool UnifiedLayerHasHiddenAncestor(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    size_t cur = ref.stackIndex;
    for (size_t guard = 0; guard < 64 && cur < g_doc->rawLayerCount(); ++guard) {
        const auto info = g_doc->rawLayerInfo(cur);
        if (!info.parent_index || *info.parent_index >= g_doc->rawLayerCount()) return false;
        cur = *info.parent_index;
        if (!g_doc->rawLayerInfo(cur).visible) return true;
    }
    return false;
}

bool UnifiedLayerIsClippingChild(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).clipping != 0;
    if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).clipping != 0;
    return g_doc->rawLayerInfo(ref.sourceIndex).clipping != 0;
}

bool UnifiedLayerHasMask(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        return li.hasPixelMask || li.hasVectorMask;
    }
    if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        return ii.hasPixelMask || ii.hasVectorMask;
    }
    const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
    return raw.has_pixel_mask || raw.has_vector_mask;
}

bool UnifiedLayerHasEffects(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).hasLayerEffects;
    if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).hasLayerEffects;
    return g_doc->rawLayerInfo(ref.sourceIndex).has_layer_effects;
}

bool UnifiedLayerHasProtection(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).protectionFlags != 0;
    if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).protectionFlags != 0;
    return g_doc->rawLayerInfo(ref.sourceIndex).protection_flags != 0;
}

bool IsUnifiedLayerReadOnly(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.group) return false;
    if (ref.kind == UnifiedLayerKind::Text) {
        if (ref.sourceIndex >= g_doc->layerCount()) return true;
        const auto& li = g_doc->info(ref.sourceIndex);
        return (li.protectionFlags & 0x80000000u) != 0 ||
            (!TextVisualEditCapability(*g_doc, ref.sourceIndex).supported &&
             !g_doc->textContainerTransformCapability(ref.sourceIndex).supported);
    }
    if (ref.kind == UnifiedLayerKind::Image) {
        if (ref.sourceIndex >= g_doc->imageLayerCount()) return true;
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        if (ii.curvesAdjustment)
            return !g_doc->imageContainerTransformCapability(ref.sourceIndex).supported;
        if (ii.emptyLayer && !ii.sourceImage) return false;
        return (ii.protectionFlags & 0x80000000u) != 0 ||
            (!g_doc->imageSourceReplacementCapability(ref.sourceIndex).supported &&
             !g_doc->imageContentTransformCapability(ref.sourceIndex).supported &&
             !g_doc->imageContainerTransformCapability(ref.sourceIndex).supported);
    }
    return true;
}

bool UnifiedLayerRowRelatedToSelection(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    std::optional<UnifiedLayerRef> selected;
    if (g_layerList) {
        const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
        if (selectedRow >= 0 && static_cast<size_t>(selectedRow) < g_unifiedLayers.size())
            selected = g_unifiedLayers[static_cast<size_t>(selectedRow)];
    }
    if (!selected || (ref.kind == selected->kind && ref.sourceIndex == selected->sourceIndex))
        return false;
    if (UnifiedLayerIsClippingChild(*selected)) {
        const auto base = FindClippingBaseStackIndex(*g_doc, selected->stackIndex);
        return base && ref.stackIndex == *base;
    }
    if (HasDeclaredAttachedChildren(*g_doc, selected->stackIndex)) {
        for (size_t s = selected->stackIndex + 1; s < g_doc->rawLayerCount(); ++s) {
            const auto raw = g_doc->rawLayerInfo(s);
            if (raw.section_type != psdtext::LayerSectionType::Content) break;
            bool clipping = false;
            if (raw.image_index && *raw.image_index < g_doc->imageLayerCount())
                clipping = g_doc->imageInfo(*raw.image_index).clipping != 0;
            else if (raw.text_index && *raw.text_index < g_doc->layerCount())
                clipping = g_doc->info(*raw.text_index).clipping != 0;
            if (!clipping) break;
            if (ref.stackIndex == s) return true;
        }
    }
    return false;
}

enum class PsdLayerRowAction : uint8_t {
    None,
    EditContent,
    ReplaceContent,
    ReplaceSource,
    AdjustContent,
    Reset,
    Import,
};

std::wstring PsdLayerActionLabel(PsdLayerRowAction action) {
    switch (action) {
        case PsdLayerRowAction::EditContent: return L"改内容";
        case PsdLayerRowAction::ReplaceContent: return L"替换";
        case PsdLayerRowAction::ReplaceSource: return L"替换源";
        case PsdLayerRowAction::AdjustContent: return L"调内容";
        case PsdLayerRowAction::Reset: return L"复位";
        case PsdLayerRowAction::Import: return L"导入…";
        default: return {};
    }
}

std::wstring PsdLayerActionDisabledReason(const UnifiedLayerRef& ref, PsdLayerRowAction action) {
    if (!g_doc) return L"没有打开的 PSD 文档";
    if (!PsdCanMutate()) return L"当前没有可信的精确预览；浏览与画布缩放仍可用，编辑已暂停";
    if (action == PsdLayerRowAction::EditContent) {
        if (ref.kind != UnifiedLayerKind::Text) return L"只有文字图层支持内容编辑";
        const auto cap = TextVisualEditCapability(*g_doc, ref.sourceIndex);
        return cap ? (g_fontCatalogReady ? std::wstring{} : L"系统字体目录尚未就绪") : cap.reason;
    }
    if (action == PsdLayerRowAction::ReplaceContent || action == PsdLayerRowAction::ReplaceSource) {
        if (ref.kind != UnifiedLayerKind::Image) return L"只有图片图层支持替换";
        const auto cap = g_doc->imageSourceReplacementCapability(ref.sourceIndex);
        return cap ? std::wstring{} : cap.reason;
    }
    if (action == PsdLayerRowAction::AdjustContent) {
        if (ref.kind != UnifiedLayerKind::Image) return L"只有图片图层支持调整容器内内容";
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        if (ii.curvesAdjustment) return L"调整图层不支持内容裁切调整";
        const auto cap = ii.containerMode == ContainerMode::Removed
            ? g_doc->imageContainerTransformCapability(ref.sourceIndex)
            : g_doc->imageContentTransformCapability(ref.sourceIndex);
        return cap ? std::wstring{} : cap.reason;
    }
    if (action == PsdLayerRowAction::Reset) {
        if (ref.kind == UnifiedLayerKind::Text) {
            const auto& li = g_doc->info(ref.sourceIndex);
            return (HasTextTranslation(li) || HasTextRasterChange(li)) ? std::wstring{} : L"当前文字层没有可复位的位置或内容修改";
        }
        if (ref.kind == UnifiedLayerKind::Image) {
            const auto& ii = g_doc->imageInfo(ref.sourceIndex);
            return ii.dirty || ii.sourceImage || ImageContainerChanged(ii) || ImageContentTransformChanged(ii)
                ? std::wstring{} : L"当前图层没有可复位的变换";
        }
        return L"当前类型不支持复位";
    }
    if (action == PsdLayerRowAction::Import) {
        if (ref.kind == UnifiedLayerKind::Image && ref.sourceIndex < g_doc->imageLayerCount() &&
            g_doc->imageInfo(ref.sourceIndex).emptyLayer) {
            const auto cap = g_doc->imageSourceReplacementCapability(ref.sourceIndex);
            return cap ? std::wstring{} : cap.reason;
        }
        return L"空图层导入需要 Part 2 的图层创建/原生写回能力；当前不会伪造内容";
    }
    return {};
}

std::vector<PsdLayerRowAction> PsdLayerRowActionsFor(const UnifiedLayerRef&) {
    // Actions already live in the inspector card below the layer list;
    // keeping rows button-free avoids duplicate chrome and row-height jumps.
    return {};
}

struct PsdLayerRowActionHit {
    PsdLayerRowAction action = PsdLayerRowAction::None;
    RECT rect{};
    bool enabled = false;
    std::wstring label;
    std::wstring reason;
};

constexpr int kLayerRowHeightLogical = 42;
constexpr int kLayerRowSelectedHeightLogical = 76;
constexpr int kLayerRowEyeGutterRightLogical = 25;
constexpr int kLayerRowContentLeftLogical = 38;

RECT BuildPsdLayerRowEyeHitRect(HWND hwnd, const RECT& rowRect) noexcept {
    const UINT dpi = PsdWorkspaceDpi(hwnd);
    const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
    const int headerH = px(kLayerRowHeightLogical);
    const int top = rowRect.top + px(1);
    const int bottom = std::min(rowRect.bottom - px(1), rowRect.top + headerH - px(1));
    return RECT{rowRect.left + px(1), top, rowRect.left + px(kLayerRowEyeGutterRightLogical), std::max(top + 1, bottom)};
}

int DesiredLayerRowHeightPx(HWND hwnd, int rowIndex, int selectedRow) noexcept {
    bool expand = false;
    if (rowIndex >= 0 && rowIndex == selectedRow && g_doc &&
        static_cast<size_t>(rowIndex) < g_unifiedLayers.size()) {
        expand = !PsdLayerRowActionsFor(g_unifiedLayers[static_cast<size_t>(rowIndex)]).empty();
    }
    return std::max(24, PsdUiPx(hwnd, expand ? kLayerRowSelectedHeightLogical : kLayerRowHeightLogical));
}

void SyncLayerListItemHeights(HWND hwnd) noexcept {
    if (!g_layerList || !IsWindow(g_layerList)) return;
    HWND dpiOwner = hwnd ? hwnd : g_hwnd;
    const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    const int count = static_cast<int>(SendMessageW(g_layerList, LB_GETCOUNT, 0, 0));
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const int desired = DesiredLayerRowHeightPx(dpiOwner, i, selectedRow);
        const LRESULT current = SendMessageW(g_layerList, LB_GETITEMHEIGHT, static_cast<WPARAM>(i), 0);
        if (current == LB_ERR || static_cast<int>(current) != desired) {
            if (!changed) SendMessageW(g_layerList, WM_SETREDRAW, FALSE, 0);
            SendMessageW(g_layerList, LB_SETITEMHEIGHT, static_cast<WPARAM>(i), desired);
            changed = true;
        }
    }
    if (changed) {
        SendMessageW(g_layerList, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(g_layerList, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_FRAME);
    }
}

bool IsPrimaryPsdLayerRowAction(PsdLayerRowAction action) noexcept {
    return action == PsdLayerRowAction::EditContent ||
        action == PsdLayerRowAction::ReplaceContent ||
        action == PsdLayerRowAction::ReplaceSource ||
        action == PsdLayerRowAction::Import;
}

std::vector<PsdLayerRowActionHit> BuildPsdLayerRowActionHits(
    const UnifiedLayerRef& ref, const RECT& rowRect) {
    std::vector<PsdLayerRowActionHit> hits;
    if (!g_doc) return hits;
    const UINT dpi = PsdWorkspaceDpi(g_hwnd);
    const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
    const bool isClipping = UnifiedLayerIsClippingChild(ref);
    const int indent = static_cast<int>(ref.depth) * px(12) + (isClipping ? px(10) : 0);
    int x = rowRect.left + px(kLayerRowContentLeftLogical) + indent;
    const int y = rowRect.top + px(46);
    const int h = std::max(18, px(21));
    const int gap = std::max(3, px(5));
    HDC dc = g_layerList ? GetDC(g_layerList) : nullptr;
    for (const auto action : PsdLayerRowActionsFor(ref)) {
        const std::wstring label = PsdLayerActionLabel(action);
        const std::wstring reason = PsdLayerActionDisabledReason(ref, action);
        int textW = px(static_cast<int>(label.size()) * 12);
        if (dc) {
            HFONT measureFont = (IsPrimaryPsdLayerRowAction(action) && g_uiSmallBoldFont)
                ? g_uiSmallBoldFont : (g_uiSmallFont ? g_uiSmallFont : g_uiFont);
            HGDIOBJ oldFont = measureFont ? SelectObject(dc, measureFont) : nullptr;
            SIZE sz{};
            if (GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &sz)) {
                textW = sz.cx;
            }
            if (oldFont) SelectObject(dc, oldFont);
        }
        const int width = std::max(px(40), textW + px(16));
        if (x + width > rowRect.right - px(8)) break;
        hits.push_back({action, RECT{x, y, x + width, y + h}, reason.empty(), label, reason});
        x += width + gap;
    }
    if (dc) ReleaseDC(g_layerList, dc);
    return hits;
}

void RunPsdLayerRowAction(const UnifiedLayerRef& ref, PsdLayerRowAction action);

void RefreshUnifiedLayerRow(UnifiedLayerKind kind, size_t sourceIndex) {
    if (!g_layerList || !g_doc) return;
    const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    for (size_t rowIndex = 0; rowIndex < g_unifiedLayers.size(); ++rowIndex) {
        const auto& ref = g_unifiedLayers[rowIndex];
        if (ref.kind != kind || ref.sourceIndex != sourceIndex) continue;
        const std::wstring row = BuildUnifiedLayerRow(ref);
        SendMessageW(g_layerList, WM_SETREDRAW, FALSE, 0);
        SendMessageW(g_layerList, LB_DELETESTRING, rowIndex, 0);
        SendMessageW(g_layerList, LB_INSERTSTRING, rowIndex, reinterpret_cast<LPARAM>(row.c_str()));
        if (selectedRow >= 0) SendMessageW(g_layerList, LB_SETCURSEL, selectedRow, 0);
        SyncLayerListItemHeights(g_hwnd);
        SendMessageW(g_layerList, WM_SETREDRAW, TRUE, 0);
        RECT item{};
        if (SendMessageW(g_layerList, LB_GETITEMRECT, rowIndex, reinterpret_cast<LPARAM>(&item)) != LB_ERR)
            InvalidateRect(g_layerList, &item, FALSE);
        else
            InvalidateRect(g_layerList, nullptr, FALSE);
        return;
    }
}

bool CanRecoverFailedPreview() {
    // Only a workspace that previously admitted a document preview and has
    // an existing recovery snapshot may escape degraded mode through history.
    return g_doc && !g_closing && g_psdReadiness == PsdWorkspaceReadiness::PreviewDegraded &&
        g_imageBasePreview.width > 0 && g_imageBasePreview.height > 0 &&
        !g_imageBasePreview.rgb.empty() &&
        ((g_textEditPending && g_pendingTextBaseline) || !g_undoHistory.empty());
}

bool CanCancelFailedTextEdit() {
    return CanRecoverFailedPreview() && g_textEditPending && g_pendingTextBaseline;
}

void RestoreReadinessForPreviewRecovery() {
    // A recovery snapshot is installed before the normal history reload
    // re-requests its preview. Any new failure goes through the same gate.
    g_psdReadiness = PsdWorkspaceReadiness::PreviewReady;
    g_psdDocumentViewportReady = true;
    g_imagePreviewSourceNote.clear();
    g_imageStackApproxNote.clear();
    SetPsdOperationStatus(L"已恢复修改前的状态，正在刷新预览。");
}

bool SessionDirty() {
    if (!g_doc) return false;
    // Saved state is a revision marker, not a destructive reset. This keeps the
    // entire operation history alive after Save PSD while still making exit
    // decisions against the last saved node.
    return g_textEditPending || g_currentRevision != g_savedRevision;
}

void UpdateDirtyStatus() {
    std::wstring text = L"已保存";
    if (g_textEditPending) {
        text = L"文字修改待确定";
    } else if (g_doc && g_currentRevision != g_savedRevision) {
        text = L"有未保存修改";
    }
    const bool allowActions = PsdCanMutate();
    const bool allowRecovery = CanRecoverFailedPreview();
    if (g_dirtyStatus) SetWindowTextW(g_dirtyStatus, text.c_str());
    if (g_saveOriginalButton) EnableWindow(g_saveOriginalButton,
        (allowActions && !g_textEditPending && SessionDirty()) ? TRUE : FALSE);
    if (g_saveButton) EnableWindow(g_saveButton, (allowActions && !g_textEditPending) ? TRUE : FALSE);
    if (g_undoButton) EnableWindow(g_undoButton,
        ((allowActions && (g_textEditPending || !g_undoHistory.empty())) || allowRecovery) ? TRUE : FALSE);
    if (g_redoButton) EnableWindow(g_redoButton,
        (allowActions && !g_textEditPending && !g_redoHistory.empty()) ? TRUE : FALSE);
    if (g_textConfirmButton) EnableWindow(g_textConfirmButton, (allowActions && g_textEditPending) ? TRUE : FALSE);
    if (g_textCancelButton) EnableWindow(g_textCancelButton,
        ((allowActions && g_textEditPending) || CanCancelFailedTextEdit()) ? TRUE : FALSE);
    if (g_imageResetButton && g_editorMode == 0) {
        bool canResetText = false;
        if (allowActions && g_doc && g_selectedLayer >= 0 &&
            static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
            const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
            canResetText = HasTextTranslation(li);
        }
        EnableWindow(g_imageResetButton, canResetText ? TRUE : FALSE);
    }
    if (g_imagePreview) InvalidateRect(g_imagePreview,&g_rightPanelRect,FALSE);
}

// Keep ordinary operation feedback in the PSD workspace status surface. Save
// copy also notifies the host, whose existing toast is the canonical feedback
// for that cross-window operation; export has no host result message and uses
// this status directly instead of opening a blocking success dialog.
void UpdatePsdWorkspaceReadinessUiState() {
    const BOOL browseReady = PsdCanBrowse() ? TRUE : FALSE;
    const BOOL editReady = PsdCanMutate() ? TRUE : FALSE;
    for (HWND control : {g_toolSelectMoveButton, g_toolBatchButton, g_layerList,
                         g_layerFilterButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit,
                         g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton}) {
        if (control) EnableWindow(control, browseReady);
    }
    if (g_moreCommandsButton) EnableWindow(g_moreCommandsButton, editReady);
    if (g_fitViewButton) EnableWindow(g_fitViewButton, browseReady);
    if (g_saveOriginalButton) EnableWindow(g_saveOriginalButton, editReady);
    if (g_saveButton) EnableWindow(g_saveButton, editReady);
    if (g_imageExportButton) EnableWindow(g_imageExportButton, editReady);

    // Keep the document navigable while its first composite is being prepared,
    // but do not expose controls that could mutate the document before the
    // preview worker has switched to its own immutable document snapshot.
    if (!editReady) {
        for (HWND control : {
                 g_layerNameEdit, g_textEdit, g_fontSearchEdit, g_fontCombo,
                 g_fontSizeEdit, g_fontSizeTrack, g_fontSizeMinusButton, g_fontSizePlusButton,
                 g_textColorButton, g_textAlignCombo,
                 g_textAlignLeftButton, g_textAlignCenterButton, g_textAlignRightButton,
                 g_imageNameEdit, g_imagePathEdit, g_imageChooseButton, g_imageExportBitmapButton,
                 g_imageFitCombo, g_imageScaleTrack, g_imageScaleEdit, g_imageRotationTrack, g_containerRotationTrack, g_imageResetButton,
                 g_imageExportButton,
                 g_containerAdjustButton, g_containerRemoveButton,
                 g_containerRestoreButton, g_containerXEdit, g_containerYEdit,
                 g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                 g_containerLockButton, g_imageOffsetXEdit, g_imageOffsetYEdit,
                 g_imageRotationEdit, g_renderToImageButton,
                 g_replaceEdit, g_replaceCurrentButton, g_replaceAllButton,
                 g_batchSearchEdit, g_batchFilterCombo, g_batchNewContentEdit,
                 g_batchChooseImageButton, g_batchStageButton,
                 g_batchCancelButton, g_batchConfirmButton, g_batchPackageButton, g_batchList}) {
            if (control) EnableWindow(control, FALSE);
        }
    }

    UpdateDirtyStatus();
    if (g_imagePreview) {
        InvalidateRect(g_imagePreview, &g_leftPanelRect, FALSE);
        InvalidateRect(g_imagePreview, &g_rightPanelRect, FALSE);
        InvalidateRect(g_imagePreview, &g_bottomPanelRect, FALSE);
    }
}

bool g_psdSelectionLayoutDeferred = false;

void RefreshPsdInspectorLayout() {
    if (!g_psdSelectionLayoutDeferred && g_hwnd && IsWindow(g_hwnd) && !g_closing &&
        g_psdReadiness != PsdWorkspaceReadiness::Closing) {
        Layout(g_hwnd);
    }
}

void SetPsdDynamicLabelText(HWND control, const std::wstring& text) {
    if (!control) return;
    if (GetWindowTextString(control) == text) return;
    SetWindowTextW(control, text.c_str());
    InvalidateRect(control, nullptr, FALSE);
    if (IsWindowVisible(control) || control == g_fontStatus) {
        RefreshPsdInspectorLayout();
    } else if (control == g_infoLabel && g_imagePreview &&
               PsdPanelRectVisible(g_inspectorStatusRect)) {
        InvalidateRect(g_imagePreview, &g_inspectorStatusRect, FALSE);
    }
}

void SetPsdOperationStatus(const std::wstring& text) {
    if (!g_infoLabel) return;
    SetPsdDynamicLabelText(g_infoLabel, text);
}

bool UnifiedLayerMatchesSearch(const UnifiedLayerRef& ref, const std::wstring& rawQuery) {
    if (!g_doc || rawQuery.empty()) return true;
    const std::wstring q = Lower(rawQuery);
    std::wstring hay;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        hay = li.editedName + L"\n" + li.originalName + L"\n" + li.editedText;
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        hay = ii.editedName + L"\n" + ii.originalName + L"\n" + ii.smartObjectFilename + L"\n" + ii.replacementPath;
    } else {
        hay = Utf8ToWide(g_doc->rawLayerInfo(ref.sourceIndex).name_utf8);
    }
    const auto alias = g_layerAliases.find(ref.stackIndex);
    if (alias != g_layerAliases.end()) hay += L"\n" + alias->second;
    return Lower(std::move(hay)).find(q) != std::wstring::npos;
}

std::optional<UnifiedLayerRef> CurrentUnifiedSelectionRef() {
    if (!g_layerList) return std::nullopt;
    const int row = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    if (row < 0 || static_cast<size_t>(row) >= g_unifiedLayers.size()) return std::nullopt;
    return g_unifiedLayers[static_cast<size_t>(row)];
}

bool CurrentSelectionHasClippingChildren() {
    if (!g_doc) return false;
    const auto ref = CurrentUnifiedSelectionRef();
    if (!ref) return false;
    size_t stackIndex = 0;
    if (ref->kind == UnifiedLayerKind::Text) {
        if (ref->sourceIndex >= g_doc->layerCount()) return false;
        const auto& li = g_doc->info(ref->sourceIndex);
        if (li.clipping != 0) return false;
        stackIndex = li.stackIndex;
    } else if (ref->kind == UnifiedLayerKind::Image) {
        if (ref->sourceIndex >= g_doc->imageLayerCount()) return false;
        const auto& ii = g_doc->imageInfo(ref->sourceIndex);
        if (ii.clipping != 0) return false;
        stackIndex = ii.stackIndex;
    } else {
        return false;
    }
    return HasDeclaredAttachedChildren(*g_doc, stackIndex);
}

// Classification is conservative; this is a view predicate, never permission
// to edit. Actual mutation/save gates still consult the existing capabilities.
struct LayerViewTraits {
    bool visible = false;
    bool restricted = true;
};

LayerViewTraits DescribeLayerForView(const UnifiedLayerRef& ref) {
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        return {li.visible, !TextVisualEditCapability(*g_doc, ref.sourceIndex)};
    }
    if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        const bool supported = g_doc->imageSourceReplacementCapability(ref.sourceIndex) ||
            g_doc->imageContainerTransformCapability(ref.sourceIndex) ||
            g_doc->imageContentTransformCapability(ref.sourceIndex);
        return {ii.visible, !supported};
    }
    const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
    return {raw.visible, true};
}

bool UnifiedLayerMatchesView(const UnifiedLayerRef& ref) {
    switch (g_layerView) {
        case LayerViewFilter::All: return true;
        case LayerViewFilter::Text: return ref.kind == UnifiedLayerKind::Text;
        case LayerViewFilter::Image: return ref.kind == UnifiedLayerKind::Image;
        case LayerViewFilter::Quick: {
            const auto override = g_quickTargetOverrides.find(ref.stackIndex);
            if (override != g_quickTargetOverrides.end()) return override->second;
            if (ref.kind == UnifiedLayerKind::Other) return false;
            const auto traits = DescribeLayerForView(ref);
            return traits.visible && !traits.restricted;
        }
        case LayerViewFilter::Smart:
            return ref.kind == UnifiedLayerKind::Image ? g_doc->imageInfo(ref.sourceIndex).smartObject :
                ref.kind == UnifiedLayerKind::Other && g_doc->rawLayerInfo(ref.sourceIndex).smart_object;
        case LayerViewFilter::Restricted: return DescribeLayerForView(ref).restricted;
        case LayerViewFilter::Protected:
            if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).protectionFlags != 0;
            if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).protectionFlags != 0;
            return g_doc->rawLayerInfo(ref.sourceIndex).protection_flags != 0;
    }
    return false;
}

bool SameUnifiedLayer(const UnifiedLayerRef& a, const UnifiedLayerRef& b) {
    return a.kind == b.kind && a.sourceIndex == b.sourceIndex;
}

void ApplyLayerFilterPreserveSelection(bool activateFallback = true) {
    if (!g_layerList || !g_doc) return;
    const auto previous = CurrentUnifiedSelectionRef();
    if (activateFallback && !g_textEditPending) FinishPsdImageInteraction();
    SendMessageW(g_layerList, WM_SETREDRAW, FALSE, 0);
    const std::wstring query = g_layerSearchEdit ? GetWindowTextString(g_layerSearchEdit) : std::wstring{};
    g_unifiedLayers.clear();
    SendMessageW(g_layerList, LB_RESETCONTENT, 0, 0);
    int collapsedDepth = -1;
    // Search and typed filters traverse the complete index even when an
    // ancestor is collapsed. Only the unsearched complete tree folds groups.
    const bool respectCollapse = g_layerView == LayerViewFilter::All && query.empty();
    int wanted = -1;
    for (const auto& ref : g_allUnifiedLayers) {
        const bool pending = g_textEditPending && ref.kind == UnifiedLayerKind::Text &&
            ref.sourceIndex == g_pendingTextLayerIndex;
        const bool revealed = g_revealedLayerStack == ref.stackIndex;
        if (collapsedDepth >= 0 && static_cast<int>(ref.depth) <= collapsedDepth) collapsedDepth = -1;
        const bool collapsed = respectCollapse && collapsedDepth >= 0;
        if (!pending && !revealed && (collapsed || !UnifiedLayerMatchesSearch(ref, query) ||
            !UnifiedLayerMatchesView(ref))) continue;
        if (pending || (!g_textEditPending && previous && SameUnifiedLayer(ref, *previous)))
            wanted = static_cast<int>(g_unifiedLayers.size());
        g_unifiedLayers.push_back(ref);
        const std::wstring row = BuildUnifiedLayerRow(ref);
        SendMessageW(g_layerList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (respectCollapse && !collapsed && ref.group && g_collapsedGroupStackIndices.count(ref.stackIndex))
            collapsedDepth = static_cast<int>(ref.depth);
    }
    if (wanted < 0 && activateFallback && !g_textEditPending && !g_unifiedLayers.empty()) {
        wanted = 0;
        for (size_t i = 0; i < g_unifiedLayers.size(); ++i) {
            if (g_unifiedLayers[i].kind != UnifiedLayerKind::Other) { wanted = static_cast<int>(i); break; }
        }
    }
    SendMessageW(g_layerList, LB_SETCURSEL, wanted, 0);
    g_layerHoverRow = -1;
    g_layerHoverActionIndex = -1;
    g_layerHoverEyeRow = -1;
    SyncLayerListItemHeights(g_hwnd);
    SendMessageW(g_layerList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_layerList, nullptr, FALSE);
    if (activateFallback && !g_textEditPending) {
        if (wanted >= 0) {
            const auto ref = g_unifiedLayers[static_cast<size_t>(wanted)];
            if (!previous || !SameUnifiedLayer(ref, *previous)) SelectUnifiedLayerByRef(ref);
        } else {
            SetEditorMode(2);
            SetPsdDynamicLabelText(g_layerFeatureStatus, L"没有匹配的图层；可切换完整图层或修改搜索条件。");
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
        }
    }
}

// Persist only presentation state and only for the exact source file version.
// An externally changed or replaced PSD never inherits a raw-index mapping.
std::string LayerViewPreferenceIdentity() {
    if (!g_openIdentity.valid || !g_openIdentity.hasStableFileId ||
        !g_openIdentity.hasChangeTime) return {};
    return fasticc::FileIdentityFingerprintString(g_openIdentity) + ":" +
        std::to_string(g_openIdentity.changeTime);
}

std::filesystem::path LayerViewPreferencePath(const std::string& identity) {
    if (identity.empty() || identity.size() > 256u) return {};
    std::wstring name(identity.begin(), identity.end());
    for (auto& c : name) {
        if (c == L':') c = L'_';
        else if ((c < L'0' || c > L'9') && c != L'-') return {};
    }
    wchar_t local[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, local)))
        return {};
    return std::filesystem::path(local) / L"Qiewer" / L"PsdQuickEditLayerViews" / (name + L".view");
}

void LoadLayerViewPreferences() {
    if (!g_doc || PsdControlledGuiValidationMode()) return;
    try {
        const auto identity = LayerViewPreferenceIdentity();
        const auto path = LayerViewPreferencePath(identity);
        if (path.empty()) return;
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) return;
        const auto size = static_cast<std::streamoff>(file.tellg());
        if (size < 0 || size > static_cast<std::streamoff>(qiewer::psdedit::kLayerPreferenceMaxBytes))
            return;
        std::string bytes(static_cast<size_t>(size), '\0');
        file.seekg(0);
        if (!bytes.empty() && !file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return;
        const auto prefs = qiewer::psdedit::DecodeLayerViewPreferences(bytes, identity, g_doc->rawLayerCount());
        if (!prefs) {
            fasticc::AppendDiagnosticLog(L"PSD_LAYER_VIEW", L"Stored layer view configuration rejected.");
            return;
        }
        std::unordered_map<size_t, bool> overrides;
        std::unordered_map<size_t, std::wstring> aliases;
        for (const auto& [index, pref] : *prefs) {
            if (pref.target != -1) overrides.emplace(index, pref.target == 1);
            if (!pref.alias.empty()) {
                auto alias = Utf8ToWide(pref.alias);
                if (alias.size() > 128u || WideToUtf8(alias) != pref.alias) return;
                aliases.emplace(index, std::move(alias));
            }
        }
        g_quickTargetOverrides = std::move(overrides);
        g_layerAliases = std::move(aliases);
        g_layerViewPreferencesDirty = false;
    } catch (...) {
        fasticc::AppendDiagnosticLog(L"PSD_LAYER_VIEW", L"Unable to restore layer view configuration.");
    }
}

// Use the existing file publication authority. A path is never sufficient
// permission to delete a stage or overwrite a concurrently replaced record.
bool PublishLayerViewPreferences(const std::filesystem::path& path, const std::string& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    const auto expected = fasticc::QueryFileIdentity(path.wstring(), false);
    const auto stage = path.wstring() + L".stage-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64());
    HANDLE file = CreateFileW(stage.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
        FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD count = static_cast<DWORD>(bytes.size());
    const bool complete = WriteFile(file, bytes.data(), count, &written, nullptr) &&
        written == count && FlushFileBuffers(file);
    const auto identity = complete ? fasticc::QueryFileHandleIdentity(file) : fasticc::FileIdentityRecord{};
    if (!complete || !identity.valid || !identity.hasStableFileId || identity.fileSize != bytes.size()) {
        FILE_DISPOSITION_INFO remove{};
        remove.DeleteFile = TRUE;
        SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
        CloseHandle(file);
        return false;
    }
    CloseHandle(file);
    const auto published = expected.valid
        ? fasticc::FileCommitTransaction::ReplaceSource(path.wstring(), stage, &expected, false, &identity)
        : fasticc::FileCommitTransaction::PublishNew(stage, path.wstring(), &identity);
    if (published.committed && !published.publicationUnknown) return true;
    if (!published.publicationUnknown && published.recoveryPath.empty()) {
        const auto& retained = published.retainedStagedIdentity.valid
            ? published.retainedStagedIdentity : identity;
        fasticc::FileCommitTransaction::DeleteOwnedFile(stage, retained);
    }
    return false;
}

void SaveLayerViewPreferences() {
    if (!g_layerViewPreferencesDirty || !g_doc) return;
    if (PsdControlledGuiValidationMode()) {
        // Controlled GUI tests must not write to the actual user's profile.
        g_layerViewPreferencesDirty = false;
        return;
    }
    try {
        const auto identity = LayerViewPreferenceIdentity();
        const auto path = LayerViewPreferencePath(identity);
        qiewer::psdedit::LayerViewPreferences prefs;
        for (const auto& [index, include] : g_quickTargetOverrides)
            prefs[index].target = include ? 1 : 0;
        for (const auto& [index, alias] : g_layerAliases)
            prefs[index].alias = WideToUtf8(alias);
        const auto encoded = qiewer::psdedit::EncodeLayerViewPreferences(
            identity, g_doc->rawLayerCount(), prefs);
        if (!path.empty() && encoded && PublishLayerViewPreferences(path, *encoded)) {
            g_layerViewPreferencesDirty = false;
            return;
        }
    } catch (...) {}
    fasticc::AppendDiagnosticLog(L"PSD_LAYER_VIEW", L"Layer view configuration could not be saved.");
    SetPsdOperationStatus(L"图层别名/分类未能保存到本地配置；当前会话仍保留，PSD 内容不受影响。");
}

void SetQuickLayerTarget(const UnifiedLayerRef& ref, std::optional<bool> include) {
    if (!PsdCanBrowse() || g_textEditPending) return;
    if (include) g_quickTargetOverrides[ref.stackIndex] = *include;
    else g_quickTargetOverrides.erase(ref.stackIndex);
    g_layerViewPreferencesDirty = true;
    g_revealedLayerStack.reset();
    ApplyLayerFilterPreserveSelection(true);
    SaveLayerViewPreferences();
}

size_t ReplaceLiteralAll(std::wstring& value, const std::wstring& needle, const std::wstring& replacement) {
    if (needle.empty()) return 0;
    size_t count = 0;
    size_t pos = 0;
    while ((pos = value.find(needle, pos)) != std::wstring::npos) {
        value.replace(pos, needle.size(), replacement);
        pos += replacement.size();
        ++count;
    }
    return count;
}

void ReplaceTextFromSearch(bool replaceAllLayers) {
    if (!PsdCanMutate() || !g_doc || !g_layerSearchEdit || !g_replaceEdit) return;
    if (!g_fontCatalogReady) { SetPsdOperationStatus(L"系统字体尚未就绪，暂不能替换文字。"); return; }
    const std::wstring needle = GetWindowTextString(g_layerSearchEdit);
    const std::wstring replacement = GetWindowTextString(g_replaceEdit);
    if (needle.empty()) return;
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        if (!replaceAllLayers && static_cast<int>(i) != g_selectedLayer) continue;
        const auto& li = g_doc->info(i);
        if (li.editedText.find(needle) == std::wstring::npos) continue;
        const auto capability = TextVisualEditCapability(*g_doc, i);
        if (!capability) {
            SetPsdOperationStatus(L"未执行查找替换：" + li.editedName + L" · " + capability.reason);
            return;
        }
    }
    if (g_textEditPending) ConfirmPendingTextEdit();
    auto baseline = SnapshotPsdDocument();
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建替换操作的撤销快照，本次替换未应用。");
        return;
    }
    StoreCurrentLayerEdits();

    size_t changedLayers = 0;
    if (replaceAllLayers) {
        for (size_t i = 0; i < g_doc->layerCount(); ++i) {
            auto& li = g_doc->info(i);
            std::wstring text = li.editedText;
            if (!ReplaceLiteralAll(text, needle, replacement)) continue;
            li.editedText = std::move(text);
            RecomputeTextLayerDirty(li);
            ++changedLayers;
        }
    } else if (g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        std::wstring text = li.editedText;
        if (ReplaceLiteralAll(text, needle, replacement)) {
            li.editedText = std::move(text);
            RecomputeTextLayerDirty(li);
            ++changedLayers;
        }
    }

    const bool committed = CommitOperationFromBaseline(
        std::move(baseline), changedLayers ? L"查找替换文字" : L"确认文字修改");
    if (!committed) return;
    g_loadingUi = true;
    if (g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const std::wstring restored = PsdTextToEditControl(
            g_doc->info(static_cast<size_t>(g_selectedLayer)).editedText);
        SetWindowTextW(g_textEdit, restored.c_str());
    }
    g_loadingUi = false;
    ApplyLayerFilterPreserveSelection(true);
    RefreshTextOverflowWarningUi();
    UpdateDirtyStatus();
    ScheduleExactPreviewAsync();
}

void RefreshUnifiedLayerRowsPreserveSelection() {
    if (!g_layerList || !g_doc) return;
    const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    SendMessageW(g_layerList, WM_SETREDRAW, FALSE, 0);
    for (size_t rowIndex = 0; rowIndex < g_unifiedLayers.size(); ++rowIndex) {
        const std::wstring row = BuildUnifiedLayerRow(g_unifiedLayers[rowIndex]);
        SendMessageW(g_layerList, LB_DELETESTRING, rowIndex, 0);
        SendMessageW(g_layerList, LB_INSERTSTRING, rowIndex, reinterpret_cast<LPARAM>(row.c_str()));
    }
    if (selectedRow >= 0 && static_cast<size_t>(selectedRow) < g_unifiedLayers.size()) {
        SendMessageW(g_layerList, LB_SETCURSEL, selectedRow, 0);
    }
    SyncLayerListItemHeights(g_hwnd);
    SendMessageW(g_layerList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_layerList, nullptr, FALSE);
}

std::vector<UnifiedLayerRef> BuildUnifiedLayerRefs(const ITextDocument& document) {
    std::vector<UnifiedLayerRef> refs;
    refs.reserve(document.rawLayerCount());
    std::vector<unsigned> depth(document.rawLayerCount());
    for (size_t rawIndex = document.rawLayerCount(); rawIndex-- > 0;) {
        const auto raw = document.rawLayerInfo(rawIndex);
        if (raw.section_type == psdtext::LayerSectionType::GroupEnd) continue;
        if (raw.parent_index) depth[rawIndex] = depth[*raw.parent_index] + 1;
        UnifiedLayerRef ref;
        ref.stackIndex = raw.stack_index;
        ref.depth = depth[rawIndex];
        const bool isGroup = raw.section_type == psdtext::LayerSectionType::GroupOpen ||
                             raw.section_type == psdtext::LayerSectionType::GroupClosed;
        ref.group = isGroup;
        if (isGroup) {
            ref.kind = UnifiedLayerKind::Other;
            ref.sourceIndex = rawIndex;
        } else if (raw.text_index && *raw.text_index < document.layerCount()) {
            ref.kind = UnifiedLayerKind::Text;
            ref.sourceIndex = *raw.text_index;
        } else if (raw.image_index && *raw.image_index < document.imageLayerCount() &&
                   ImageLayerVisibleInUnifiedPanel(document.imageInfo(*raw.image_index))) {
            ref.kind = UnifiedLayerKind::Image;
            ref.sourceIndex = *raw.image_index;
        } else {
            ref.kind = UnifiedLayerKind::Other;
            ref.sourceIndex = rawIndex;
        }
        refs.push_back(ref);
    }
    return refs;
}

void SelectUnifiedLayerByRef(const UnifiedLayerRef& requested) {
    if (!g_doc || g_textEditPending) return;
    // Resolve synthetic history refs and batch refs back to the complete index
    // before any list rebuild invalidates a reference or loses its stack identity.
    const auto actual = std::find_if(g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
        [&](const UnifiedLayerRef& ref) { return SameUnifiedLayer(ref, requested); });
    if (actual == g_allUnifiedLayers.end()) return;
    const auto ref = *actual;
    if (g_previewDragging || g_previewDragFramePending || g_previewScaleFramePending ||
        g_imageInteractionBaseline)
        FinishPsdImageInteraction();
    auto findRow = [&]() {
        return std::find_if(g_unifiedLayers.begin(), g_unifiedLayers.end(),
            [&](const UnifiedLayerRef& row) { return SameUnifiedLayer(row, ref); });
    };
    if (g_revealedLayerStack && *g_revealedLayerStack != ref.stackIndex) {
        g_revealedLayerStack.reset();
        ApplyLayerFilterPreserveSelection(false);
    }
    auto row = findRow();
    if (row == g_unifiedLayers.end()) {
        g_revealedLayerStack = ref.stackIndex;
        ApplyLayerFilterPreserveSelection(false);
        row = findRow();
    }
    if (row == g_unifiedLayers.end()) return;
    const auto rowIndex = static_cast<WPARAM>(row - g_unifiedLayers.begin());
    StoreCurrentPsdInspectorEdits();
    const int sourceIndex = static_cast<int>(ref.sourceIndex);
    const int selectedText = ref.kind == UnifiedLayerKind::Text ? sourceIndex : -1;
    const int selectedImage = ref.kind == UnifiedLayerKind::Image ? sourceIndex : -1;
    const bool outlineChanged = selectedText != g_selectedLayer || selectedImage != g_selectedImageLayer;
    g_editorMode = selectedText >= 0 ? 0 : (selectedImage >= 0 ? 1 : 2);
    g_selectedLayer = selectedText;
    g_selectedImageLayer = selectedImage;
    if (outlineChanged || selectedImage < 0) {
        g_imageContentAdjustMode = false;
        if (g_containerAdjustButton) SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
    }
    if (outlineChanged && g_imagePreview) {
        // The list notification has already selected its native row. Present
        // the new outline before any list scrolling or inspector work.
        InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
    }
    if (SendMessageW(g_layerList, LB_GETCURSEL, 0, 0) != static_cast<LRESULT>(rowIndex))
        SendMessageW(g_layerList, LB_SETCURSEL, rowIndex, 0);
    SyncLayerListItemHeights(g_hwnd);
    const int top = static_cast<int>(SendMessageW(g_layerList, LB_GETTOPINDEX, 0, 0));
    RECT item{}, client{};
    if (static_cast<int>(rowIndex) < top ||
        (SendMessageW(g_layerList, LB_GETITEMRECT, rowIndex, reinterpret_cast<LPARAM>(&item)) != LB_ERR &&
         GetClientRect(g_layerList, &client) && item.bottom > client.bottom))
        SendMessageW(g_layerList, LB_SETTOPINDEX, rowIndex, 0);

    {
        struct DeferInspectorLayout {
            const bool previous = g_psdSelectionLayoutDeferred;
            DeferInspectorLayout() { g_psdSelectionLayoutDeferred = true; }
            ~DeferInspectorLayout() { g_psdSelectionLayoutDeferred = previous; }
        } deferLayout;
        if (selectedText >= 0) {
            LoadLayerIntoUi(selectedText);
        } else if (selectedImage >= 0) {
            LoadImageLayerIntoUi(selectedImage);
        } else if (ref.group) {
            LoadGroupLayerIntoUi(ref);
        } else {
            const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
            const std::wstring reason = raw.adjustment_or_fill
                ? L"调整/填充层：原样保留，请使用 Photoshop 修改。"
                : L"当前图层不支持安全快速编辑，原样保留；请使用 Photoshop 修改。";
            SetPsdDynamicLabelText(g_layerFeatureStatus, reason);
        }
        if (g_layerAliasEdit) {
            const bool wasLoading = g_loadingUi;
            g_loadingUi = true;
            const auto alias = g_layerAliases.find(ref.stackIndex);
            SetWindowTextW(g_layerAliasEdit, alias == g_layerAliases.end() ? L"" : alias->second.c_str());
            g_loadingUi = wasLoading;
        }
    }
    RefreshPsdInspectorLayout();
    if (g_imagePreview) {
        if (outlineChanged && g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top)
            InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
        if (g_rightPropertiesRect.right > g_rightPropertiesRect.left && g_rightPropertiesRect.bottom > g_rightPropertiesRect.top)
            InvalidateRect(g_imagePreview, &g_rightPropertiesRect, FALSE);
    }
}

std::optional<UnifiedLayerRef> HitTestWorkspaceLayer(double canvasX, double canvasY) {
    return HitTestWorkspaceLayerImpl(canvasX, canvasY, {}, nullptr);
}

std::optional<UnifiedLayerRef> HitTestWorkspaceLayerImpl(
    double canvasX, double canvasY,
    std::span<const size_t> skipStackIndices,
    bool* outTextBoxGap) {
    if (outTextBoxGap) *outTextBoxGap = false;
    if (!g_doc) return std::nullopt;
    // S1b: query the S3 ViewportScene real Alpha + mask + clipping stack first.
    if (const auto scene = ResolveActiveViewportScene()) {
        qiewer::psdedit::ViewportHitTestOptions options;
        options.alphaThreshold = 10;
        if (g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
            options.selectedTextRecordIndex = g_doc->info(static_cast<size_t>(g_selectedLayer)).stackIndex;
        }
        options.skipRecordIndices = skipStackIndices;
        options.outHitTextBoxGap = outTextBoxGap;
        const auto hitRecord = qiewer::psdedit::HitTestViewportScene(*scene, canvasX, canvasY, options);
        if (!hitRecord) return std::nullopt;
        for (const auto& ref : g_allUnifiedLayers) {
            if (!ref.group && ref.kind != UnifiedLayerKind::Other && ref.stackIndex == *hitRecord)
                return ref;
        }
        return std::nullopt;
    }
    const auto isSkipped = [&](size_t stackIndex) -> bool {
        return std::ranges::find(skipStackIndices, stackIndex) != skipStackIndices.end();
    };
    const auto ancestorsVisible = [&](size_t stackIndex) -> bool {
        if (stackIndex >= g_doc->rawLayerCount()) return false;
        auto parent = g_doc->rawLayerInfo(stackIndex).parent_index;
        while (parent && *parent < g_doc->rawLayerCount()) {
            const auto pinfo = g_doc->rawLayerInfo(*parent);
            if (!pinfo.visible) return false;
            parent = pinfo.parent_index;
        }
        return true;
    };
    const auto ancestorSkipped = [&](size_t stackIndex) -> bool {
        if (stackIndex >= g_doc->rawLayerCount()) return false;
        auto parent = g_doc->rawLayerInfo(stackIndex).parent_index;
        while (parent && *parent < g_doc->rawLayerCount()) {
            if (isSkipped(*parent)) return true;
            parent = g_doc->rawLayerInfo(*parent).parent_index;
        }
        return false;
    };
    for (const auto& ref : g_allUnifiedLayers) {
        if (isSkipped(ref.stackIndex) || ancestorSkipped(ref.stackIndex)) continue;
        if (!ancestorsVisible(ref.stackIndex)) continue;
        if (ref.kind == UnifiedLayerKind::Image) {
            if (ref.sourceIndex >= g_doc->imageLayerCount()) continue;
            const auto& ii = g_doc->imageInfo(ref.sourceIndex);
            if (!ii.visible || ii.curvesAdjustment) continue;
            const RectD footprint = ExactLayerFootprint(ii);
            if (!footprint.contains(canvasX, canvasY)) continue;

            if (ii.hasPixelMask) {
                const auto mask = g_doc->originalImageMask(ref.sourceIndex);
                if (mask.has_value()) {
                    uint8_t mVal = mask->default_value;
                    const int ix = static_cast<int>(std::floor(canvasX));
                    const int iy = static_cast<int>(std::floor(canvasY));
                    if (ix >= mask->left && ix < mask->right && iy >= mask->top && iy < mask->bottom) {
                        const int mw = mask->right - mask->left;
                        if (mw > 0) {
                            const size_t midx = static_cast<size_t>((iy - mask->top) * mw + (ix - mask->left));
                            if (midx < mask->alpha.size()) {
                                mVal = mask->alpha[midx];
                            }
                        }
                    }
                    if (mVal < 10) continue;
                }
            }

            if (ii.pendingRaster.has_value()) {
                const auto& pr = *ii.pendingRaster;
                const int px = static_cast<int>(std::floor(canvasX)) - ii.left;
                const int py = static_cast<int>(std::floor(canvasY)) - ii.top;
                if (px >= 0 && px < static_cast<int>(pr.width) && py >= 0 && py < static_cast<int>(pr.height)) {
                    const size_t pidx = static_cast<size_t>(py * pr.width + px) * 4;
                    if (pidx + 3 < pr.rgba.size()) {
                        if (pr.rgba[pidx + 3] < 10) continue;
                        return ref;
                    }
                }
            } else if (ii.sourceImage != nullptr) {
                const auto cf = CurrentImageContentFrame(ii);
                if (canvasX >= cf.x && canvasX < cf.x + cf.width && canvasY >= cf.y && canvasY < cf.y + cf.height &&
                    cf.width > 0.0 && cf.height > 0.0 && ii.sourceImage->width > 0 && ii.sourceImage->height > 0) {
                    const double u = (canvasX - cf.x) / cf.width;
                    const double v = (canvasY - cf.y) / cf.height;
                    const int sx = std::clamp(static_cast<int>(u * ii.sourceImage->width), 0, static_cast<int>(ii.sourceImage->width - 1));
                    const int sy = std::clamp(static_cast<int>(v * ii.sourceImage->height), 0, static_cast<int>(ii.sourceImage->height - 1));
                    const size_t sidx = static_cast<size_t>(sy * ii.sourceImage->width + sx) * 4;
                    if (sidx + 3 < ii.sourceImage->rgba.size()) {
                        if (ii.sourceImage->rgba[sidx + 3] < 10) continue;
                        return ref;
                    }
                }
            } else {
                const auto raster = g_doc->originalImageRaster(ref.sourceIndex);
                if (raster.has_value()) {
                    const int px = static_cast<int>(std::floor(canvasX)) - ii.left;
                    const int py = static_cast<int>(std::floor(canvasY)) - ii.top;
                    if (px >= 0 && px < static_cast<int>(raster->width) && py >= 0 && py < static_cast<int>(raster->height)) {
                        const size_t pidx = static_cast<size_t>(py * raster->width + px) * 4;
                        if (pidx + 3 < raster->rgba.size()) {
                            if (raster->rgba[pidx + 3] < 10) continue;
                            return ref;
                        }
                    }
                }
            }
        } else if (ref.kind == UnifiedLayerKind::Text) {
            if (ref.sourceIndex >= g_doc->layerCount()) continue;
            const auto& li = g_doc->info(ref.sourceIndex);
            if (!li.visible) continue;
            // Use the verified bounded alpha projection for a movable text
            // layer; do not decode the full glyph channels on each canvas click.
            if (TextMoveProxyCurrent(ref.sourceIndex) && g_textMoveProxy &&
                TextMoveProxyPresentationEligible(*g_doc, ref.sourceIndex)) {
                const auto& proxy = *g_textMoveProxy;
                const double px = canvasX - proxy.left - li.translationX;
                const double py = canvasY - proxy.top - li.translationY;
                const double width = static_cast<double>(proxy.right) - proxy.left;
                const double height = static_cast<double>(proxy.bottom) - proxy.top;
                if (px >= 0 && py >= 0 && px < width && py < height && proxy.glyphWidth && proxy.glyphHeight) {
                    const auto x = std::min(proxy.glyphWidth-1u, static_cast<uint32_t>(px * proxy.glyphWidth / width));
                    const auto y = std::min(proxy.glyphHeight-1u, static_cast<uint32_t>(py * proxy.glyphHeight / height));
                    const size_t alpha = (static_cast<size_t>(y)*proxy.glyphWidth+x)*4u+3u;
                    const bool pixelHit = alpha < proxy.glyphBgra.size() && proxy.glyphBgra[alpha] >= 10u;
                    if (outTextBoxGap) *outTextBoxGap = !pixelHit;
                    return ref;
                }
                continue;
            }
            bool insideTextBox = false;
            if (li.originalBounds && !HasTextRasterChange(li)) {
                const auto& b = *li.originalBounds;
                if (canvasX < b[1]+li.translationX || canvasX >= b[3]+li.translationX ||
                    canvasY < b[0]+li.translationY || canvasY >= b[2]+li.translationY) continue;
                insideTextBox = true;
            }
            const auto textRaster = g_doc->currentTextRaster(ref.sourceIndex);
            if (textRaster.has_value()) {
                const int ix = static_cast<int>(std::floor(canvasX));
                const int iy = static_cast<int>(std::floor(canvasY));
                if (ix >= textRaster->left && ix < textRaster->right &&
                    iy >= textRaster->top && iy < textRaster->bottom) {
                    insideTextBox = true;
                    const int px = ix - textRaster->left;
                    const int py = iy - textRaster->top;
                    if (px >= 0 && px < static_cast<int>(textRaster->raster.width) &&
                        py >= 0 && py < static_cast<int>(textRaster->raster.height)) {
                        const size_t pidx = static_cast<size_t>(py * textRaster->raster.width + px) * 4;
                        if (pidx + 3 < textRaster->raster.rgba.size()) {
                            if (textRaster->raster.rgba[pidx + 3] >= 10) {
                                if (outTextBoxGap) *outTextBoxGap = false;
                                return ref;
                            }
                        }
                    }
                }
            }
            if (insideTextBox) {
                if (outTextBoxGap) *outTextBoxGap = true;
                return ref;
            }
        }
    }
    return std::nullopt;
}

void PopulateLayerList(bool activateFallback = true) {
    g_allUnifiedLayers.clear();
    g_unifiedLayers.clear();
    SendMessageW(g_layerList, LB_RESETCONTENT, 0, 0);
    if (!g_doc) return;

    {
        const auto context = CurrentPsdMetricsContext(
            g_psdOpenGeneration.load(std::memory_order_relaxed));
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdLayerIndex, context);
        g_allUnifiedLayers = BuildUnifiedLayerRefs(*g_doc);
    }
    ApplyLayerFilterPreserveSelection(activateFallback);
    UpdateDirtyStatus();
}


void ReloadWorkspaceAfterSnapshot(int preferredMode, int preferredText, int preferredImage,
    std::optional<size_t> preferredGroupStack = std::nullopt) {
    if (!g_doc) return;
    g_historyRestoreInProgress = true;
    if (preferredMode != 1 || preferredImage < 0) {
        g_imageContentAdjustMode = false;
        if (g_containerAdjustButton) SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
    }
    CancelExactPreviewWork();
    PopulateLayerList();
    if (preferredMode == 0 && preferredText >= 0 &&
        static_cast<size_t>(preferredText) < g_doc->layerCount()) {
        SelectUnifiedLayerByRef(UnifiedLayerRef{
            UnifiedLayerKind::Text, static_cast<size_t>(preferredText)});
    } else if (preferredMode == 1 && preferredImage >= 0 &&
               static_cast<size_t>(preferredImage) < g_doc->imageLayerCount()) {
        SelectUnifiedLayerByRef(UnifiedLayerRef{
            UnifiedLayerKind::Image, static_cast<size_t>(preferredImage)});
    } else if (preferredMode == 2 && preferredGroupStack) {
        const auto found = std::find_if(g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
            [&](const UnifiedLayerRef& r) { return r.group && r.stackIndex == *preferredGroupStack; });
        if (found != g_allUnifiedLayers.end()) SelectUnifiedLayerByRef(*found);
        else SetEditorMode(2);
    } else {
        SetEditorMode(2);
    }
    RefreshImageBasePreview(true);
    UpdateDirtyStatus();
    g_historyRestoreInProgress = false;
    if (g_workspaceTool == PsdWorkspaceTool::Batch) {
        PopulateBatchList(true);
        UpdateBatchPropertyControls();
        UpdateBatchFooterAndHeaderUi();
        PositionBatchExpandedControls();
    }
    // RefreshImageBasePreview/ScheduleExactPreviewAsync already invalidate the
    // preview surface and Load*IntoUi repaints the affected controls. Avoid a
    // redundant top-level workspace invalidation that can expose a gray frame.
}

bool SamePsdScalar(double a, double b) noexcept {
    return std::fabs(a - b) <= 1e-6;
}

bool SameContainerState(const LayerContainerState& a, const LayerContainerState& b) noexcept {
    return SamePsdScalar(a.x, b.x) && SamePsdScalar(a.y, b.y) &&
        SamePsdScalar(a.width, b.width) && SamePsdScalar(a.height, b.height) &&
        SamePsdScalar(a.rotation, b.rotation);
}

bool PsdDocumentEditableStateEqual(const ITextDocument& a, const ITextDocument& b) {
    if (a.layerCount() != b.layerCount() ||
        a.imageLayerCount() != b.imageLayerCount()) return false;

    for (size_t i = 0; i < a.layerCount(); ++i) {
        const auto& left = a.info(i);
        const auto& right = b.info(i);
        if (left.editedName != right.editedName ||
            left.editedText != right.editedText ||
            left.chosenFontPs != right.chosenFontPs ||
            !SamePsdScalar(left.editedFontSize, right.editedFontSize) ||
            !SamePsdScalar(left.editedFillR, right.editedFillR) ||
            !SamePsdScalar(left.editedFillG, right.editedFillG) ||
            !SamePsdScalar(left.editedFillB, right.editedFillB) ||
            left.editedJustification != right.editedJustification ||
            left.translationX != right.translationX || left.translationY != right.translationY ||
            left.fontChanged != right.fontChanged) return false;
    }

    for (size_t i = 0; i < a.imageLayerCount(); ++i) {
        const auto& left = a.imageInfo(i);
        const auto& right = b.imageInfo(i);
        if (left.editedName != right.editedName ||
            left.sourceImage.get() != right.sourceImage.get() ||
            left.replacementPath != right.replacementPath ||
            left.sourceWidth != right.sourceWidth ||
            left.sourceHeight != right.sourceHeight ||
            left.fitMode != right.fitMode ||
            !SamePsdScalar(left.userScale, right.userScale) ||
            !SamePsdScalar(left.offsetX, right.offsetX) ||
            !SamePsdScalar(left.offsetY, right.offsetY) ||
            !SamePsdScalar(left.imageRotation, right.imageRotation) ||
            left.containerMode != right.containerMode ||
            !SameContainerState(left.currentContainer, right.currentContainer) ||
            left.removedBaseValid != right.removedBaseValid ||
            !SameContainerState(left.removedBaseContainer, right.removedBaseContainer) ||
            !SamePsdScalar(left.removedScale, right.removedScale) ||
            !SamePsdScalar(left.maskOffsetX, right.maskOffsetX) ||
            !SamePsdScalar(left.maskOffsetY, right.maskOffsetY) ||
            !SamePsdScalar(left.maskScaleX, right.maskScaleX) ||
            !SamePsdScalar(left.maskScaleY, right.maskScaleY)) return false;
    }
    if (a.visibilityOverrides() != b.visibilityOverrides()) return false;
    return true;
}

void ToggleUnifiedLayerVisibility(const UnifiedLayerRef& ref) {
    if (!g_doc || !PsdCanMutate() || g_textEditPending || ref.stackIndex >= g_doc->rawLayerCount()) return;
    auto baseline = SnapshotPsdDocument();
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建图层显隐撤销快照。");
        return;
    }
    const bool nextVisible = !g_doc->layerVisible(ref.stackIndex);
    g_doc->setLayerVisible(ref.stackIndex, nextVisible);
    const bool committed = CommitOperationFromBaseline(
        std::move(baseline), nextVisible ? L"显示图层" : L"隐藏图层");
    if (!committed) return;
    if (g_layerList) {
        bool invalidatedAny = false;
        for (size_t ri = 0; ri < g_unifiedLayers.size(); ++ri) {
            const auto& row = g_unifiedLayers[ri];
            bool affected = row.stackIndex == ref.stackIndex;
            if (!affected && ref.group) {
                size_t cur = row.stackIndex;
                for (size_t guard = 0; guard < 64 && cur < g_doc->rawLayerCount(); ++guard) {
                    const auto info = g_doc->rawLayerInfo(cur);
                    if (!info.parent_index || *info.parent_index >= g_doc->rawLayerCount()) break;
                    cur = *info.parent_index;
                    if (cur == ref.stackIndex) {
                        affected = true;
                        break;
                    }
                }
            }
            if (affected) {
                InvalidateLayerListRow(g_layerList, static_cast<int>(ri));
                invalidatedAny = true;
            }
        }
        if (!invalidatedAny) InvalidateRect(g_layerList, nullptr, FALSE);
    }
    ScheduleExactPreviewAsync();
}

bool CommitOperationFromBaseline(std::shared_ptr<ITextDocument> baseline, const wchar_t* label) {
    if (!g_doc || !baseline || g_historyRestoreInProgress) return false;
    if (PsdDocumentEditableStateEqual(*baseline, *g_doc)) {
        // Some controls report a final value identical to the starting value.
        // Restore the snapshot so transient dirty flags cannot leak into a later save.
        // Also retire a worker snapshot captured during an intermediate control
        // value, then re-request the unchanged committed visual state if needed.
        g_doc = std::move(baseline);
        ScheduleExactPreviewAsync();
        UpdateDirtyStatus();
        return false;
    }
    if (g_undoHistory.size() >= 64) g_undoHistory.erase(g_undoHistory.begin());
    g_undoHistory.push_back(PsdHistoryNode{std::move(baseline), g_currentRevision,
        label ? std::wstring(label) : std::wstring(L"编辑")});
    g_redoHistory.clear();
    g_currentRevision = ++g_revisionSequence;
    UpdateDirtyStatus();
    return true;
}

void ConfirmPendingTextEdit();

void CancelPendingTextEdit();

void UndoPsdOperation() {
    const bool recoverPreview = CanRecoverFailedPreview();
    if (!PsdCanMutate() && !recoverPreview) return;
    if (CanCancelFailedTextEdit()) {
        // The failed draft has no history node yet. Undo means cancel this
        // draft, not confirm it or discard a preceding committed operation.
        CancelPendingTextEdit();
        return;
    }
    FinishPsdImageInteraction();
    if (g_textEditPending) ConfirmPendingTextEdit();
    if (g_undoHistory.empty()) return;
    const int mode = g_editorMode;
    const int text = g_selectedLayer;
    const int image = g_selectedImageLayer;
    const auto prevSel = CurrentUnifiedSelectionRef();
    const std::optional<size_t> groupStack = (prevSel && prevSel->group) ? std::optional(prevSel->stackIndex) : std::nullopt;
    auto current = SnapshotPsdDocument();
    if (!current) return;
    PsdHistoryNode prev = std::move(g_undoHistory.back());
    g_undoHistory.pop_back();
    const std::wstring opLabel = prev.label.empty() ? std::wstring(L"编辑") : prev.label;
    g_redoHistory.push_back(PsdHistoryNode{std::move(current), g_currentRevision, opLabel});
    g_doc = std::move(prev.document);
    g_currentRevision = prev.revision;
    if (recoverPreview) RestoreReadinessForPreviewRecovery();
    ReloadWorkspaceAfterSnapshot(mode, text, image, groupStack);
    if (recoverPreview) {
        UpdateImagePreviewHint();
        UpdatePsdWorkspaceReadinessUiState();
    }
}

void RedoPsdOperation() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    if (g_textEditPending) ConfirmPendingTextEdit();
    if (g_redoHistory.empty()) return;
    const int mode = g_editorMode;
    const int text = g_selectedLayer;
    const int image = g_selectedImageLayer;
    const auto prevSel = CurrentUnifiedSelectionRef();
    const std::optional<size_t> groupStack = (prevSel && prevSel->group) ? std::optional(prevSel->stackIndex) : std::nullopt;
    auto current = SnapshotPsdDocument();
    if (!current) return;
    PsdHistoryNode next = std::move(g_redoHistory.back());
    g_redoHistory.pop_back();
    if (g_undoHistory.size() >= 64) g_undoHistory.erase(g_undoHistory.begin());
    const std::wstring opLabel = next.label.empty() ? std::wstring(L"编辑") : next.label;
    g_undoHistory.push_back(PsdHistoryNode{std::move(current), g_currentRevision, opLabel});
    g_doc = std::move(next.document);
    g_currentRevision = next.revision;
    ReloadWorkspaceAfterSnapshot(mode, text, image, groupStack);
}

void JumpPsdHistoryTo(size_t targetUndoCount) {
    if (!PsdCanMutate() || !g_doc) return;
    if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
        SetPsdOperationStatus(L"请先应用或取消批量修改");
        return;
    }
    const size_t totalSteps = g_undoHistory.size() + g_redoHistory.size();
    if (targetUndoCount > totalSteps || targetUndoCount == g_undoHistory.size()) return;
    FinishPsdImageInteraction();
    if (g_textEditPending) ConfirmPendingTextEdit();
    if (targetUndoCount == g_undoHistory.size()) return;
    const int mode = g_editorMode;
    const int text = g_selectedLayer;
    const int image = g_selectedImageLayer;
    const auto prevSel = CurrentUnifiedSelectionRef();
    const std::optional<size_t> groupStack = (prevSel && prevSel->group) ? std::optional(prevSel->stackIndex) : std::nullopt;
    auto current = SnapshotPsdDocument();
    if (!current) return;
    if (targetUndoCount < g_undoHistory.size()) {
        size_t steps = g_undoHistory.size() - targetUndoCount;
        while (steps-- > 0 && !g_undoHistory.empty()) {
            PsdHistoryNode prev = std::move(g_undoHistory.back());
            g_undoHistory.pop_back();
            const std::wstring opLabel = prev.label.empty() ? std::wstring(L"编辑") : prev.label;
            g_redoHistory.push_back(PsdHistoryNode{std::move(current), g_currentRevision, opLabel});
            current = std::move(prev.document);
            g_currentRevision = prev.revision;
        }
    } else {
        size_t steps = targetUndoCount - g_undoHistory.size();
        while (steps-- > 0 && !g_redoHistory.empty()) {
            PsdHistoryNode next = std::move(g_redoHistory.back());
            g_redoHistory.pop_back();
            if (g_undoHistory.size() >= 64) g_undoHistory.erase(g_undoHistory.begin());
            const std::wstring opLabel = next.label.empty() ? std::wstring(L"编辑") : next.label;
            g_undoHistory.push_back(PsdHistoryNode{std::move(current), g_currentRevision, opLabel});
            current = std::move(next.document);
            g_currentRevision = next.revision;
        }
    }
    g_doc = std::move(current);
    ReloadWorkspaceAfterSnapshot(mode, text, image, groupStack);
    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_rightPanelRect, FALSE);
}

bool BeginPendingTextEdit(bool visual) {
    if (!PsdCanMutate() || !g_doc || g_loadingUi || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return false;
    if (visual) {
        const auto capability = TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer));
        if (!g_fontCatalogReady || !capability) {
            // A programmatic EN_CHANGE can still arrive on a disabled control.
            // Reload the accepted model so StoreCurrentLayerEdits cannot later
            // adopt an operation that was explicitly rejected here.
            LoadLayerIntoUi(g_selectedLayer);
            SetPsdOperationStatus(!capability ? capability.reason : L"系统字体尚未就绪，暂不能修改文字像素。");
            return false;
        }
    }
    if (g_textEditPending) return static_cast<bool>(g_pendingTextBaseline);
    auto baseline = SnapshotPsdDocument(g_selectedLayer);
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建文字撤销快照，本次修改未应用。");
        return false;
    }
    g_pendingTextBaseline = std::move(baseline);
    g_pendingTextLayerIndex = static_cast<size_t>(g_selectedLayer);
    g_textEditPending = true;
    UpdateDirtyStatus();
    return true;
}

void CancelPendingTextEdit() {
    const bool recoverPreview = CanCancelFailedTextEdit();
    if ((!PsdCanMutate() && !recoverPreview) || !g_textEditPending || !g_pendingTextBaseline) return;
    const int idx = static_cast<int>(g_pendingTextLayerIndex);
    g_doc = std::move(g_pendingTextBaseline);
    g_textEditPending = false;
    if (recoverPreview) RestoreReadinessForPreviewRecovery();
    ReloadWorkspaceAfterSnapshot(0, idx, -1);
    if (recoverPreview) {
        UpdateImagePreviewHint();
        UpdatePsdWorkspaceReadinessUiState();
    }
}

void ConfirmPendingTextEdit() {
    if (!PsdCanMutate() || !g_textEditPending || !g_pendingTextBaseline) return;
    auto baseline = std::move(g_pendingTextBaseline);
    g_textEditPending = false;
    const bool changed = CommitOperationFromBaseline(std::move(baseline), L"修改文字");
    if (changed) ScheduleExactPreviewAsync();
    UpdateDirtyStatus();
}

uint64_t LayerThumbKey(const UnifiedLayerRef& ref, uint64_t revision,
                       uint64_t documentGeneration) {
    const uint64_t kind = ref.kind == UnifiedLayerKind::Text ? 1ull :
                          (ref.kind == UnifiedLayerKind::Image ? 2ull : 3ull);
    uint64_t h = 1469598103934665603ull;
    h ^= documentGeneration; h *= 1099511628211ull;
    h ^= revision; h *= 1099511628211ull;
    h ^= kind; h *= 1099511628211ull;
    h ^= static_cast<uint64_t>(ref.sourceIndex); h *= 1099511628211ull;
    return h;
}

uint64_t LayerThumbRevision(const UnifiedLayerRef& ref, uint64_t revision,
                            bool includeInteractionSource) noexcept {
    // Original image-layer rasters are immutable within a document generation.
    // Do not key their cached thumbnails on document revision, or unrelated
    // visibility toggles/renames/transforms invalidate them and flash icons.
    if (!includeInteractionSource && ref.kind == UnifiedLayerKind::Image) return 0;
    return revision;
}

bool LayerThumbRevisionBound(const UnifiedLayerRef& ref,
                             bool includeInteractionSource) noexcept {
    return includeInteractionSource
        ? (ref.kind != UnifiedLayerKind::Text)
        : (ref.kind != UnifiedLayerKind::Image);
}

uint64_t CurrentLayerThumbKey(const UnifiedLayerRef& ref) {
    return LayerThumbKey(ref, LayerThumbRevision(ref, g_currentRevision, false),
                         g_documentGeneration);
}

std::shared_ptr<LayerThumbBitmap> BuildLayerThumb(
    const ITextDocument& doc, const UnifiedLayerRef& ref,
    std::shared_ptr<DecodedReplacementImage>* interactionSource) {
    psdtext::ImageRaster raster;
    if (ref.kind == UnifiedLayerKind::Image) {
        auto src = doc.originalImageRaster(ref.sourceIndex);
        if (!src) return {};
        raster = std::move(*src);
    } else if (ref.kind == UnifiedLayerKind::Text) {
        auto src = doc.currentTextRaster(ref.sourceIndex);
        if (!src) return {};
        raster = std::move(src->raster);
    } else {
        return {};
    }
    if (!raster.width || !raster.height || raster.rgba.empty()) return {};
    if (interactionSource) {
        constexpr uint32_t kInteractionMaxEdge = 1024;
        const double sourceScale = std::min(
            1.0, static_cast<double>(kInteractionMaxEdge) / std::max(raster.width, raster.height));
        auto preview = std::make_shared<DecodedReplacementImage>();
        preview->width = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(raster.width * sourceScale)));
        preview->height = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(raster.height * sourceScale)));
        preview->rgba.resize(static_cast<size_t>(preview->width) * preview->height * 4u);
        for (uint32_t y = 0; y < preview->height; ++y) {
            const uint32_t sy = std::min(raster.height - 1u, static_cast<uint32_t>(y / sourceScale));
            for (uint32_t x = 0; x < preview->width; ++x) {
                const uint32_t sx = std::min(raster.width - 1u, static_cast<uint32_t>(x / sourceScale));
                const size_t sourceOffset = (static_cast<size_t>(sy) * raster.width + sx) * 4u;
                const size_t destOffset = (static_cast<size_t>(y) * preview->width + x) * 4u;
                std::memcpy(preview->rgba.data() + destOffset, raster.rgba.data() + sourceOffset, 4u);
            }
        }
        *interactionSource = std::move(preview);
    }
    constexpr uint32_t maxEdge = 64;
    const double scale = std::min(1.0, static_cast<double>(maxEdge) / std::max(raster.width, raster.height));
    const uint32_t dw = std::max(1u, static_cast<uint32_t>(std::lround(raster.width * scale)));
    const uint32_t dh = std::max(1u, static_cast<uint32_t>(std::lround(raster.height * scale)));
    auto out = std::make_shared<LayerThumbBitmap>();
    out->width = dw; out->height = dh; out->bgra.resize(static_cast<size_t>(dw) * dh * 4u);
    for (uint32_t y=0; y<dh; ++y) {
        const uint32_t sy = std::min(raster.height - 1u, static_cast<uint32_t>(y / scale));
        for (uint32_t x=0; x<dw; ++x) {
            const uint32_t sx = std::min(raster.width - 1u, static_cast<uint32_t>(x / scale));
            const size_t si = (static_cast<size_t>(sy) * raster.width + sx) * 4u;
            const size_t di = (static_cast<size_t>(y) * dw + x) * 4u;
            const uint8_t a = raster.rgba[si+3];
            const bool checker = ((x/8u)+(y/8u))%2u != 0;
            const uint8_t bg = checker ? 214 : 174;
            out->bgra[di+0] = static_cast<uint8_t>((raster.rgba[si+2]*a + bg*(255-a))/255);
            out->bgra[di+1] = static_cast<uint8_t>((raster.rgba[si+1]*a + bg*(255-a))/255);
            out->bgra[di+2] = static_cast<uint8_t>((raster.rgba[si+0]*a + bg*(255-a))/255);
            out->bgra[di+3] = 255;
        }
    }
    return out;
}

void LayerThumbWorkerMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        LayerThumbJob job;
        {
            std::unique_lock<std::mutex> lock(g_layerThumbQueueMutex);
            g_layerThumbQueueCv.wait(lock, [] {
                return g_layerThumbWorkersStop || !g_layerThumbQueue.empty();
            });
            if (g_layerThumbWorkersStop) return;
            job = std::move(g_layerThumbQueue.front());
            g_layerThumbQueue.pop_front();
        }
        const auto stale = [&]() noexcept {
            return job.epoch != g_layerThumbEpoch.load(std::memory_order_relaxed);
        };
        if (stale() || !job.document) {
            std::lock_guard lock(g_layerThumbMutex);
            g_layerThumbPending.erase(job.key);
            continue;
        }
        auto ready = std::make_unique<LayerThumbReady>();
        ready->key = job.key;
        ready->sessionGeneration = job.sessionGeneration;
        ready->documentGeneration = job.documentGeneration;
        ready->revision = job.revision;
        ready->revisionBound = job.revisionBound;
        ready->sourceIndex = job.ref.sourceIndex;
        ready->interactionSourceOnly = job.includeInteractionSource;
        ready->textMoveProxyOnly = job.includeInteractionSource && job.ref.kind == UnifiedLayerKind::Text;
        try {
            if (ready->textMoveProxyOnly) {
                if (auto source = job.document->prepareTextTranslationProxy(job.ref.sourceIndex)) {
                    auto proxy = std::make_shared<TextMoveProxyBitmap>();
                    const auto& bg = source->background;
                    const auto& glyph = source->glyph;
                    proxy->width = bg.width; proxy->height = bg.height;
                    proxy->glyphWidth = glyph.raster.width; proxy->glyphHeight = glyph.raster.height;
                    proxy->left = glyph.left; proxy->top = glyph.top;
                    proxy->right = glyph.right; proxy->bottom = glyph.bottom;
                    proxy->backgroundBgra.resize(static_cast<size_t>(bg.width) * bg.height * 4u);
                    for (size_t i = 0, j = 0; i < bg.rgb.size(); i += 3u, j += 4u) {
                        proxy->backgroundBgra[j] = bg.rgb[i+2u];
                        proxy->backgroundBgra[j+1u] = bg.rgb[i+1u];
                        proxy->backgroundBgra[j+2u] = bg.rgb[i];
                        proxy->backgroundBgra[j+3u] = 255u;
                    }
                    const auto& rgba = glyph.raster.rgba;
                    proxy->glyphBgra.resize(rgba.size());
                    for (size_t i = 0; i < rgba.size(); i += 4u) {
                        const unsigned a = rgba[i+3u];
                        proxy->glyphBgra[i] = static_cast<uint8_t>((rgba[i+2u]*a+127u)/255u);
                        proxy->glyphBgra[i+1u] = static_cast<uint8_t>((rgba[i+1u]*a+127u)/255u);
                        proxy->glyphBgra[i+2u] = static_cast<uint8_t>((rgba[i]*a+127u)/255u);
                        proxy->glyphBgra[i+3u] = rgba[i+3u];
                    }
                    ready->textMoveProxy = std::move(proxy);
                }
            } else {
                ready->bitmap = BuildLayerThumb(
                    *job.document, job.ref,
                    job.includeInteractionSource ? &ready->interactionSource : nullptr);
            }
        } catch (...) {}
        bool posted = false;
        {
            // CancelLayerThumbWork()/ShutdownLayerThumbWorkers use this same
            // queue mutex while invalidating the epoch. Holding it across the
            // final stale check and PostMessage makes the HWND transport
            // linearizable with close/drain; no raw result can be queued after
            // WM_DESTROY has drained the window.
            std::lock_guard<std::mutex> postLock(g_layerThumbQueueMutex);
            if (!g_layerThumbWorkersStop && !stale() && IsWindow(job.notify)) {
                posted = PostMessageW(job.notify, WM_APP_LAYER_THUMB_READY, 0,
                                      reinterpret_cast<LPARAM>(ready.get())) != FALSE;
            }
        }
        if (posted) {
            ready.release();
        } else {
            std::lock_guard lock(g_layerThumbMutex);
            g_layerThumbPending.erase(job.key);
        }
    }
}

void EnsureLayerThumbWorkers() {
    std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
    if (!g_layerThumbWorkers.empty()) return;
    g_layerThumbWorkersStop = false;
    constexpr size_t kWorkerCount = 2;
    for (size_t i = 0; i < kWorkerCount; ++i) {
        g_layerThumbWorkers.emplace_back(LayerThumbWorkerMain);
    }
}

void CancelLayerThumbWork() {
    g_textMoveProxyLive = false;
    g_textMoveProxy.reset();
    g_textMoveProxyDocument = 0;
    g_textMoveProxyLayer = -1;
    g_textMoveBackgroundBitmap.Reset();
    g_textMoveGlyphBitmap.Reset();
    std::vector<uint64_t> cancelledKeys;
    {
        std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
        g_layerThumbEpoch.fetch_add(1, std::memory_order_relaxed);
        cancelledKeys.reserve(g_layerThumbQueue.size());
        for (const auto& job : g_layerThumbQueue) cancelledKeys.push_back(job.key);
        g_layerThumbQueue.clear();
    }
    if (!cancelledKeys.empty()) {
        std::lock_guard lock(g_layerThumbMutex);
        for (uint64_t key : cancelledKeys) g_layerThumbPending.erase(key);
    }
}

void ShutdownLayerThumbWorkers() {
    {
        std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
        g_layerThumbEpoch.fetch_add(1, std::memory_order_relaxed);
        g_layerThumbWorkersStop = true;
        g_layerThumbQueue.clear();
    }
    g_layerThumbQueueCv.notify_all();
    for (auto& worker : g_layerThumbWorkers) {
        if (worker.joinable()) worker.join();
    }
    g_layerThumbWorkers.clear();
}

void RequestLayerThumbAsync(const UnifiedLayerRef& ref, bool includeInteractionSource = false) {
    if (!g_doc || ref.kind == UnifiedLayerKind::Other || !g_hwnd) return;

    const uint64_t revision = LayerThumbRevision(ref, g_currentRevision, includeInteractionSource);
    const bool revisionBound = LayerThumbRevisionBound(ref, includeInteractionSource);
    const uint64_t documentGeneration = g_documentGeneration;
    const uint64_t sessionGeneration = g_sessionGeneration;
    const uint64_t baseKey = LayerThumbKey(ref, revision, documentGeneration);
    const uint64_t key = includeInteractionSource
        ? (baseKey ^ 0x9e3779b97f4a7c15ull) : baseKey;
    {
        std::lock_guard lock(g_layerThumbMutex);
        if ((!includeInteractionSource && g_layerThumbCache.count(key)) ||
            g_layerThumbPending.count(key)) return;
        g_layerThumbPending.insert(key);
    }
    const int snapshotLayer = ref.kind == UnifiedLayerKind::Text
        ? static_cast<int>(ref.sourceIndex) : -1;
    auto snapshot = SnapshotPsdDocument(snapshotLayer);
    if (!snapshot) {
        std::lock_guard lock(g_layerThumbMutex);
        g_layerThumbPending.erase(key);
        return;
    }
    EnsureLayerThumbWorkers();
    LayerThumbJob job;
    job.document = std::move(snapshot);
    job.ref = ref;
    job.key = key;
    job.notify = g_hwnd;
    job.sessionGeneration = sessionGeneration;
    job.documentGeneration = documentGeneration;
    job.revision = revision;
    job.revisionBound = revisionBound;
    job.epoch = g_layerThumbEpoch.load(std::memory_order_relaxed);
    job.includeInteractionSource = includeInteractionSource;
    {
        std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
        // Prioritize newest visible requests. Scrolling rapidly should not make the
        // current viewport wait behind dozens of thumbnails that are no longer seen.
        g_layerThumbQueue.push_front(std::move(job));
        constexpr size_t kMaximumQueuedThumbs = 48;
        while (g_layerThumbQueue.size() > kMaximumQueuedThumbs) {
            const uint64_t dropped = g_layerThumbQueue.back().key;
            g_layerThumbQueue.pop_back();
            std::lock_guard cacheLock(g_layerThumbMutex);
            g_layerThumbPending.erase(dropped);
        }
    }
    g_layerThumbQueueCv.notify_one();
}

void RequestTextMoveProxy(size_t index) {
    if (!g_doc || index >= g_doc->layerCount() || TextMoveProxyCurrent(index)) return;
    const auto found = std::find_if(g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
        [index](const UnifiedLayerRef& ref) {
            return ref.kind == UnifiedLayerKind::Text && ref.sourceIndex == index;
        });
    if (found != g_allUnifiedLayers.end()) RequestLayerThumbAsync(*found, true);
}

void RequestImageInteractionSourcesForRegion(size_t selectedIndex) {
    if (!g_doc || selectedIndex >= g_doc->imageLayerCount()) return;
    const auto& selected = g_doc->imageInfo(selectedIndex);
    const double roiLeft = std::min(selected.originalContainer.x, static_cast<double>(selected.left));
    const double roiTop = std::min(selected.originalContainer.y, static_cast<double>(selected.top));
    const double roiRight = std::max(
        selected.originalContainer.x + selected.originalContainer.width, static_cast<double>(selected.right));
    const double roiBottom = std::max(
        selected.originalContainer.y + selected.originalContainer.height, static_cast<double>(selected.bottom));
    constexpr size_t kMaxOverlappingSourcePrefetch = 8;
    size_t requested = 0;
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        auto& image = g_doc->imageInfo(i);
        if (i == selectedIndex) continue;
        const bool overlaps = image.visible && image.right > roiLeft && image.left < roiRight &&
            image.bottom > roiTop && image.top < roiBottom;
        if (!overlaps) {
            image.interactionSourcePreview.reset();
            continue;
        }
        if (requested >= kMaxOverlappingSourcePrefetch || image.originalRaster || image.interactionSourcePreview) continue;
        UnifiedLayerRef sourceRef;
        sourceRef.kind = UnifiedLayerKind::Image;
        sourceRef.sourceIndex = i;
        sourceRef.stackIndex = image.stackIndex;
        RequestLayerThumbAsync(sourceRef, true);
        ++requested;
    }
}

std::shared_ptr<LayerThumbBitmap> CachedLayerThumb(const UnifiedLayerRef& ref) {
    const uint64_t key = CurrentLayerThumbKey(ref);
    std::lock_guard lock(g_layerThumbMutex);
    const auto it = g_layerThumbCache.find(key);
    return it == g_layerThumbCache.end() ? std::shared_ptr<LayerThumbBitmap>{} : it->second;
}

size_t BatchKey(UnifiedLayerKind kind, size_t index) {
    const size_t tag = kind == UnifiedLayerKind::Text ? 1u : 2u;
    return (tag << (sizeof(size_t) * 8u - 3u)) ^ index;
}

bool DecodeBatchKey(size_t key, UnifiedLayerKind& kind, size_t& index) {
    const size_t shift = sizeof(size_t) * 8u - 3u;
    const size_t tag = key >> shift;
    const size_t mask = (static_cast<size_t>(1) << shift) - 1u;
    index = key & mask;
    if (tag == 1u) { kind = UnifiedLayerKind::Text; return true; }
    if (tag == 2u) { kind = UnifiedLayerKind::Image; return true; }
    return false;
}

void QueueBatchTrialPreviewAsync(const std::shared_ptr<ITextDocument>& trialDoc, uint64_t draftSequence,
    std::vector<BatchImageDecode> imageDecodes = {});
void UpdateBatchPropertyControls();
void UpdateBatchFooterAndHeaderUi();
void PanCanvasToShowDocRect(const RECT& docRect, bool centerAndZoom);

bool BatchHasDraft() noexcept {
    return !g_batchPending.empty();
}

size_t BatchEnabledCount() noexcept {
    size_t count = 0;
    for (const auto& [key, edit] : g_batchPending) {
        (void)key;
        if (edit.enabled) ++count;
    }
    return count;
}

void BatchIssueCounts(size_t& outErrors, size_t& outWarnings) noexcept {
    outErrors = 0;
    outWarnings = 0;
    for (const auto& [key, edit] : g_batchPending) {
        if (!edit.enabled) continue;
        const auto dit = g_batchSession.diagnostics.find(key);
        if (dit == g_batchSession.diagnostics.end()) continue;
        bool hasErr = false;
        bool hasWarn = false;
        for (const auto& d : dit->second) {
            if (d.isError) hasErr = true;
            else hasWarn = true;
        }
        if (hasErr) ++outErrors;
        else if (hasWarn) ++outWarnings;
    }
}

void BatchKeySeverity(size_t key, bool& outHasError, bool& outHasWarning) noexcept {
    outHasError = false;
    outHasWarning = false;
    const auto dit = g_batchSession.diagnostics.find(key);
    if (dit == g_batchSession.diagnostics.end()) return;
    for (const auto& d : dit->second) {
        if (d.isError) outHasError = true;
        else outHasWarning = true;
    }
}

std::wstring BatchShortStatusTag(size_t key) {
    const auto pit = g_batchPending.find(key);
    const auto dit = g_batchSession.diagnostics.find(key);
    if (dit != g_batchSession.diagnostics.end() && !dit->second.empty()) {
        for (const auto& d : dit->second) {
            if (d.isError && !d.shortTag.empty()) return d.shortTag;
        }
        if (!dit->second.front().shortTag.empty()) return dit->second.front().shortTag;
    }
    if (pit != g_batchPending.end()) {
        if (!pit->second.enabled) return L"已跳过";
        if (pit->second.kind == UnifiedLayerKind::Image && pit->second.contentOverridden &&
            !pit->second.decodedImage && pit->second.importError.empty()) return L"处理中";
        if (pit->second.explicitClear) return L"清空";
        return L"已修改";
    }
    return {};
}

std::wstring BatchLayerName(UnifiedLayerKind kind, size_t index) {
    if (!g_doc) return {};
    if (kind == UnifiedLayerKind::Text && index < g_doc->layerCount()) {
        const auto& n = g_doc->info(index).editedName;
        return n.empty() ? L"(未命名文字)" : n;
    }
    if (kind == UnifiedLayerKind::Image && index < g_doc->imageLayerCount()) {
        const auto& n = g_doc->imageInfo(index).editedName;
        return n.empty() ? L"(未命名图片)" : n;
    }
    return {};
}

size_t BatchLayerStackIndex(UnifiedLayerKind kind, size_t index) {
    if (!g_doc) return 0;
    if (kind == UnifiedLayerKind::Text && index < g_doc->layerCount()) return g_doc->info(index).stackIndex;
    if (kind == UnifiedLayerKind::Image && index < g_doc->imageLayerCount()) return g_doc->imageInfo(index).stackIndex;
    return 0;
}

bool BatchLayerVisible(UnifiedLayerKind kind, size_t index) {
    if (!g_doc) return false;
    const size_t stackIdx = BatchLayerStackIndex(kind, index);
    for (size_t cur = stackIdx; ; ) {
        if (!g_doc->layerVisible(cur)) return false;
        if (cur >= g_doc->rawLayerCount()) break;
        const auto raw = g_doc->rawLayerInfo(cur);
        if (!raw.parent_index || *raw.parent_index == cur) break;
        cur = *raw.parent_index;
    }
    return true;
}

void RebuildBatchGroupPaths() {
    g_batchSession.groupPaths.clear();
    if (!g_doc) return;
    const size_t rawCount = g_doc->rawLayerCount();
    for (size_t i = 0; i < rawCount; ++i) {
        std::vector<std::wstring> parts;
        std::unordered_set<size_t> visited;
        auto raw = g_doc->rawLayerInfo(i);
        while (raw.parent_index && *raw.parent_index < rawCount && visited.insert(*raw.parent_index).second) {
            const size_t pIdx = *raw.parent_index;
            raw = g_doc->rawLayerInfo(pIdx);
            const std::wstring name = Utf8ToWide(raw.name_utf8);
            if (!name.empty()) parts.push_back(name);
        }
        if (parts.empty()) continue;
        std::reverse(parts.begin(), parts.end());
        std::wstring path;
        for (size_t k = 0; k < parts.size(); ++k) {
            if (k > 0) path += L" / ";
            path += parts[k];
        }
        g_batchSession.groupPaths[i] = std::move(path);
    }
}

std::wstring BatchGroupPath(UnifiedLayerKind kind, size_t index) {
    if (!g_doc) return {};
    const size_t stackIdx = BatchLayerStackIndex(kind, index);
    const auto it = g_batchSession.groupPaths.find(stackIdx);
    return it == g_batchSession.groupPaths.end() ? std::wstring{} : it->second;
}

std::wstring BatchCurrentContent(UnifiedLayerKind kind, size_t index) {
    if (!g_doc) return {};
    if (kind == UnifiedLayerKind::Text && index < g_doc->layerCount()) return g_doc->info(index).editedText;
    if (kind == UnifiedLayerKind::Image && index < g_doc->imageLayerCount()) {
        const auto& ii = g_doc->imageInfo(index);
        return ii.replacementPath.empty() ? L"(原图片)" : ii.replacementPath;
    }
    return {};
}

std::wstring BatchCompactSingleLine(std::wstring text, size_t maxLen = 120) {
    for (wchar_t& ch : text) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
    }
    if (text.size() > maxLen) text = text.substr(0, maxLen) + L"…";
    return text;
}

std::wstring BatchRowPrimaryText(UnifiedLayerKind kind, size_t index) {
    if (kind == UnifiedLayerKind::Image) return BatchLayerName(kind, index);
    const auto it = g_batchPending.find(BatchKey(kind, index));
    const bool overridden = it != g_batchPending.end() && it->second.contentOverridden;
    const std::wstring content = overridden ? it->second.newContent : BatchCurrentContent(kind, index);
    return content.empty() ? (overridden ? L"(已清空)" : L"(空文案)")
                           : BatchCompactSingleLine(content, 180);
}

std::optional<RECT> BatchLayerDocRect(const ITextDocument& doc, UnifiedLayerKind kind, size_t index) {
    if (kind == UnifiedLayerKind::Text && index < doc.layerCount()) {
        const auto& li = doc.info(index);
        if (li.originalBounds) {
            const auto& b = *li.originalBounds;
            return RECT{b[1] + li.translationX, b[0] + li.translationY,
                        b[3] + li.translationX, b[2] + li.translationY};
        }
        if (li.hasTextBox && li.textBoxDocWidth > 0 && li.textBoxDocHeight > 0) {
            double originX = li.translationX;
            double originY = li.translationY;
            double boxW = li.textBoxDocWidth;
            double boxH = li.textBoxDocHeight;
            if (auto spec = doc.textRenderSpec(index)) {
                const double sx = std::hypot(spec->transform_xx, spec->transform_xy);
                const double sy = std::hypot(spec->transform_yx, spec->transform_yy);
                const double ex = sx > 1e-6 ? sx : 1.0;
                const double ey = sy > 1e-6 ? sy : 1.0;
                originX = spec->origin_x + spec->text_box_left * ex + li.translationX;
                originY = spec->origin_y + spec->text_box_top * ey + li.translationY;
                boxW = (spec->text_box_right - spec->text_box_left) * ex;
                boxH = (spec->text_box_bottom - spec->text_box_top) * ey;
            }
            return RECT{static_cast<LONG>(std::lround(originX)),
                        static_cast<LONG>(std::lround(originY)),
                        static_cast<LONG>(std::lround(originX + boxW)),
                        static_cast<LONG>(std::lround(originY + boxH))};
        }
    } else if (kind == UnifiedLayerKind::Image && index < doc.imageLayerCount()) {
        const auto& ii = doc.imageInfo(index);
        const auto& c = ii.currentContainer;
        if (c.width > 0.5 && c.height > 0.5) {
            return RECT{static_cast<LONG>(std::lround(c.x)), static_cast<LONG>(std::lround(c.y)),
                        static_cast<LONG>(std::lround(c.x + c.width)), static_cast<LONG>(std::lround(c.y + c.height))};
        }
        if (ii.right > ii.left && ii.bottom > ii.top) {
            return RECT{ii.left, ii.top, ii.right, ii.bottom};
        }
    }
    return std::nullopt;
}

const std::vector<std::wstring>& BatchSupportedImageExts() {
    static const std::vector<std::wstring> kExts = {
        L".png", L".jpg", L".jpeg", L".bmp", L".tif", L".tiff"
    };
    return kExts;
}

std::shared_ptr<DecodedReplacementImage> BatchLoadDecodedImageCached(const std::filesystem::path& path) {
    std::error_code ec;
    const std::wstring key = Lower(std::filesystem::weakly_canonical(path, ec).wstring());
    const std::wstring lookupKey = key.empty() ? Lower(path.wstring()) : key;
    const auto it = g_batchSession.decodedAssetCache.find(lookupKey);
    if (it != g_batchSession.decodedAssetCache.end() && it->second) {
        return it->second;
    }
    auto decoded = std::make_shared<DecodedReplacementImage>(LoadReplacementImageWic(path));
    // Keep session asset cache bounded (max 48 images or ~256 MiB RGBA).
    size_t totalBytes = 0;
    for (const auto& [k, v] : g_batchSession.decodedAssetCache) {
        (void)k;
        if (v) totalBytes += v->rgba.size();
    }
    if (g_batchSession.decodedAssetCache.size() >= 48u ||
        totalBytes + decoded->rgba.size() > (256ull * 1024ull * 1024ull)) {
        g_batchSession.decodedAssetCache.clear();
    }
    g_batchSession.decodedAssetCache[lookupKey] = decoded;
    return decoded;
}

void EnsureBatchBaseline() {
    if (!g_doc || g_batchSession.baselineDoc) return;
    g_batchSession.baselineDoc = SnapshotPsdDocument(-1);
    g_batchSession.baselineOverflowWarnings = g_textOverflowWarnings;
}

void ClearBatchDraftState(bool preserveLastPackageDir = true) {
    ClearBatchDropHover();
    if (g_hwnd) KillTimer(g_hwnd, IDT_BATCH_TRIAL_DEBOUNCE);
    g_batchSession.importGeneration.fetch_add(1, std::memory_order_relaxed);
    g_batchSession.importBusy = false;
    g_batchPending.clear();
    g_batchSession.compareBefore = false;
    g_batchSession.draftSequence = 0;
    g_batchSession.trialReadySequence = 0;
    g_batchSession.trialBusy = false;
    g_batchSession.trialPreviewReady = false;
    g_batchSession.layoutChangedWarning = false;
    g_batchSession.pendingApplyAfterExact = 0;
    g_batchSession.statusHint.clear();
    g_batchSession.baselineDoc.reset();
    g_batchSession.trialDoc.reset();
    g_batchSession.baselineOverflowWarnings.clear();
    g_batchSession.trialOverflowWarnings.clear();
    g_batchSession.trialBgra.clear();
    g_batchSession.trialWidth = 0;
    g_batchSession.trialHeight = 0;
    g_batchSession.trialViewportScene.reset();
    g_batchSession.diagnostics.clear();
    g_batchSession.decodedAssetCache.clear();
    if (!preserveLastPackageDir) {
        g_batchSession.lastPackageDir.clear();
        g_batchSession.lastSyncedImageSignatures.clear();
    }
    // Restore exact preview generation for g_doc if needed.
    CancelExactPreviewWork();
    if (g_doc && (g_doc->hasVisualTextEdit() || HasPendingImagePreviewEdit() || g_doc->hasVisibilityEdit())) {
        ScheduleExactPreviewAsync();
    }
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

bool ConfirmLeaveBatchWithDraft(HWND hwnd, const wchar_t* caption) {
    if (!BatchHasDraft()) return true;
    const int answer = PsdSaveMessageBox(
        hwnd,
        L"当前有未应用的批量修改草稿。\n\n是 = 丢弃草稿并继续\n否 = 返回继续编辑",
        caption ? caption : L"批量替换",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if (answer != IDYES) return false;
    ClearBatchDraftState(true);
    return true;
}

struct PsdCanvasGeometry {
    RECT canvasRect{};
    std::optional<RECT> layoutBox;
    std::optional<RECT> inkBounds;
    std::optional<RECT> originalInk;
    bool isFullBleedBackground = false;
    LONG outLeft = 0;
    LONG outTop = 0;
    LONG outRight = 0;
    LONG outBottom = 0;
    LONG minMargin = 0;
    bool outsideCanvas() const noexcept {
        return outLeft > 0 || outTop > 0 || outRight > 0 || outBottom > 0;
    }
};

bool IsFullBleedBackgroundRect(const RECT& r, LONG docW, LONG docH) noexcept {
    // An image/layer already spanning past all 4 canvas edges is an intentional full-bleed background.
    return docW > 0 && docH > 0 && r.left <= 0 && r.top <= 0 && r.right >= docW && r.bottom >= docH;
}

PsdCanvasGeometry ComputeLayerCanvasGeometry(const ITextDocument& doc, UnifiedLayerKind kind, size_t index) {
    PsdCanvasGeometry g;
    const LONG docW = static_cast<LONG>(doc.documentWidth());
    const LONG docH = static_cast<LONG>(doc.documentHeight());
    g.canvasRect = RECT{0, 0, docW, docH};
    if (kind == UnifiedLayerKind::Text && index < doc.layerCount()) {
        const auto& li = doc.info(index);
        if (li.originalBounds) {
            const auto& b = *li.originalBounds;
            g.originalInk = RECT{b[1], b[0], b[3], b[2]};
            g.inkBounds = RECT{b[1] + li.translationX, b[0] + li.translationY,
                               b[3] + li.translationX, b[2] + li.translationY};
        }
        if (li.hasTextBox) {
            if (auto spec = doc.textRenderSpec(index)) {
                double sx = std::hypot(spec->transform_xx, spec->transform_xy);
                double sy = std::hypot(spec->transform_yx, spec->transform_yy);
                if (spec->has_reference_raster_ink && spec->has_bounding_box) {
                    const double refW = spec->reference_ink_right - spec->reference_ink_left;
                    const double refH = spec->reference_ink_bottom - spec->reference_ink_top;
                    const double bbW = spec->bounding_right - spec->bounding_left;
                    const double bbH = spec->bounding_bottom - spec->bounding_top;
                    if (refW > 1.0 && refH > 1.0 && std::fabs(bbW) > 1e-6 && std::fabs(bbH) > 1e-6) {
                        sx = std::fabs(refW / bbW);
                        sy = std::fabs(refH / bbH);
                    }
                }
                const double ex = sx > 1e-6 ? sx : 1.0;
                const double ey = sy > 1e-6 ? sy : 1.0;
                const double l = spec->origin_x + spec->text_box_left * ex + li.translationX;
                const double t = spec->origin_y + spec->text_box_top * ey + li.translationY;
                const double r = spec->origin_x + spec->text_box_right * ex + li.translationX;
                const double b = spec->origin_y + spec->text_box_bottom * ey + li.translationY;
                if (r > l && b > t) {
                    g.layoutBox = RECT{static_cast<LONG>(std::lround(l)), static_cast<LONG>(std::lround(t)),
                                       static_cast<LONG>(std::lround(r)), static_cast<LONG>(std::lround(b))};
                }
            }
        }
    } else if (kind == UnifiedLayerKind::Image && index < doc.imageLayerCount()) {
        const auto& ii = doc.imageInfo(index);
        if (ii.right > ii.left && ii.bottom > ii.top) {
            g.originalInk = RECT{ii.left, ii.top, ii.right, ii.bottom};
            g.isFullBleedBackground = IsFullBleedBackgroundRect(*g.originalInk, docW, docH);
        }
        const auto& c = ii.currentContainer;
        if (c.width > 0.5 && c.height > 0.5) {
            g.layoutBox = RECT{static_cast<LONG>(std::lround(c.x)), static_cast<LONG>(std::lround(c.y)),
                               static_cast<LONG>(std::lround(c.x + c.width)), static_cast<LONG>(std::lround(c.y + c.height))};
            g.inkBounds = g.layoutBox;
        } else if (g.originalInk) {
            g.inkBounds = g.originalInk;
        }
    }
    const auto active = g.inkBounds ? g.inkBounds : g.layoutBox;
    if (active && docW > 0 && docH > 0) {
        g.outLeft = std::max<LONG>(0, -active->left);
        g.outTop = std::max<LONG>(0, -active->top);
        g.outRight = std::max<LONG>(0, active->right - docW);
        g.outBottom = std::max<LONG>(0, active->bottom - docH);
        g.minMargin = std::min({active->left, active->top, docW - active->right, docH - active->bottom});
    }
    return g;
}

std::pair<int32_t, int32_t> ComputeCanvasAdaptiveShift(const RECT& ink, LONG docW, LONG docH, LONG safeMargin) noexcept {
    int32_t dx = 0;
    int32_t dy = 0;
    if (docW <= 0 || docH <= 0) return {0, 0};
    const LONG m = std::max<LONG>(0, std::min(safeMargin, std::min(docW, docH) / 4));
    if (ink.right > docW - m) {
        dx = static_cast<int32_t>((docW - m) - ink.right);
        if (ink.left + dx < m) dx = static_cast<int32_t>(m - ink.left);
    } else if (ink.left < m) {
        dx = static_cast<int32_t>(m - ink.left);
        if (ink.right + dx > docW - m) dx = static_cast<int32_t>((docW - m) - ink.right);
    }
    if (ink.bottom > docH - m) {
        dy = static_cast<int32_t>((docH - m) - ink.bottom);
        if (ink.top + dy < m) dy = static_cast<int32_t>(m - ink.top);
    } else if (ink.top < m) {
        dy = static_cast<int32_t>(m - ink.top);
        if (ink.bottom + dy > docH - m) dy = static_cast<int32_t>((docH - m) - ink.bottom);
    }
    return {dx, dy};
}

void EvaluateBatchOverflowWarningsAgainstBaseline() {
    if (!g_doc) return;
    const ITextDocument& evalDoc = g_batchSession.trialDoc ? *g_batchSession.trialDoc : *g_doc;
    const auto rectsOverlap = [](const RECT& a, const RECT& b) noexcept {
        return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
    };
    for (auto& [key, edit] : g_batchPending) {
        if (!edit.enabled) continue;
        auto& diags = g_batchSession.diagnostics[key];
        diags.erase(std::remove_if(diags.begin(), diags.end(), [](const BatchRowDiagnostic& d) {
            return d.shortTag == L"超出原框" || d.shortTag == L"超文本框" ||
                   d.shortTag == L"比原来更宽" || d.shortTag == L"原已超框" ||
                   d.shortTag == L"超画布" || d.shortTag == L"重叠";
        }), diags.end());

        const auto geom = ComputeLayerCanvasGeometry(evalDoc, edit.kind, edit.sourceIndex);
        if (!geom.isFullBleedBackground && geom.outsideCanvas()) {
            std::wstring detail;
            if (geom.outRight > 0) detail += L"右+" + std::to_wstring(geom.outRight) + L"px ";
            if (geom.outLeft > 0) detail += L"左+" + std::to_wstring(geom.outLeft) + L"px ";
            if (geom.outBottom > 0) detail += L"下+" + std::to_wstring(geom.outBottom) + L"px ";
            if (geom.outTop > 0) detail += L"上+" + std::to_wstring(geom.outTop) + L"px";
            diags.push_back({false, L"超画布", L"内容超出画布范围：" + detail});
        }
        // Check newly introduced overlap with visible non-full-bleed sibling text/accent layers.
        if (edit.kind == UnifiedLayerKind::Text && geom.inkBounds) {
            const auto baseGeom = ComputeLayerCanvasGeometry(*g_doc, edit.kind, edit.sourceIndex);
            for (const auto& other : g_allUnifiedLayers) {
                if (other.kind != UnifiedLayerKind::Text && other.kind != UnifiedLayerKind::Image) continue;
                if (other.kind == edit.kind && other.sourceIndex == edit.sourceIndex) continue;
                if (!BatchLayerVisible(other.kind, other.sourceIndex)) continue;
                const auto oGeom = ComputeLayerCanvasGeometry(evalDoc, other.kind, other.sourceIndex);
                if (oGeom.isFullBleedBackground || !oGeom.inkBounds) continue;
                if (oGeom.inkBounds->right - oGeom.inkBounds->left > static_cast<LONG>(evalDoc.documentWidth() * 3 / 4) &&
                    oGeom.inkBounds->bottom - oGeom.inkBounds->top > static_cast<LONG>(evalDoc.documentHeight() * 3 / 4)) continue;
                const bool nowHits = rectsOverlap(*geom.inkBounds, *oGeom.inkBounds);
                const bool beforeHit = baseGeom.inkBounds && rectsOverlap(*baseGeom.inkBounds, *oGeom.inkBounds);
                if (nowHits && !beforeHit) {
                    diags.push_back({false, L"重叠", L"与图层「" + BatchLayerName(other.kind, other.sourceIndex) + L"」重叠"});
                    break;
                }
            }
        }
        if (edit.kind != UnifiedLayerKind::Text) continue;
        if (edit.sourceIndex >= g_batchSession.trialOverflowWarnings.size()) continue;
        const auto& trialWarn = g_batchSession.trialOverflowWarnings[edit.sourceIndex];
        if (!trialWarn.has_value()) continue;
        const bool hadBaselineWarn = edit.sourceIndex < g_batchSession.baselineOverflowWarnings.size() &&
            g_batchSession.baselineOverflowWarnings[edit.sourceIndex].has_value();
        const auto& li = evalDoc.info(edit.sourceIndex);
        if (li.paragraphText && li.hasTextBox) {
            if (!hadBaselineWarn) {
                diags.push_back({false, L"超文本框", L"实际排版超出段落框，可缩字或拉宽文本框"});
            } else {
                diags.push_back({false, L"原已超框", L"原稿已超出段落框，请检查排版"});
            }
        } else {
            if (!hadBaselineWarn) {
                diags.push_back({false, L"比原来更宽", L"点文字新内容超出原字形范围"});
            }
        }
    }
}

void PullBatchRowIntoCanvas(size_t key) {
    if (!g_doc) return;
    UnifiedLayerKind kind{}; size_t idx = 0;
    if (!DecodeBatchKey(key, kind, idx)) return;
    const ITextDocument& evalDoc = g_batchSession.trialDoc ? *g_batchSession.trialDoc : *g_doc;
    const auto geom = ComputeLayerCanvasGeometry(evalDoc, kind, idx);
    if (geom.isFullBleedBackground || !geom.outsideCanvas()) return;
    const auto active = geom.inkBounds ? geom.inkBounds : geom.layoutBox;
    if (!active) return;
    const LONG docW = static_cast<LONG>(evalDoc.documentWidth());
    const LONG docH = static_cast<LONG>(evalDoc.documentHeight());
    const LONG safeMargin = std::max<LONG>(0, std::lround(std::min(docW, docH) * 0.04));
    const auto [dx, dy] = ComputeCanvasAdaptiveShift(*active, docW, docH, safeMargin);
    EnsureBatchBaseline();
    auto& edit = g_batchPending[key];
    edit.kind = kind;
    edit.sourceIndex = idx;
    edit.enabled = true;
    if (kind == UnifiedLayerKind::Text) {
        edit.canvasShiftApplied = true;
        edit.shiftX += dx;
        edit.shiftY += dy;
        // If text is wider than the canvas usable span, enable auto-shrink fallback for paragraph text.
        const LONG usableW = docW - safeMargin * 2;
        if (active->right - active->left > usableW && evalDoc.info(idx).paragraphText && evalDoc.info(idx).hasTextBox) {
            edit.autoFitEnabled = true;
            if (edit.autoFitMinFontSize < 6.0)
                edit.autoFitMinFontSize = std::max(6.0, std::floor(evalDoc.info(idx).editedFontSize * 0.7));
        }
        g_batchSession.statusHint = L"已拉回画布（dx=" + std::to_wstring(dx) + L", dy=" + std::to_wstring(dy) + L"）";
    } else if (kind == UnifiedLayerKind::Image && idx < g_doc->imageLayerCount()) {
        const auto& ii = g_doc->imageInfo(idx);
        const bool hadTransform = edit.transformOverridden;
        edit.transformOverridden = true;
        edit.offsetX = (hadTransform ? edit.offsetX : ii.offsetX) + dx;
        edit.offsetY = (hadTransform ? edit.offsetY : ii.offsetY) + dy;
        if (!edit.fitModeOverridden) edit.fitMode = ImageFitMode::Contain;
        edit.fitModeOverridden = true;
        g_batchSession.statusHint = L"图片已内收并完整显示";
    }
    BuildAndQueueBatchTrial(true);
    UpdateBatchPropertyControls();
}

bool TryAutoFitTextInDoc(ITextDocument& doc, size_t index, double minFontSize, double& outSize, std::wstring& outErr) {
    outErr.clear();
    if (index >= doc.layerCount()) { outErr = L"文字图层索引无效"; return false; }
    const auto& li = doc.info(index);
    if (!li.paragraphText || !li.hasTextBox) {
        outErr = L"仅拥有明确段落框的文字层支持自动缩字";
        return false;
    }
    if (!TextVisualEditCapability(doc, index)) {
        outErr = L"当前文字层不支持修改字号";
        return false;
    }
    const double startSize = std::clamp(li.editedFontSize > 0.0 ? li.editedFontSize : li.originalFontSize, 6.0, 200.0);
    const double safeMin = std::clamp(minFontSize > 0.0 ? minFontSize : std::floor(startSize * 0.85), 6.0, startSize);
    auto baseSpec = doc.textRenderSpec(index);
    if (!baseSpec) { outErr = L"无法读取文字排版参数"; return false; }
    double sx = std::hypot(baseSpec->transform_xx, baseSpec->transform_xy);
    double sy = std::hypot(baseSpec->transform_yx, baseSpec->transform_yy);
    if (baseSpec->has_reference_raster_ink && baseSpec->has_bounding_box) {
        const double refW = baseSpec->reference_ink_right - baseSpec->reference_ink_left;
        const double refH = baseSpec->reference_ink_bottom - baseSpec->reference_ink_top;
        const double bbW = baseSpec->bounding_right - baseSpec->bounding_left;
        const double bbH = baseSpec->bounding_bottom - baseSpec->bounding_top;
        if (refW > 1.0 && refH > 1.0 && std::fabs(bbW) > 1e-6 && std::fabs(bbH) > 1e-6) {
            sx = std::fabs(refW / bbW);
            sy = std::fabs(refH / bbH);
        }
    }
    const double ex = sx > 1e-6 ? sx : 1.0;
    const double ey = sy > 1e-6 ? sy : 1.0;
    const double boxW = (baseSpec->text_box_right - baseSpec->text_box_left) * ex;
    const double boxH = (baseSpec->text_box_bottom - baseSpec->text_box_top) * ey;
    if (!(boxW > 1.0 && boxH > 1.0)) {
        outErr = L"段落框尺寸无效";
        return false;
    }
    const double originDocX = baseSpec->origin_x + baseSpec->text_box_left * ex;
    const double originDocY = baseSpec->origin_y + baseSpec->text_box_top * ey;
    constexpr double kTol = 2.0;

    auto fitsAt = [&](double pt) -> bool {
        try {
            psdtext::TextRenderSpec s = *baseSpec;
            s.font_size = pt;
            auto raster = RasterizePsdTextLayer(s);
            const double rw = static_cast<double>(raster.right - raster.left);
            const double rh = static_cast<double>(raster.bottom - raster.top);
            if (rw <= 0.0 || rh <= 0.0) return true;
            if (rw > boxW + kTol || rh > boxH + kTol) return false;
            if (raster.bottom > static_cast<int32_t>(std::ceil(originDocY + boxH + kTol))) return false;
            if (raster.right > static_cast<int32_t>(std::ceil(originDocX + boxW + kTol))) return false;
            return true;
        } catch (...) {
            return false;
        }
    };

    const auto best = qiewer::psdbatch::ComputeAutoFitFontSize(startSize, safeMin, 1.0, fitsAt);
    if (!best.has_value()) return false;
    outSize = *best;
    return true;
}

void ApplySingleEditToWorkingDoc(
    ITextDocument& working,
    size_t key,
    BatchPendingEdit& edit,
    std::vector<BatchRowDiagnostic>& diags,
    bool decodeFromDiskIfNeeded) {
    (void)key;
    if (!edit.enabled) return;
    if (!edit.importError.empty()) {
        diags.push_back({true, L"导入错误", edit.importError});
        return;
    }
    if (edit.kind == UnifiedLayerKind::Text) {
        if (edit.sourceIndex >= working.layerCount()) {
            diags.push_back({true, L"图层缺失", L"目标文字图层不存在"});
            return;
        }
        auto& li = working.info(edit.sourceIndex);
        if (!g_fontCatalogReady) {
            diags.push_back({true, L"字体未就绪", L"系统字体尚未就绪，暂不能修改文字"});
            return;
        }
        const auto capability = TextVisualEditCapability(working, edit.sourceIndex);
        if (!capability) {
            diags.push_back({true, L"不可编辑", capability.reason});
            return;
        }
        if (edit.explicitClear) {
            li.editedText.clear();
        } else if (edit.contentOverridden) {
            li.editedText = edit.newContent;
        }
        if (edit.fontSizeOverridden) {
            if (!TextVisualEditCapability(working, edit.sourceIndex)) {
                diags.push_back({true, L"字号受限", L"该文字层不支持修改字号"});
            } else {
                const double clamped = std::clamp(edit.fontSize, 6.0, 200.0);
                li.editedFontSize = clamped;
                li.fontSizeChanged = std::fabs(li.editedFontSize - li.originalFontSize) > 1e-4;
            }
        }
        if (edit.autoFitEnabled && li.paragraphText && li.hasTextBox &&
            TextVisualEditCapability(working, edit.sourceIndex).supported) {
            const double minPt = edit.autoFitMinFontSize >= 6.0
                ? edit.autoFitMinFontSize
                : std::max(6.0, std::floor(li.editedFontSize * 0.85));
            double fitted = 0.0;
            std::wstring fitErr;
            if (TryAutoFitTextInDoc(working, edit.sourceIndex, minPt, fitted, fitErr)) {
                edit.autoFitResultSize = fitted;
                edit.autoFitFailed = false;
                li.editedFontSize = fitted;
                li.fontSizeChanged = std::fabs(li.editedFontSize - li.originalFontSize) > 1e-4;
            } else {
                edit.autoFitFailed = true;
                if (!fitErr.empty()) {
                    diags.push_back({false, L"无法缩字", fitErr});
                } else {
                    diags.push_back({false, L"已达下限", L"缩小至最小字号仍可能超出段落框，请精简文案"});
                }
            }
        }
        if (edit.canvasShiftApplied) {
            li.translationX = std::clamp(li.translationX + edit.shiftX, -1000000, 1000000);
            li.translationY = std::clamp(li.translationY + edit.shiftY, -1000000, 1000000);
        }
        RecomputeTextLayerDirty(li);
        const size_t editKey = BatchKey(UnifiedLayerKind::Text, edit.sourceIndex);
        const auto clampIt = g_batchSession.autoClampByKey.find(editKey);
        const bool autoClampOn = (clampIt == g_batchSession.autoClampByKey.end()) ? true : clampIt->second;
        if (autoClampOn) {
            const auto geom = ComputeLayerCanvasGeometry(working, UnifiedLayerKind::Text, edit.sourceIndex);
            if (!geom.isFullBleedBackground && geom.outsideCanvas()) {
                const auto active = geom.inkBounds ? geom.inkBounds : geom.layoutBox;
                const LONG docW = static_cast<LONG>(working.documentWidth());
                const LONG docH = static_cast<LONG>(working.documentHeight());
                const LONG safeMargin = std::max<LONG>(0, std::lround(std::min(docW, docH) * 0.04));
                if (active) {
                    const auto [dx, dy] = ComputeCanvasAdaptiveShift(*active, docW, docH, safeMargin);
                    if (dx != 0 || dy != 0) {
                        li.translationX = std::clamp(li.translationX + dx, -1000000, 1000000);
                        li.translationY = std::clamp(li.translationY + dy, -1000000, 1000000);
                    }
                    const LONG usableW = docW - safeMargin * 2;
                    if (!edit.autoFitEnabled && active->right - active->left > usableW &&
                        li.paragraphText && li.hasTextBox && TextVisualEditCapability(working, edit.sourceIndex)) {
                        double fitted = 0.0;
                        std::wstring fitErr;
                        const double minPt = std::max(6.0, std::floor(li.editedFontSize * 0.6));
                        if (TryAutoFitTextInDoc(working, edit.sourceIndex, minPt, fitted, fitErr)) {
                            li.editedFontSize = fitted;
                            li.fontSizeChanged = std::fabs(li.editedFontSize - li.originalFontSize) > 1e-4;
                        }
                    }
                    RecomputeTextLayerDirty(li);
                }
            }
        }
    } else if (edit.kind == UnifiedLayerKind::Image) {
        if (edit.sourceIndex >= working.imageLayerCount()) {
            diags.push_back({true, L"图层缺失", L"目标图片图层不存在"});
            return;
        }
        auto& ii = working.imageInfo(edit.sourceIndex);
        const auto replCap = working.imageSourceReplacementCapability(edit.sourceIndex);
        const bool replacingSource = edit.contentOverridden && !edit.newContent.empty();
        if (replacingSource && !replCap) {
            diags.push_back({true, L"不可替换", replCap.reason.empty() ? L"该图层不支持替换图片" : replCap.reason});
            return;
        }
        if (replacingSource) {
            if (!edit.decodedImage && decodeFromDiskIfNeeded) {
                try {
                    edit.decodedImage = BatchLoadDecodedImageCached(std::filesystem::path(edit.newContent));
                } catch (const std::exception& e) {
                    diags.push_back({true, L"解码失败", L"无法读取图片：" + Utf8ToWide(e.what())});
                    return;
                }
            }
            if (!edit.decodedImage) {
                diags.push_back({true, L"无素材", L"未加载替换图片像素"});
                return;
            }
            if (!ii.sourceImage) {
                PrepareEmptyLayerImport(ii, *edit.decodedImage);
                if (ii.emptyLayer) {
                    diags.push_back({false, L"无原区域", L"空图层导入采用默认放置规则"});
                }
            }
            ii.sourceImage = edit.decodedImage;
            ii.replacementPath = edit.newContent;
            ii.sourceWidth = edit.decodedImage->width;
            ii.sourceHeight = edit.decodedImage->height;
            // Default for batch replacement: framed crop + Cover (preserve template layout, no blank margins).
            const bool canFree = !ii.smartObject || working.canRewriteSmartObjectBounds(edit.sourceIndex);
            const bool wantFree = edit.freeBoundsOverridden && edit.freeBounds && canFree;
            const ImageFitMode targetFit = edit.fitModeOverridden
                ? edit.fitMode
                : (wantFree ? ImageFitMode::Contain : ImageFitMode::Cover);
            if (wantFree) {
                ApplyFreeBoundsFitPlacement(ii, targetFit, false);
            } else {
                ii.currentContainer = ii.originalContainer;
                ii.containerMode = ContainerMode::Original;
                ii.removedBaseValid = false;
                ii.removedScale = 1.0;
                SyncImageBoundsFromContainer(ii);
                ii.fitMode = targetFit;
            }
        } else if (edit.freeBoundsOverridden || edit.fitModeOverridden) {
            const bool canFree = !ii.smartObject || working.canRewriteSmartObjectBounds(edit.sourceIndex);
            const bool wantFree = edit.freeBoundsOverridden
                ? (edit.freeBounds && canFree)
                : (ii.containerMode == ContainerMode::Removed);
            const ImageFitMode targetFit = edit.fitModeOverridden ? edit.fitMode : ii.fitMode;
            if (wantFree) {
                ApplyFreeBoundsFitPlacement(ii, targetFit, true);
            } else {
                ii.currentContainer = ii.originalContainer;
                ii.containerMode = ContainerMode::Original;
                ii.removedBaseValid = false;
                ii.removedScale = 1.0;
                SyncImageBoundsFromContainer(ii);
                ii.fitMode = (targetFit == ImageFitMode::Center) ? ImageFitMode::Contain : targetFit;
            }
        }
        if (edit.transformOverridden) {
            ii.userScale = std::clamp(edit.userScale, 0.25, 4.0);
            ii.offsetX = edit.offsetX;
            ii.offsetY = edit.offsetY;
            ii.imageRotation = edit.imageRotation;
        }
        ii.pendingRaster.reset();
        ii.dirty = true;

        // Analyze crop ratio & upscaling warnings.
        const double targetW = ii.currentContainer.width > 0.5 ? ii.currentContainer.width
            : static_cast<double>(std::max(0, ii.right - ii.left));
        const double targetH = ii.currentContainer.height > 0.5 ? ii.currentContainer.height
            : static_cast<double>(std::max(0, ii.bottom - ii.top));
        if (ii.sourceWidth > 0 && ii.sourceHeight > 0 && targetW > 0.5 && targetH > 0.5) {
            const ImagePlacement placed = ResolveImagePlacement(
                ii.sourceWidth, ii.sourceHeight, targetW, targetH,
                ii.fitMode, ii.userScale, ii.offsetX, ii.offsetY);
            if (placed.width > ii.sourceWidth + 0.5 || placed.height > ii.sourceHeight + 0.5) {
                diags.push_back({false, L"素材需放大", L"素材像素小于目标区域，可能会变糊"});
            }
            if (ii.hasPixelMask || ii.hasVectorMask) {
                diags.push_back({false, L"检查蒙版", L"请检查蒙版内构图"});
            } else {
                const double cropFrac = qiewer::psdbatch::EstimateImageCropFraction(
                    ii.sourceWidth, ii.sourceHeight, targetW, targetH,
                    placed.width, placed.height, ii.offsetX, ii.offsetY, ii.imageRotation);
                if (cropFrac >= 0.25) {
                    const int pct = static_cast<int>(std::lround(cropFrac * 100.0));
                    diags.push_back({false, L"裁切较多",
                        L"约 " + std::to_wstring(pct) + L"% 内容超出当前容器区域"});
                }
            }
        }

        // Shared embedded Smart Object propagation (source only; transforms stay instance-local).
        if (replacingSource && ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
            size_t siblingCount = 1;
            for (size_t j = 0; j < working.imageLayerCount(); ++j) {
                if (j == edit.sourceIndex) continue;
                auto& other = working.imageInfo(j);
                if (!other.smartObjectEmbedded || other.smartObjectId != ii.smartObjectId) continue;
                other.sourceImage = ii.sourceImage;
                other.replacementPath = ii.replacementPath;
                other.sourceWidth = ii.sourceWidth;
                other.sourceHeight = ii.sourceHeight;
                other.pendingRaster.reset();
                other.dirty = true;
                ++siblingCount;
            }
            if (siblingCount > 1) {
                diags.push_back({false, L"共享 " + std::to_wstring(siblingCount) + L" 实例",
                    L"同时影响 " + std::to_wstring(siblingCount) + L" 个引用实例"});
            }
        }
    }
}

void BuildAndQueueBatchTrial(bool keepCompareMode) {
    if (!g_doc) return;
    if (!BatchHasDraft()) {
        ClearBatchDraftState(true);
        UpdateBatchFooterAndHeaderUi();
        return;
    }
    EnsureBatchBaseline();
    g_batchSession.diagnostics.clear();
    if (!keepCompareMode) g_batchSession.compareBefore = false;

    auto working = g_batchSession.baselineDoc ? g_batchSession.baselineDoc->snapshot() : SnapshotPsdDocument(-1);
    if (!working) {
        g_batchSession.statusHint = L"无法创建试排快照。";
        UpdateBatchFooterAndHeaderUi();
        return;
    }

    // Check shared embedded Smart Object conflicts across enabled image edits.
    std::unordered_map<std::wstring, std::pair<std::wstring, size_t>> smartSources;
    std::unordered_set<size_t> conflictedKeys;
    for (const auto& [key, edit] : g_batchPending) {
        if (!edit.enabled || edit.kind != UnifiedLayerKind::Image || !edit.contentOverridden || edit.newContent.empty()) continue;
        if (edit.sourceIndex >= working->imageLayerCount()) continue;
        const auto& ii = working->imageInfo(edit.sourceIndex);
        if (!ii.smartObjectEmbedded || ii.smartObjectId.empty()) continue;
        const std::wstring normalized = std::filesystem::path(edit.newContent).lexically_normal().wstring();
        auto [it, inserted] = smartSources.emplace(ii.smartObjectId, std::make_pair(normalized, key));
        if (!inserted && _wcsicmp(it->second.first.c_str(), normalized.c_str()) != 0) {
            conflictedKeys.insert(key);
            conflictedKeys.insert(it->second.second);
        }
    }
    for (size_t ck : conflictedKeys) {
        g_batchSession.diagnostics[ck].push_back({true, L"源冲突",
            L"同一个嵌入智能对象的多个实例指定了不同替换图"});
    }

    bool anyApplied = false;
    std::vector<BatchImageDecode> imageDecodes;
    for (auto& [key, edit] : g_batchPending) {
        if (!edit.enabled) continue;
        if (g_batchSession.layoutChangedWarning) {
            g_batchSession.diagnostics[key].push_back({false, L"版面变化", L"版面有变化，请检查试排"});
        }
        if (conflictedKeys.count(key)) continue;
        if (edit.kind == UnifiedLayerKind::Image && edit.contentOverridden &&
            !edit.newContent.empty() && !edit.decodedImage && edit.importError.empty()) {
            BatchImageDecode request;
            request.key = key;
            request.path = edit.newContent;
            imageDecodes.push_back(std::move(request));
            continue;
        }
        ApplySingleEditToWorkingDoc(*working, key, edit, g_batchSession.diagnostics[key], false);
        anyApplied = true;
    }

    const uint64_t seq = ++g_batchSession.draftSequence;
    g_batchSession.trialDoc = working;
    g_batchSession.trialPreviewReady = false;
    if (anyApplied || !imageDecodes.empty()) {
        g_batchSession.statusHint = L"正在更新试排…";
        QueueBatchTrialPreviewAsync(working, seq, std::move(imageDecodes));
    } else {
        g_batchSession.trialBusy = false;
        g_batchSession.trialReadySequence = seq;
        g_batchSession.trialPreviewReady = true;
        g_batchSession.trialBgra.clear();
        g_batchSession.trialViewportScene.reset();
        g_batchSession.statusHint.clear();
    }
    UpdateBatchFooterAndHeaderUi();
    if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

void ScheduleBatchTrialPreview() {
    if (!g_hwnd) return;
    ++g_batchSession.draftSequence;
    g_batchSession.trialPreviewReady = false;
    g_batchSession.trialBusy = true;
    g_batchSession.statusHint = L"正在更新试排…";
    KillTimer(g_hwnd, IDT_BATCH_TRIAL_DEBOUNCE);
    SetTimer(g_hwnd, IDT_BATCH_TRIAL_DEBOUNCE, BATCH_TRIAL_DEBOUNCE_MS, nullptr);
    UpdateBatchFooterAndHeaderUi();
}

void PopulateBatchList(bool preserveScrollAndSelection = true) {
    if (!g_batchList || !g_doc) return;
    RebuildBatchGroupPaths();
    const int prevTop = preserveScrollAndSelection
        ? std::max(0, static_cast<int>(SendMessageW(g_batchList, LB_GETTOPINDEX, 0, 0))) : 0;
    std::optional<size_t> topKey;
    if (preserveScrollAndSelection && prevTop >= 0 && static_cast<size_t>(prevTop) < g_batchSession.visibleKeys.size()) {
        topKey = g_batchSession.visibleKeys[static_cast<size_t>(prevTop)];
    }
    const std::optional<size_t> prevActive = g_batchSession.activeKey;
    const std::unordered_set<size_t> prevSelected = g_batchSession.selectedKeys;

    const std::wstring query = g_batchSearchEdit ? Lower(GetWindowTextString(g_batchSearchEdit)) : std::wstring{};
    const int typeFilter = g_batchSession.typeFilter == 1 ? 1 : 0; // 0=文本, 1=图片
    const int reviewFilter = BatchHasDraft() ? g_batchSession.reviewFilter : 0; // 0=全部, 1=已修改, 2=仅问题

    struct CandidateRow {
        size_t key = 0;
        UnifiedLayerKind kind = UnifiedLayerKind::Text;
        size_t sourceIndex = 0;
        int sortRank = 3; // 0=error, 1=warning, 2=modified, 3=unmodified
        size_t stackIndex = 0;
        bool hasDocRect = false;
        LONG docTop = 0;
        LONG docLeft = 0;
        size_t originalOrder = 0;
    };
    std::vector<CandidateRow> rows;
    size_t order = 0;
    for (const auto& ref : g_allUnifiedLayers) {
        if (ref.kind != UnifiedLayerKind::Text && ref.kind != UnifiedLayerKind::Image) continue;
        if (typeFilter == 0 && ref.kind != UnifiedLayerKind::Text) continue;
        if (typeFilter == 1 && ref.kind != UnifiedLayerKind::Image) continue;
        const size_t key = BatchKey(ref.kind, ref.sourceIndex);
        const auto pit = g_batchPending.find(key);
        const bool isModified = (pit != g_batchPending.end());
        if (ref.kind == UnifiedLayerKind::Image && !isModified &&
            (!g_doc || ref.sourceIndex >= g_doc->imageLayerCount() ||
             !g_doc->imageSourceReplacementCapability(ref.sourceIndex).supported)) {
            continue;
        }
        bool hasErr = false, hasWarn = false;
        BatchKeySeverity(key, hasErr, hasWarn);
        if (reviewFilter == 1 && !isModified) continue;
        if (reviewFilter == 2 && !hasErr && !hasWarn) continue;

        const std::wstring layerName = BatchLayerName(ref.kind, ref.sourceIndex);
        const std::wstring groupPath = BatchGroupPath(ref.kind, ref.sourceIndex);
        const std::wstring current = BatchCurrentContent(ref.kind, ref.sourceIndex);
        const std::wstring nextText = (pit != g_batchPending.end()) ? pit->second.newContent : std::wstring{};
        if (!query.empty()) {
            const std::wstring haystack = Lower(layerName + L" " + groupPath + L" " + current + L" " + nextText);
            if (haystack.find(query) == std::wstring::npos &&
                g_batchSession.inlineEditKey != std::optional<size_t>(key) &&
                g_batchSession.expandedKey != std::optional<size_t>(key)) continue;
        }
        int rank = 3;
        if (hasErr) rank = 0;
        else if (hasWarn) rank = 1;
        else if (isModified) rank = 2;
        const auto docRc = BatchLayerDocRect(*g_doc, ref.kind, ref.sourceIndex);
        rows.push_back({key, ref.kind, ref.sourceIndex, rank, ref.stackIndex,
            docRc.has_value(), docRc ? docRc->top : 0, docRc ? docRc->left : 0, order++});
    }

    // Visual order: top-to-bottom (6px row tolerance) -> top layer above bottom (stackIndex desc) -> left-to-right.
    // Review filter always keeps Error > Warning > Modified ahead of item ordering.
    std::stable_sort(rows.begin(), rows.end(), [reviewFilter](const CandidateRow& a, const CandidateRow& b) {
        if (reviewFilter > 0 && a.sortRank != b.sortRank) return a.sortRank < b.sortRank;
        if (g_batchSession.sortByVisualOrder) {
            if (a.hasDocRect != b.hasDocRect) return a.hasDocRect;
            if (a.hasDocRect && b.hasDocRect) {
                if (std::abs(a.docTop - b.docTop) > 6) return a.docTop < b.docTop;
                if (a.stackIndex != b.stackIndex) return a.stackIndex > b.stackIndex;
                if (a.docLeft != b.docLeft) return a.docLeft < b.docLeft;
            }
        }
        return a.originalOrder < b.originalOrder;
    });

    g_batchSession.applyingListSelection = true;
    SendMessageW(g_batchList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_batchList, LB_RESETCONTENT, 0, 0);
    g_batchSession.visibleKeys.clear();
    g_batchSession.visibleKeys.reserve(rows.size());
    int restoredFocusIdx = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const auto& r = rows[static_cast<size_t>(i)];
        g_batchSession.visibleKeys.push_back(r.key);
        std::wstring title = BatchRowPrimaryText(r.kind, r.sourceIndex);
        SendMessageW(g_batchList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
        SendMessageW(g_batchList, LB_SETITEMDATA, i, static_cast<LPARAM>(r.key));
        const bool selected = prevSelected.count(r.key) != 0 || (prevActive && *prevActive == r.key);
        if (selected) {
            SendMessageW(g_batchList, LB_SETSEL, TRUE, i);
        }
        if (prevActive && *prevActive == r.key) {
            SendMessageW(g_batchList, LB_SETCARETINDEX, i, FALSE);
            restoredFocusIdx = i;
        }
    }
    if (restoredFocusIdx < 0 && !rows.empty() && !prevActive) {
        SendMessageW(g_batchList, LB_SETSEL, TRUE, 0);
        SendMessageW(g_batchList, LB_SETCARETINDEX, 0, FALSE);
        g_batchSession.activeKey = rows.front().key;
        g_batchSession.selectedKeys = {rows.front().key};
    }
    if (g_batchSession.expandedKey &&
        std::find(g_batchSession.visibleKeys.begin(), g_batchSession.visibleKeys.end(),
                  *g_batchSession.expandedKey) == g_batchSession.visibleKeys.end()) {
        g_batchSession.expandedKey.reset();
    }
    if (g_hwnd) SyncBatchListItemHeights(g_hwnd);
    if (preserveScrollAndSelection && !rows.empty()) {
        int anchor = std::min(prevTop, static_cast<int>(rows.size()) - 1);
        if (topKey) {
            const auto found = std::find(g_batchSession.visibleKeys.begin(), g_batchSession.visibleKeys.end(), *topKey);
            if (found != g_batchSession.visibleKeys.end())
                anchor = static_cast<int>(found - g_batchSession.visibleKeys.begin());
        }
        SendMessageW(g_batchList, LB_SETTOPINDEX, anchor, 0);
    }
    SendMessageW(g_batchList, WM_SETREDRAW, TRUE, 0);
    g_batchSession.applyingListSelection = false;
    InvalidateRect(g_batchList, nullptr, FALSE);
    UpdateBatchPropertyControls();
    UpdateBatchFooterAndHeaderUi();
    PositionBatchExpandedControls();
}

std::optional<std::pair<UnifiedLayerKind,size_t>> SelectedBatchRef() {
    if (g_batchSession.activeKey) {
        UnifiedLayerKind kind{};
        size_t index = 0;
        if (DecodeBatchKey(*g_batchSession.activeKey, kind, index)) {
            return std::make_pair(kind, index);
        }
    }
    if (!g_batchList) return std::nullopt;
    const int row = static_cast<int>(SendMessageW(g_batchList, LB_GETCARETINDEX, 0, 0));
    if (row < 0 || static_cast<size_t>(row) >= g_batchSession.visibleKeys.size()) return std::nullopt;
    UnifiedLayerKind kind{}; size_t index=0;
    if (!DecodeBatchKey(g_batchSession.visibleKeys[static_cast<size_t>(row)], kind, index)) return std::nullopt;
    return std::make_pair(kind,index);
}

void StageBatchTextDraft(size_t key, const std::wstring& input) {
    const std::wstring value = EditControlToPsdText(input);
    UnifiedLayerKind kind{};
    size_t index = 0;
    if (!DecodeBatchKey(key, kind, index) || kind != UnifiedLayerKind::Text || !g_doc || index >= g_doc->layerCount()) return;
    if (!TextVisualEditCapability(*g_doc, index)) return;
    const auto& li = g_doc->info(index);
    auto it = g_batchPending.find(key);
    if ((it == g_batchPending.end() && value == li.editedText) ||
        (it != g_batchPending.end() && it->second.contentOverridden && it->second.newContent == value)) return;
    EnsureBatchBaseline();
    if (value == li.editedText && (it == g_batchPending.end() || (!it->second.fontSizeOverridden && !it->second.autoFitOverridden))) {
        if (it != g_batchPending.end()) {
            g_batchPending.erase(it);
            g_batchSession.diagnostics.erase(key);
        }
    } else {
        auto& edit = g_batchPending[key];
        edit.kind = UnifiedLayerKind::Text;
        edit.sourceIndex = index;
        edit.newContent = value;
        edit.contentOverridden = true;
        edit.explicitClear = value.empty();
        if (!edit.autoFitOverridden) {
            edit.autoFitEnabled = (li.paragraphText && li.hasTextBox);
            edit.autoFitMinFontSize = std::max(6.0, std::floor(li.editedFontSize * 0.85));
        }
        edit.enabled = true;
        edit.importError.clear();
    }
    if (!BatchHasDraft()) {
        ClearBatchDraftState(true);
    } else {
        ScheduleBatchTrialPreview();
    }
    if (g_batchList) {
        InvalidateRect(g_batchList, nullptr, FALSE);
    }
    UpdateBatchFooterAndHeaderUi();
}

void StageBatchImageFile(size_t key, const std::wstring& path) {
    UnifiedLayerKind kind{};
    size_t index = 0;
    if (!DecodeBatchKey(key, kind, index) || kind != UnifiedLayerKind::Image || !g_doc || index >= g_doc->imageLayerCount()) return;
    if (path.empty() || !g_doc->imageSourceReplacementCapability(index)) return;
    EnsureBatchBaseline();
    auto& edit = g_batchPending[key];
    edit.kind = UnifiedLayerKind::Image;
    edit.sourceIndex = index;
    edit.newContent = path;
    edit.contentOverridden = true;
    edit.decodedImage.reset();
    edit.decodedThumbnail.reset();
    edit.enabled = true;
    edit.importError.clear();
    ScheduleBatchTrialPreview();
    UpdateBatchPropertyControls();
    if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
    UpdateBatchFooterAndHeaderUi();
}

void StageBatchCurrentRow() {
    const auto selected = SelectedBatchRef();
    if (!selected) return;
    const std::wstring value = g_batchNewContentEdit ? GetWindowTextString(g_batchNewContentEdit) : std::wstring{};
    const size_t key = BatchKey(selected->first, selected->second);
    if (selected->first == UnifiedLayerKind::Text) {
        StageBatchTextDraft(key, value);
    } else if (selected->first == UnifiedLayerKind::Image) {
        StageBatchImageFile(key, value);
    }
}

void ResetBatchRow(size_t key) {
    g_batchPending.erase(key);
    g_batchSession.diagnostics.erase(key);
    if (!BatchHasDraft()) {
        ClearBatchDraftState(true);
    } else {
        BuildAndQueueBatchTrial();
    }
    UpdateBatchPropertyControls();
    if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
    UpdateBatchFooterAndHeaderUi();
}

void ChooseBatchImage() {
    const auto selected = SelectedBatchRef();
    if (!selected || selected->first != UnifiedLayerKind::Image || !g_doc ||
        selected->second >= g_doc->imageLayerCount() ||
        !g_doc->imageSourceReplacementCapability(selected->second).supported) return;
    wchar_t fileBuf[32768]{};
    std::wstring filter = L"图片";
    filter.push_back(L'\0');
    for (const auto& ext : BatchSupportedImageExts()) {
        if (filter.back() != L'\0') filter.push_back(L';');
        filter += L"*" + ext;
    }
    filter.append(2u, L'\0');
    OPENFILENAMEW ofn{}; ofn.lStructSize=sizeof(ofn); ofn.hwndOwner=g_hwnd; ofn.lpstrFilter=filter.c_str();
    ofn.lpstrFile=fileBuf; ofn.nMaxFile=static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) {
        const size_t key = BatchKey(selected->first, selected->second);
        StageBatchImageFile(key, fileBuf);
        if (g_batchNewContentEdit) {
            g_loadingUi = true;
            SetWindowTextW(g_batchNewContentEdit, fileBuf);
            g_loadingUi = false;
        }
    }
}

void JumpToNextBatchIssue() {
    if (g_batchSession.visibleKeys.empty()) return;
    size_t startIdx = 0;
    if (g_batchSession.activeKey) {
        for (size_t i = 0; i < g_batchSession.visibleKeys.size(); ++i) {
            if (g_batchSession.visibleKeys[i] == *g_batchSession.activeKey) {
                startIdx = (i + 1) % g_batchSession.visibleKeys.size();
                break;
            }
        }
    }
    for (size_t step = 0; step < g_batchSession.visibleKeys.size(); ++step) {
        const size_t idx = (startIdx + step) % g_batchSession.visibleKeys.size();
        const size_t key = g_batchSession.visibleKeys[idx];
        const auto pit = g_batchPending.find(key);
        if (pit != g_batchPending.end() && !pit->second.enabled) continue;
        bool hasErr = false, hasWarn = false;
        BatchKeySeverity(key, hasErr, hasWarn);
        if (!hasErr && !hasWarn) continue;
        g_batchSession.activeKey = key;
        g_batchSession.selectedKeys = {key};
        g_batchSession.expandedKey = key;
        if (g_batchList) {
            g_batchSession.applyingListSelection = true;
            SendMessageW(g_batchList, LB_SETSEL, FALSE, -1);
            SendMessageW(g_batchList, LB_SETSEL, TRUE, static_cast<LPARAM>(idx));
            SendMessageW(g_batchList, LB_SETCARETINDEX, static_cast<WPARAM>(idx), FALSE);
            if (g_hwnd) SyncBatchListItemHeights(g_hwnd);
            BatchListEnsureVisible(static_cast<int>(idx));
            g_batchSession.applyingListSelection = false;
        }
        UnifiedLayerKind k{}; size_t si = 0;
        if (DecodeBatchKey(key, k, si) && g_doc) {
            if (auto rect = BatchLayerDocRect(*g_doc, k, si)) PanCanvasToShowDocRect(*rect, false);
        }
        UpdateBatchPropertyControls();
        PositionBatchExpandedControls();
        if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
        return;
    }
}

void ShowAllBatchIssues() {
    bool hasTextIssue = false, hasImageIssue = false;
    for (const auto& [key, edit] : g_batchPending) {
        if (!edit.enabled) continue;
        bool hasErr = false, hasWarn = false;
        BatchKeySeverity(key, hasErr, hasWarn);
        if (!hasErr && !hasWarn) continue;
        if (edit.kind == UnifiedLayerKind::Text) hasTextIssue = true;
        else if (edit.kind == UnifiedLayerKind::Image) hasImageIssue = true;
    }
    g_batchSession.typeFilter = (!hasTextIssue && hasImageIssue) ? 1 : 0; // 0=文本, 1=图片
    g_batchSession.reviewFilter = 2; // 仅问题
    if (g_batchSearchEdit) {
        g_loadingUi = true;
        SetWindowTextW(g_batchSearchEdit, L"");
        g_loadingUi = false;
    }
    if (g_batchReviewFilterCombo) SendMessageW(g_batchReviewFilterCombo, CB_SETCURSEL, 2, 0);
    PopulateBatchList(false);
    JumpToNextBatchIssue();
}

void ConfirmBatchEdits() {
    CommitBatchInlineText();
    if (!g_doc || g_batchPending.empty()) return;
    if (g_batchSession.compareBefore) {
        g_batchSession.compareBefore = false;
        if (!g_batchSession.trialPreviewReady || g_batchSession.trialReadySequence != g_batchSession.draftSequence) {
            BuildAndQueueBatchTrial(true);
        }
        SetPsdOperationStatus(L"已切换到「改后」视图，请确认试排效果后再次点击「应用」。");
        if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
        UpdateBatchFooterAndHeaderUi();
        return;
    }
    if (g_batchSession.trialBusy || g_batchSession.trialReadySequence != g_batchSession.draftSequence) {
        SetPsdOperationStatus(L"正在更新精确试排，请稍候完成后再应用。");
        return;
    }
    size_t errCount = 0, warnCount = 0;
    BatchIssueCounts(errCount, warnCount);
    if (errCount > 0) {
        SetPsdOperationStatus(L"有 " + std::to_wstring(errCount) + L" 项错误需处理，请修复或取消勾选后再应用。");
        return;
    }
    if (!g_fontCatalogReady && std::any_of(g_batchPending.begin(), g_batchPending.end(), [](const auto& item) {
        return item.second.enabled && item.second.kind == UnifiedLayerKind::Text;
    })) {
        SetPsdOperationStatus(L"系统字体尚未就绪，暂不能批量修改文字。");
        return;
    }
    for (const auto& [key, edit] : g_batchPending) {
        (void)key;
        if (!edit.enabled || edit.kind != UnifiedLayerKind::Text) continue;
        const auto capability = TextVisualEditCapability(*g_doc, edit.sourceIndex);
        if (!capability) {
            SetPsdOperationStatus(L"未执行批量修改：" + capability.reason);
            return;
        }
    }
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    auto working = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline || !working) {
        SetPsdOperationStatus(L"无法创建批量修改快照，本次批量修改未应用。");
        return;
    }

    // One embedded Smart Object source may have multiple placed instances.
    // Batch staging must not silently pick an arbitrary replacement when two
    // rows for the same shared source request different files.
    std::unordered_map<std::wstring, std::wstring> stagedSmartSources;
    for (const auto& [key, edit] : g_batchPending) {
        (void)key;
        if (!edit.enabled || edit.kind != UnifiedLayerKind::Image || !edit.contentOverridden || edit.newContent.empty()) continue;
        if (edit.sourceIndex >= working->imageLayerCount()) continue;
        const auto& ii = working->imageInfo(edit.sourceIndex);
        if (!ii.smartObjectEmbedded || ii.smartObjectId.empty()) continue;
        const std::wstring normalized = std::filesystem::path(edit.newContent).lexically_normal().wstring();
        auto [it, inserted] = stagedSmartSources.emplace(ii.smartObjectId, normalized);
        if (!inserted && _wcsicmp(it->second.c_str(), normalized.c_str()) != 0) {
            MessageBoxW(g_hwnd,
                L"同一个嵌入智能对象的多个实例被指定了不同替换图。\n\n"
                L"这些实例共享源内容，请在本次批量修改中使用同一张替换图。",
                L"批量修改", MB_OK | MB_ICONWARNING);
            return;
        }
    }

    size_t appliedCount = 0;
    try {
        for (auto& [key, edit] : g_batchPending) {
            if (!edit.enabled) continue;
            std::vector<BatchRowDiagnostic> applyDiags;
            ApplySingleEditToWorkingDoc(*working, key, edit, applyDiags, true);
            for (const auto& d : applyDiags) {
                if (d.isError) {
                    throw std::runtime_error(WideToUtf8(d.message));
                }
            }
            ++appliedCount;
        }
    } catch (const std::exception& e) {
        MessageBoxW(g_hwnd, (L"批量修改失败，未提交：\n" + Utf8ToWide(e.what())).c_str(), L"批量修改", MB_OK | MB_ICONERROR);
        return;
    }

    if (appliedCount == 0) {
        ClearBatchDraftState(true);
        PopulateBatchList(true);
        SetPsdOperationStatus(L"没有需要应用的修改。");
        return;
    }

    g_doc = std::move(working);
    const bool committed = CommitOperationFromBaseline(std::move(baseline), L"批量修改");
    ClearBatchDraftState(true);
    ReloadWorkspaceAfterSnapshot(g_editorMode, g_selectedLayer, g_selectedImageLayer);
    PopulateBatchList(true);
    if (committed) {
        SetPsdOperationStatus(L"已应用 " + std::to_wstring(appliedCount) + L" 项批量修改");
    }
}

struct BatchSyncChangeItem {
    bool isError = false;
    bool isImage = false;
    std::wstring layerName;
    std::wstring summaryLine;
};

struct BatchImportAsyncResult {
    uint64_t importGeneration = 0;
    uint64_t sessionGeneration = 0;
    uint64_t documentGeneration = 0;
    std::filesystem::path packageDir;
    bool syncConfirmMode = false;
    bool ok = false;
    std::wstring error;
    bool layoutChanged = false;
    std::wstring layoutMessage;
    std::unordered_map<size_t, BatchPendingEdit> stagedEdits;
    std::vector<BatchSyncChangeItem> changeItems;
    std::unordered_map<size_t, BatchImageFileSignature> imageSignatures;
    std::vector<std::wstring> globalWarnings;
};

std::wstring NormalizeBatchFilePath(const std::filesystem::path& path) {
    if (path.empty()) return {};
    std::error_code ec;
    const std::filesystem::path norm = std::filesystem::weakly_canonical(path, ec);
    const std::wstring raw = (ec ? path.lexically_normal() : norm).wstring();
    return Lower(raw);
}

BatchImageFileSignature CaptureBatchImageSignature(const std::filesystem::path& path) {
    BatchImageFileSignature sig;
    sig.normalizedPath = NormalizeBatchFilePath(path);
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    if (!ec) sig.fileSize = static_cast<uint64_t>(sz);
    ec.clear();
    const auto wt = std::filesystem::last_write_time(path, ec);
    if (!ec) sig.lastWriteTicks = static_cast<int64_t>(wt.time_since_epoch().count());
    return sig;
}

std::wstring FormatBatchSyncPreviewText(const std::wstring& value, size_t maxChars = 60) {
    std::wstring out;
    out.reserve(std::min(value.size(), maxChars + 4));
    for (wchar_t ch : value) {
        if (ch == L'\r') continue;
        if (ch == L'\n') out += L" ↵ ";
        else out.push_back(ch);
        if (out.size() >= maxChars) {
            out += L"…";
            break;
        }
    }
    return out;
}

std::wstring FormatBatchImageFitLabel(ImageFitMode mode) {
    switch (mode) {
        case ImageFitMode::Cover: return L"铺满";
        case ImageFitMode::Contain: return L"完整显示";
        default: return L"默认";
    }
}

bool DirContainsBatchWorkbook(const std::filesystem::path& dir) {
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return false;
    if (std::filesystem::is_regular_file(dir / qiewer::psdbatch::kWorkbookFileName, ec)) return true;
    ec.clear();
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (Lower(entry.path().extension().wstring()) == L".xlsx") return true;
    }
    return false;
}

std::filesystem::path ResolveExistingBatchPackageDir() {
    if (DirContainsBatchWorkbook(g_batchSession.lastPackageDir)) {
        return g_batchSession.lastPackageDir;
    }
    if (g_openPath.empty()) return {};
    const std::filesystem::path psdPath(g_openPath);
    const std::filesystem::path parentDir = psdPath.parent_path();
    std::error_code ec;
    if (parentDir.empty() || !std::filesystem::is_directory(parentDir, ec)) return {};
    std::wstring stem = psdPath.stem().wstring();
    if (stem.empty()) stem = L"PSD";
    const std::wstring prefix = Lower(stem + L"_替换包");
    std::filesystem::path bestDir;
    std::filesystem::file_time_type bestTime{};
    bool found = false;
    for (const auto& entry : std::filesystem::directory_iterator(parentDir, ec)) {
        if (!entry.is_directory(ec)) continue;
        const std::wstring nameLow = Lower(entry.path().filename().wstring());
        const bool exactMatch = (nameLow == prefix);
        bool numberedMatch = false;
        if (!exactMatch && nameLow.rfind(prefix + L"_", 0) == 0 && nameLow.size() > prefix.size() + 1) {
            numberedMatch = true;
            for (size_t i = prefix.size() + 1; i < nameLow.size(); ++i) {
                if (nameLow[i] < L'0' || nameLow[i] > L'9') {
                    numberedMatch = false;
                    break;
                }
            }
        }
        if (!exactMatch && !numberedMatch) continue;
        if (!DirContainsBatchWorkbook(entry.path())) continue;
        std::error_code tec;
        const auto mtime = std::filesystem::last_write_time(entry.path(), tec);
        if (!found || (!tec && mtime > bestTime)) {
            bestDir = entry.path();
            bestTime = mtime;
            found = true;
        }
    }
    return bestDir;
}

void ApplyBatchEditsDirectly(
    std::unordered_map<size_t, BatchPendingEdit> edits,
    std::unordered_map<size_t, BatchImageFileSignature> imageSignatures,
    const wchar_t* historyLabel) {
    if (!g_doc || edits.empty()) return;
    if (!g_fontCatalogReady && std::any_of(edits.begin(), edits.end(), [](const auto& item) {
        return item.second.enabled && item.second.kind == UnifiedLayerKind::Text;
    })) {
        MessageBoxW(g_hwnd, L"系统字体尚未就绪，暂不能同步修改文字，请稍后重试。", L"同步修改", MB_OK | MB_ICONWARNING);
        return;
    }
    for (const auto& [key, edit] : edits) {
        (void)key;
        if (!edit.enabled || edit.kind != UnifiedLayerKind::Text) continue;
        const auto capability = TextVisualEditCapability(*g_doc, edit.sourceIndex);
        if (!capability) {
            MessageBoxW(g_hwnd, (L"无法同步文字图层：\n" + capability.reason).c_str(), L"同步修改", MB_OK | MB_ICONWARNING);
            return;
        }
    }
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    auto working = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline || !working) {
        MessageBoxW(g_hwnd, L"无法创建撤销快照，同步修改未应用。", L"同步修改", MB_OK | MB_ICONERROR);
        return;
    }

    std::unordered_map<std::wstring, std::wstring> stagedSmartSources;
    for (const auto& [key, edit] : edits) {
        (void)key;
        if (!edit.enabled || edit.kind != UnifiedLayerKind::Image || !edit.contentOverridden || edit.newContent.empty()) continue;
        if (edit.sourceIndex >= working->imageLayerCount()) continue;
        const auto& ii = working->imageInfo(edit.sourceIndex);
        if (!ii.smartObjectEmbedded || ii.smartObjectId.empty()) continue;
        const std::wstring normalized = std::filesystem::path(edit.newContent).lexically_normal().wstring();
        auto [it, inserted] = stagedSmartSources.emplace(ii.smartObjectId, normalized);
        if (!inserted && _wcsicmp(it->second.c_str(), normalized.c_str()) != 0) {
            MessageBoxW(g_hwnd,
                L"同一个嵌入智能对象的多个实例被指定了不同替换图。\n\n"
                L"这些实例共享源内容，请在同步修改中使用同一张替换图。",
                L"同步修改", MB_OK | MB_ICONWARNING);
            return;
        }
    }

    size_t appliedCount = 0;
    try {
        for (auto& [key, edit] : edits) {
            if (!edit.enabled) continue;
            std::vector<BatchRowDiagnostic> applyDiags;
            ApplySingleEditToWorkingDoc(*working, key, edit, applyDiags, true);
            for (const auto& d : applyDiags) {
                if (d.isError) throw std::runtime_error(WideToUtf8(d.message));
            }
            ++appliedCount;
        }
    } catch (const std::exception& e) {
        MessageBoxW(g_hwnd, (L"同步修改失败，未提交：\n" + Utf8ToWide(e.what())).c_str(), L"同步修改", MB_OK | MB_ICONERROR);
        return;
    }

    if (appliedCount == 0) {
        SetPsdOperationStatus(L"没有需要应用的修改。");
        return;
    }

    g_doc = std::move(working);
    const bool committed = CommitOperationFromBaseline(std::move(baseline), historyLabel ? historyLabel : L"批量修改");
    if (committed) {
        // Bind applied sourceImage pointers only after commit succeeds, so Undo immediately
        // re-exposes the change on the next sync and failed/no-op commits cannot leave stale pointers.
        for (auto& [key, sig] : imageSignatures) {
            UnifiedLayerKind kind{}; size_t idx = 0;
            if (DecodeBatchKey(key, kind, idx) && kind == UnifiedLayerKind::Image && g_doc && idx < g_doc->imageLayerCount()) {
                sig.appliedSourcePtr = g_doc->imageInfo(idx).sourceImage.get();
                g_batchSession.lastSyncedImageSignatures[key] = sig;
            }
        }
    }
    ClearBatchDraftState(true);
    ReloadWorkspaceAfterSnapshot(g_editorMode, g_selectedLayer, g_selectedImageLayer);
    PopulateBatchList(true);
    UpdateDirtyStatus();
    if (committed) {
        g_batchSession.statusHint = L"已同步替换 " + std::to_wstring(appliedCount) + L" 项修改，可按 Ctrl+Z 撤回";
        SetPsdOperationStatus(g_batchSession.statusHint);
    } else {
        g_batchSession.statusHint = L"内容与当前状态一致，未产生修改";
        SetPsdOperationStatus(g_batchSession.statusHint);
    }
    UpdateBatchFooterAndHeaderUi();
    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_rightPanelRect, FALSE);
}

void CreateBatchPackageAuto(HWND hwnd) {
    if (!g_doc) return;
    const bool includeHidden = false;
    g_batchSession.exportIncludeHidden = includeHidden;

    if (g_openPath.empty()) {
        MessageBoxW(hwnd, L"未找到当前 PSD 文件路径，无法自动创建批量修改文件夹。", L"批量修改", MB_OK | MB_ICONERROR);
        return;
    }
    const std::filesystem::path psdPath(g_openPath);
    const std::filesystem::path parentDir = psdPath.parent_path();
    std::error_code ec;
    if (parentDir.empty() || !std::filesystem::is_directory(parentDir, ec)) {
        MessageBoxW(hwnd, (L"无法访问 PSD 所在目录：\n" + parentDir.wstring()).c_str(), L"批量修改", MB_OK | MB_ICONERROR);
        return;
    }

    RebuildBatchGroupPaths();
    std::wstring psdStem = psdPath.stem().wstring();
    const std::filesystem::path packageDir = qiewer::psdbatch::SuggestUniqueBatchPackageDir(parentDir, psdStem);
    std::filesystem::create_directories(packageDir / qiewer::psdbatch::kImagesFolderName, ec);
    if (ec) {
        MessageBoxW(hwnd, (L"无法创建批量修改目录：\n" + packageDir.wstring()).c_str(), L"批量修改", MB_OK | MB_ICONERROR);
        return;
    }

    // Count Photoshop ID uniqueness across all raw layers.
    std::unordered_map<uint32_t, size_t> psIdCounts;
    for (size_t i = 0; i < g_doc->rawLayerCount(); ++i) {
        const auto raw = g_doc->rawLayerInfo(i);
        if (raw.photoshop_id && *raw.photoshop_id != 0u) ++psIdCounts[*raw.photoshop_id];
    }

    qiewer::psdbatch::BatchExportRequest req;
    req.workbookPath = packageDir / qiewer::psdbatch::kWorkbookFileName;
    req.source = qiewer::psdbatch::MakeBatchSourceIdentity(
        g_openIdentity, g_openPath, g_doc->documentWidth(), g_doc->documentHeight());

    std::vector<UnifiedLayerRef> orderedRefs = g_allUnifiedLayers;
    if (g_batchSession.sortByVisualOrder) {
        std::stable_sort(orderedRefs.begin(), orderedRefs.end(), [](const UnifiedLayerRef& a, const UnifiedLayerRef& b) {
            const bool aOk = a.kind == UnifiedLayerKind::Text || a.kind == UnifiedLayerKind::Image;
            const bool bOk = b.kind == UnifiedLayerKind::Text || b.kind == UnifiedLayerKind::Image;
            if (!aOk || !bOk) return aOk > bOk;
            const auto ar = BatchLayerDocRect(*g_doc, a.kind, a.sourceIndex);
            const auto br = BatchLayerDocRect(*g_doc, b.kind, b.sourceIndex);
            if (ar.has_value() != br.has_value()) return ar.has_value();
            if (ar && br) {
                if (std::abs(ar->top - br->top) > 6) return ar->top < br->top;
                if (a.stackIndex != b.stackIndex) return a.stackIndex > b.stackIndex;
                if (ar->left != br->left) return ar->left < br->left;
            }
            return a.stackIndex > b.stackIndex;
        });
    }
    size_t imgSeq = 1;
    for (const auto& ref : orderedRefs) {
        if (ref.kind != UnifiedLayerKind::Text && ref.kind != UnifiedLayerKind::Image) continue;
        if (!includeHidden && !BatchLayerVisible(ref.kind, ref.sourceIndex)) continue;

        const size_t stackIdx = BatchLayerStackIndex(ref.kind, ref.sourceIndex);
        const auto raw = g_doc->rawLayerInfo(stackIdx);
        const bool psUnique = raw.photoshop_id && *raw.photoshop_id != 0u && psIdCounts[*raw.photoshop_id] == 1;
        const auto keyInfo = qiewer::psdbatch::MakeBatchLayerKey(
            raw.photoshop_id, psUnique, raw.stable_id, req.source.exportSessionToken);

        if (ref.kind == UnifiedLayerKind::Text) {
            if (!TextVisualEditCapability(*g_doc, ref.sourceIndex)) continue;
            const auto& li = g_doc->info(ref.sourceIndex);
            qiewer::psdbatch::BatchExportTextRow row;
            row.layerKey = keyInfo.key;
            row.groupPath = BatchGroupPath(ref.kind, ref.sourceIndex);
            row.layerName = li.editedName;
            row.currentText = li.editedText;
            // Prefill editable column with current text so deleting it unambiguously means Clear.
            row.newText = li.editedText;
            if (li.paragraphText && li.hasTextBox && li.textBoxDocWidth > 0 && li.textBoxDocHeight > 0) {
                row.referenceBox = qiewer::psdbatch::FormatBatchDim(li.textBoxDocWidth, li.textBoxDocHeight);
            } else if (li.originalBounds) {
                const auto& b = *li.originalBounds;
                row.referenceBox = L"点文字 " + qiewer::psdbatch::FormatBatchDim(
                    static_cast<double>(b[3] - b[1]), static_cast<double>(b[2] - b[0]));
            } else {
                row.referenceBox = L"点文字";
            }
            row.currentFontSize = qiewer::psdbatch::FormatBatchFontSize(li.editedFontSize);
            req.textRows.push_back(std::move(row));
            req.targets.push_back({keyInfo.key, L"text", keyInfo.fallbackKey});
        } else {
            if (!g_doc->imageSourceReplacementCapability(ref.sourceIndex)) continue;
            const auto& ii = g_doc->imageInfo(ref.sourceIndex);
            qiewer::psdbatch::BatchExportImageRow row;
            row.layerKey = keyInfo.key;
            row.groupPath = BatchGroupPath(ref.kind, ref.sourceIndex);
            row.layerName = ii.editedName;
            const double tw = ii.currentContainer.width > 0.5 ? ii.currentContainer.width : std::max(0, ii.right - ii.left);
            const double th = ii.currentContainer.height > 0.5 ? ii.currentContainer.height : std::max(0, ii.bottom - ii.top);
            row.targetArea = (tw > 0.5 && th > 0.5) ? qiewer::psdbatch::FormatBatchDim(tw, th) : L"无原区域";
            row.matchStem = qiewer::psdbatch::SanitizeBatchAssetStem(imgSeq++, ii.editedName);
            req.imageRows.push_back(std::move(row));
            req.targets.push_back({keyInfo.key, L"image", keyInfo.fallbackKey});
        }
    }

    std::wstring err;
    if (!qiewer::psdbatch::ExportBatchPackageXlsx(req, err)) {
        MessageBoxW(hwnd, (L"创建批量修改文件夹失败：\n" + err).c_str(), L"批量修改", MB_OK | MB_ICONERROR);
        return;
    }
    g_batchSession.lastPackageDir = packageDir;
    g_batchSession.statusHint = L"已创建 " + std::to_wstring(req.textRows.size()) + L" 条文字、" +
        std::to_wstring(req.imageRows.size()) + L" 张图片：" + packageDir.filename().wstring();
    const auto openRes = reinterpret_cast<INT_PTR>(
        ShellExecuteW(hwnd, L"open", packageDir.c_str(), nullptr, nullptr, SW_SHOW));
    if (openRes <= 32) {
        g_batchSession.statusHint += L"（自动打开失败，请手动打开目录）";
    }
    SetPsdOperationStatus(g_batchSession.statusHint);
    UpdateBatchFooterAndHeaderUi();
}

void StartBatchPackageImport(HWND hwnd, const std::filesystem::path& droppedOrPicked, bool syncConfirmMode = false) {
    if (!g_doc) return;
    std::error_code ec;
    std::filesystem::path packageDir;
    std::filesystem::path workbookPath;
    if (std::filesystem::is_directory(droppedOrPicked, ec)) {
        packageDir = droppedOrPicked;
        workbookPath = packageDir / qiewer::psdbatch::kWorkbookFileName;
        if (!std::filesystem::is_regular_file(workbookPath, ec)) {
            // Fallback: pick first .xlsx in directory if renamed.
            for (const auto& entry : std::filesystem::directory_iterator(packageDir, ec)) {
                if (entry.is_regular_file(ec) && Lower(entry.path().extension().wstring()) == L".xlsx") {
                    workbookPath = entry.path();
                    break;
                }
            }
        }
    } else {
        workbookPath = droppedOrPicked;
        packageDir = workbookPath.parent_path();
    }
    if (!std::filesystem::is_regular_file(workbookPath, ec)) {
        MessageBoxW(hwnd, L"未找到替换清单（.xlsx）。", syncConfirmMode ? L"同步修改" : L"导入替换包", MB_OK | MB_ICONWARNING);
        return;
    }
    if (BatchHasDraft()) {
        const int ans = PsdSaveMessageBox(
            hwnd,
            syncConfirmMode
                ? L"当前已有未应用的批量草稿，是否丢弃草稿并检测同步修改？\n\n是 = 继续同步\n否 = 取消并保留当前草稿"
                : L"当前已有批量草稿，是否替换为新导入的替换包？\n\n是 = 替换当前草稿\n否 = 取消并保留当前草稿",
            syncConfirmMode ? L"同步修改" : L"导入替换包",
            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (ans != IDYES) return;
    }

    // Build snapshot of current layer key lookup table & current state on UI thread.
    struct LayerLookup {
        size_t batchKey = 0;
        UnifiedLayerKind kind = UnifiedLayerKind::Text;
        size_t sourceIndex = 0;
        std::optional<uint32_t> psId;
        bool psIdUnique = false;
        uint64_t stableId = 0;
        std::wstring layerName;
        std::wstring currentText;
        std::wstring currentImagePath;
        std::wstring currentImageNormPath;
        ImageFitMode currentFit = ImageFitMode::Contain;
        const DecodedReplacementImage* currentSourcePtr = nullptr;
    };
    std::unordered_map<uint32_t, size_t> psIdCounts;
    for (size_t i = 0; i < g_doc->rawLayerCount(); ++i) {
        const auto raw = g_doc->rawLayerInfo(i);
        if (raw.photoshop_id && *raw.photoshop_id != 0u) ++psIdCounts[*raw.photoshop_id];
    }
    std::vector<LayerLookup> lookups;
    for (const auto& ref : g_allUnifiedLayers) {
        if (ref.kind != UnifiedLayerKind::Text && ref.kind != UnifiedLayerKind::Image) continue;
        const auto raw = g_doc->rawLayerInfo(BatchLayerStackIndex(ref.kind, ref.sourceIndex));
        const bool unique = raw.photoshop_id && *raw.photoshop_id != 0u && psIdCounts[*raw.photoshop_id] == 1;
        LayerLookup lk;
        lk.batchKey = BatchKey(ref.kind, ref.sourceIndex);
        lk.kind = ref.kind;
        lk.sourceIndex = ref.sourceIndex;
        lk.psId = raw.photoshop_id;
        lk.psIdUnique = unique;
        lk.stableId = raw.stable_id;
        if (ref.kind == UnifiedLayerKind::Text && ref.sourceIndex < g_doc->layerCount()) {
            const auto& li = g_doc->info(ref.sourceIndex);
            lk.layerName = li.editedName;
            lk.currentText = li.editedText;
        } else if (ref.kind == UnifiedLayerKind::Image && ref.sourceIndex < g_doc->imageLayerCount()) {
            const auto& ii = g_doc->imageInfo(ref.sourceIndex);
            lk.layerName = ii.editedName;
            lk.currentImagePath = ii.replacementPath;
            lk.currentImageNormPath = ii.replacementPath.empty() ? std::wstring{} : NormalizeBatchFilePath(ii.replacementPath);
            lk.currentFit = ii.fitMode;
            lk.currentSourcePtr = ii.sourceImage.get();
        }
        lookups.push_back(std::move(lk));
    }
    const auto prevImageSigs = g_batchSession.lastSyncedImageSignatures;
    const auto currentSource = qiewer::psdbatch::MakeBatchSourceIdentity(
        g_openIdentity, g_openPath, g_doc->documentWidth(), g_doc->documentHeight());

    if (g_batchSession.importWorker.joinable()) g_batchSession.importWorker.detach();
    const uint64_t gen = g_batchSession.importGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t sessGen = g_sessionGeneration;
    const uint64_t docGen = g_documentGeneration;
    g_batchSession.importBusy = true;
    g_batchSession.statusHint = syncConfirmMode ? L"正在检测批量修改变化…" : L"正在解析替换包…";
    UpdateBatchFooterAndHeaderUi();

    g_batchSession.importWorker = std::thread([hwnd, gen, sessGen, docGen, packageDir, workbookPath,
                                               syncConfirmMode, currentSource, prevImageSigs,
                                               lookups = std::move(lookups)]() {
        auto out = std::make_unique<BatchImportAsyncResult>();
        out->importGeneration = gen;
        out->sessionGeneration = sessGen;
        out->documentGeneration = docGen;
        out->packageDir = packageDir;
        out->syncConfirmMode = syncConfirmMode;

        const auto parsed = qiewer::psdbatch::ImportBatchPackageXlsx(workbookPath);
        if (!parsed.ok) {
            out->ok = false;
            out->error = parsed.error;
            PostMessageW(hwnd, WM_APP_PSD_BATCH_IMPORT_READY, 0, reinterpret_cast<LPARAM>(out.release()));
            return;
        }
        std::wstring matchMsg;
        const auto match = qiewer::psdbatch::CompareBatchSourceIdentity(parsed.source, currentSource, &matchMsg);
        if (match == qiewer::psdbatch::SourceMatchStatus::Mismatch) {
            out->ok = false;
            out->error = matchMsg;
            PostMessageW(hwnd, WM_APP_PSD_BATCH_IMPORT_READY, 0, reinterpret_cast<LPARAM>(out.release()));
            return;
        }
        if (match == qiewer::psdbatch::SourceMatchStatus::LayoutChanged) {
            out->layoutChanged = true;
            out->layoutMessage = matchMsg;
        }

        // Index lookup by native key and fallback key.
        std::unordered_map<std::wstring, const LayerLookup*> byKey;
        for (const auto& lk : lookups) {
            const auto nativeKey = qiewer::psdbatch::MakeBatchLayerKey(
                lk.psId, lk.psIdUnique, lk.stableId, parsed.source.exportSessionToken);
            byKey[nativeKey.key] = &lk;
            if (!nativeKey.fallbackKey) {
                const auto fb = L"fb:" + parsed.source.exportSessionToken + L":" + std::to_wstring(lk.stableId);
                byKey[fb] = &lk;
            }
        }

        const std::filesystem::path imagesDir = packageDir / qiewer::psdbatch::kImagesFolderName;
        for (const auto& tr : parsed.textRows) {
            if (g_batchSession.importGeneration.load(std::memory_order_relaxed) != gen) return;
            auto it = byKey.find(tr.layerKey);
            if (!tr.hasError && tr.action == qiewer::psdbatch::TextRowAction::Keep) {
                // If user reverted a previously-synced cell back to the workbook's original
                // "current text", auto-detect still treats it as Keep vs the workbook snapshot,
                // while the live PSD holds a different value.
                if (syncConfirmMode && tr.actionText.empty() && !tr.newText.empty() &&
                    it != byKey.end() && it->second->kind == UnifiedLayerKind::Text &&
                    tr.newText != it->second->currentText) {
                    // Fall through to stage as Replace against current live PSD text.
                } else {
                    continue;
                }
            }
            if (it == byKey.end() || it->second->kind != UnifiedLayerKind::Text) {
                out->globalWarnings.push_back(L"文字表第 " + std::to_wstring(tr.excelRow) + L" 行：未找到对应图层（" + tr.layerName + L"）");
                continue;
            }
            const auto& lk = *it->second;
            const std::wstring displayName = lk.layerName.empty() ? tr.layerName : lk.layerName;
            if (out->layoutChanged && tr.layerKey.rfind(L"fb:", 0) == 0) {
                BatchPendingEdit e;
                e.kind = UnifiedLayerKind::Text;
                e.sourceIndex = lk.sourceIndex;
                e.fromPackage = true;
                e.excelRow = tr.excelRow;
                e.importError = L"版面变化且该层无唯一 Photoshop 图层 ID，请重新创建批量修改文件夹";
                out->changeItems.push_back({true, false, displayName,
                    L"[文字错误] " + displayName + L"：" + e.importError});
                out->stagedEdits[lk.batchKey] = std::move(e);
                continue;
            }
            if (syncConfirmMode && !tr.hasError) {
                if (tr.action == qiewer::psdbatch::TextRowAction::Clear && lk.currentText.empty()) {
                    continue;
                }
                if (tr.action != qiewer::psdbatch::TextRowAction::Clear && tr.newText == lk.currentText) {
                    continue;
                }
            }
            BatchPendingEdit e;
            e.kind = UnifiedLayerKind::Text;
            e.sourceIndex = lk.sourceIndex;
            e.fromPackage = true;
            e.excelRow = tr.excelRow;
            e.enabled = true;
            if (g_doc && lk.sourceIndex < g_doc->layerCount()) {
                const auto& li = g_doc->info(lk.sourceIndex);
                e.autoFitEnabled = (li.paragraphText && li.hasTextBox);
                e.autoFitMinFontSize = std::max(6.0, std::floor(li.editedFontSize * 0.85));
            }
            if (tr.hasError) {
                e.importError = tr.error;
                out->changeItems.push_back({true, false, displayName,
                    L"[文字错误] " + displayName + L"：" + tr.error});
            } else if (tr.action == qiewer::psdbatch::TextRowAction::Clear) {
                e.explicitClear = true;
                e.contentOverridden = true;
                e.newContent.clear();
                out->changeItems.push_back({false, false, displayName,
                    L"[文字] " + displayName + L"\r\n    「" +
                    FormatBatchSyncPreviewText(lk.currentText) + L"」 → （清空）"});
            } else {
                e.contentOverridden = true;
                e.newContent = tr.newText;
                out->changeItems.push_back({false, false, displayName,
                    L"[文字] " + displayName + L"\r\n    「" +
                    FormatBatchSyncPreviewText(lk.currentText) + L"」 → 「" +
                    FormatBatchSyncPreviewText(tr.newText) + L"」"});
            }
            out->stagedEdits[lk.batchKey] = std::move(e);
        }

        for (const auto& ir : parsed.imageRows) {
            if (g_batchSession.importGeneration.load(std::memory_order_relaxed) != gen) return;
            std::filesystem::path resolvedImg;
            std::wstring pathErr;
            bool hasChange = ir.hasError || ir.fit != qiewer::psdbatch::ImageRowFit::Inherit;
            if (!ir.hasError) {
                if (!ir.imageFile.empty()) {
                    hasChange = true;
                    qiewer::psdbatch::ResolveSafePackageAssetPath(imagesDir, ir.imageFile, resolvedImg, pathErr);
                } else if (!ir.matchStem.empty()) {
                    if (!qiewer::psdbatch::AutoMatchImageInDir(imagesDir, ir.matchStem, BatchSupportedImageExts(), resolvedImg, pathErr)) {
                        hasChange = true;
                    } else if (!resolvedImg.empty()) {
                        hasChange = true;
                    }
                }
            }
            if (!hasChange) continue;
            auto it = byKey.find(ir.layerKey);
            if (it == byKey.end() || it->second->kind != UnifiedLayerKind::Image) {
                out->globalWarnings.push_back(L"图片表第 " + std::to_wstring(ir.excelRow) + L" 行：未找到对应图层（" + ir.layerName + L"）");
                continue;
            }
            const auto& lk = *it->second;
            const std::wstring displayName = lk.layerName.empty() ? ir.layerName : lk.layerName;
            if (out->layoutChanged && ir.layerKey.rfind(L"fb:", 0) == 0) {
                BatchPendingEdit e;
                e.kind = UnifiedLayerKind::Image;
                e.sourceIndex = lk.sourceIndex;
                e.fromPackage = true;
                e.excelRow = ir.excelRow;
                e.importError = L"版面变化且该层无唯一 Photoshop 图层 ID，请重新创建批量修改文件夹";
                out->changeItems.push_back({true, true, displayName,
                    L"[图片错误] " + displayName + L"：" + e.importError});
                out->stagedEdits[lk.batchKey] = std::move(e);
                continue;
            }

            bool imageFileChanged = false;
            bool imageOverwritten = false;
            BatchImageFileSignature newSig;
            if (!ir.hasError && pathErr.empty() && !resolvedImg.empty()) {
                newSig = CaptureBatchImageSignature(resolvedImg);
                if (!syncConfirmMode) {
                    imageFileChanged = true;
                } else if (lk.currentImageNormPath.empty() || lk.currentImageNormPath != newSig.normalizedPath) {
                    imageFileChanged = true;
                } else {
                    const auto sit = prevImageSigs.find(lk.batchKey);
                    if (sit == prevImageSigs.end() ||
                        sit->second.normalizedPath != newSig.normalizedPath ||
                        sit->second.appliedSourcePtr != lk.currentSourcePtr ||
                        sit->second.fileSize != newSig.fileSize ||
                        sit->second.lastWriteTicks != newSig.lastWriteTicks) {
                        imageFileChanged = true;
                        imageOverwritten = true;
                    }
                }
            }

            bool fitChanged = false;
            ImageFitMode targetFit = lk.currentFit;
            if (!ir.hasError && ir.fit == qiewer::psdbatch::ImageRowFit::Cover) {
                targetFit = ImageFitMode::Cover;
                fitChanged = !syncConfirmMode || (lk.currentFit != ImageFitMode::Cover);
            } else if (!ir.hasError && ir.fit == qiewer::psdbatch::ImageRowFit::Contain) {
                targetFit = ImageFitMode::Contain;
                fitChanged = !syncConfirmMode || (lk.currentFit != ImageFitMode::Contain);
            }

            if (syncConfirmMode && !ir.hasError && pathErr.empty() && !imageFileChanged && !fitChanged) {
                continue;
            }

            BatchPendingEdit e;
            e.kind = UnifiedLayerKind::Image;
            e.sourceIndex = lk.sourceIndex;
            e.fromPackage = true;
            e.excelRow = ir.excelRow;
            e.packageMatchStem = ir.matchStem;
            e.enabled = true;
            if (ir.hasError) {
                e.importError = ir.error;
                out->changeItems.push_back({true, true, displayName,
                    L"[图片错误] " + displayName + L"：" + ir.error});
            } else if (!pathErr.empty()) {
                e.importError = pathErr;
                out->changeItems.push_back({true, true, displayName,
                    L"[图片错误] " + displayName + L"：" + pathErr});
            } else {
                std::wstring detail;
                if (imageFileChanged && !resolvedImg.empty()) {
                    e.contentOverridden = true;
                    e.newContent = resolvedImg.wstring();
                    try {
                        e.decodedImage = std::make_shared<DecodedReplacementImage>(LoadReplacementImageWic(resolvedImg));
                        out->imageSignatures[lk.batchKey] = newSig;
                    } catch (const std::exception& ex) {
                        e.importError = L"解码失败：" + Utf8ToWide(ex.what());
                    }
                    const std::wstring newFileName = resolvedImg.filename().wstring();
                    if (imageOverwritten) {
                        detail = L"覆盖更新：" + newFileName;
                    } else if (lk.currentImagePath.empty()) {
                        detail = L"原图 → " + newFileName;
                    } else {
                        detail = std::filesystem::path(lk.currentImagePath).filename().wstring() + L" → " + newFileName;
                    }
                }
                if (fitChanged) {
                    e.fitModeOverridden = true;
                    e.fitMode = targetFit;
                    const std::wstring fitDesc = L"填充：" + FormatBatchImageFitLabel(lk.currentFit) +
                        L" → " + FormatBatchImageFitLabel(targetFit);
                    detail = detail.empty() ? fitDesc : (detail + L"（" + fitDesc + L"）");
                }
                if (!e.importError.empty()) {
                    out->changeItems.push_back({true, true, displayName,
                        L"[图片错误] " + displayName + L"：" + e.importError});
                } else {
                    out->changeItems.push_back({false, true, displayName,
                        L"[图片] " + displayName + L"\r\n    " + detail});
                }
            }
            out->stagedEdits[lk.batchKey] = std::move(e);
        }

        out->ok = true;
        if (g_batchSession.importGeneration.load(std::memory_order_relaxed) != gen) return;
        PostMessageW(hwnd, WM_APP_PSD_BATCH_IMPORT_READY, 0, reinterpret_cast<LPARAM>(out.release()));
    });
}

void SyncBatchPackageAuto(HWND hwnd) {
    if (!g_doc) return;
    std::filesystem::path dir = ResolveExistingBatchPackageDir();
    if (dir.empty()) {
        const int ans = PsdSaveMessageBox(
            hwnd,
            L"未在当前 PSD 同目录下找到批量修改文件夹。\n\n请先点击「批量修改 → 创建」。\n是否现在手动选择已有文件夹？",
            L"同步修改",
            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (ans != IDYES) return;
        ComPtr<IFileOpenDialog> dlg;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) return;
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"选择批量修改文件夹");
        if (FAILED(dlg->Show(hwnd))) return;
        ComPtr<IShellItem> item;
        if (FAILED(dlg->GetResult(&item)) || !item) return;
        PWSTR rawPath = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)) || !rawPath) return;
        dir = rawPath;
        CoTaskMemFree(rawPath);
    }
    StartBatchPackageImport(hwnd, dir, true);
}

void ImportBatchPackageInteractive(HWND hwnd) {
    if (!g_doc) return;
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"选择替换包文件夹");
    if (FAILED(dlg->Show(hwnd))) return;
    ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) return;
    PWSTR rawPath = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)) || !rawPath) return;
    std::filesystem::path dir(rawPath);
    CoTaskMemFree(rawPath);
    StartBatchPackageImport(hwnd, dir, false);
}
