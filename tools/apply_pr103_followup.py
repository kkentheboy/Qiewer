from pathlib import Path

MAIN_PATH = Path("src/main.cpp")
source = MAIN_PATH.read_text(encoding="utf-8")


def replace_once(old: str, new: str, label: str) -> None:
    global source
    count = source.count(old)
    if count != 1:
        raise SystemExit(f"{label}: expected exactly one anchor, found {count}")
    source = source.replace(old, new, 1)


replace_once(
    """        const bool jpeg = IsEqualGUID(container, GUID_ContainerFormatJpeg);
        const bool bmp = IsEqualGUID(container, GUID_ContainerFormatBmp);""",
    """        const bool jpeg = IsEqualGUID(container, GUID_ContainerFormatJpeg);
        bool metadataCopied = false;
        const bool bmp = IsEqualGUID(container, GUID_ContainerFormatBmp);""",
    "WIC metadataCopied flag",
)
replace_once(
    """                metadataWriter->InitializeFromBlockReader(metadataReader);

                const HRESULT metadataQueryWriterHr = frame->GetMetadataQueryWriter(&metadataQueryWriter);""",
    """                const HRESULT metadataCopyHr = metadataWriter->InitializeFromBlockReader(metadataReader);
                metadataCopied = SUCCEEDED(metadataCopyHr);

                const HRESULT metadataQueryWriterHr = frame->GetMetadataQueryWriter(&metadataQueryWriter);""",
    "WIC copy result capture",
)
replace_once(
    """        if (SUCCEEDED(hr) && !nativeColorInput && IsEqualGUID(container, GUID_ContainerFormatJpeg) &&
            !StripAllJpegIccBlocksFileInPlace(path, &stripIdentity)) {
            encodeStage = L"normalize-jpeg-icc";
            hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }

        SafeRelease(outputColorContext);""",
    """        if (SUCCEEDED(hr) && !nativeColorInput && IsEqualGUID(container, GUID_ContainerFormatJpeg) &&
            !StripAllJpegIccBlocksFileInPlace(path, &stripIdentity)) {
            encodeStage = L"normalize-jpeg-icc";
            hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }
        if (SUCCEEDED(hr) && jpeg &&
            FAILED(fasticc::NormalizeEditedJpegMetadata(path, encodeWidth, encodeHeight,
                densityDpi, metadataCopied && IsJpegFamilyExtension(metadataSource)))) {
            encodeStage = L"normalize-jpeg-metadata";
            hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }

        SafeRelease(outputColorContext);""",
    "WIC post-encode metadata normalization",
)
replace_once(
    """            const D2D1_RECT_F norm = NormalizeRect(cropHasSelection_ ? cropRectImage_
                : D2D1::RectF(0.0f, 0.0f, static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height)));
            const long wPx = std::max(1L, static_cast<long>(std::lround(norm.right - norm.left)));
            const long hPx = std::max(1L, static_cast<long>(std::lround(norm.bottom - norm.top)));
            label += L" · " + std::to_wstring(wPx) + L" × " + std::to_wstring(hPx) + L" px";""",
    """            const auto dimensions = CropSelectionLogicalDimensions();
            if (dimensions.width && dimensions.height) {
                label += L" · " + std::to_wstring(dimensions.width) + L" × " +
                    std::to_wstring(dimensions.height) + L" px";
            }""",
    "quick crop source pixel hint",
)
replace_once(
    """        if (!hoverStillOwned && ViewportThumbnailBrowserActive()) {
            hoverStillOwned = normalThumbnailBrowserState_.hoverItem.has_value();
            if (!hoverStillOwned) {
                for (const auto& state : compareThumbnailBrowserStates_) {
                    if (state.hoverItem) { hoverStillOwned = true; break; }
                }
            }
        }""",
    """        if (!hoverStillOwned && compareHudFilenameHoveredPane_ >= 0) {
            hoverStillOwned = workspaceMode_ == WorkspaceMode::Compare;
        }
        if (!hoverStillOwned && ViewportThumbnailBrowserActive() &&
            !normalThumbnailBrowserState_.closing) {
            hoverStillOwned = normalThumbnailBrowserState_.hoverItem.has_value();
            if (!hoverStillOwned) {
                for (const auto& state : compareThumbnailBrowserStates_) {
                    if (!state.closing && state.hoverItem) { hoverStillOwned = true; break; }
                }
            }
        }""",
    "tooltip hover ownership guard",
)
replace_once(
    """        thumbnailFilenameTooltipPendingText_.clear();
        if (tooltipWindow_ && thumbnailFilenameTooltipToolAdded_) {""",
    """        thumbnailFilenameTooltipPendingText_.clear();
        compareHudFilenameHoveredPane_ = -1;
        if (tooltipWindow_ && thumbnailFilenameTooltipToolAdded_) {""",
    "clear compare filename hover owner",
)
replace_once(
    """    void UpdateNormalThumbnailBrowserHover(int x, int y) {
        const auto next = NormalThumbnailBrowserItemAtPoint(x, y);""",
    """    void UpdateNormalThumbnailBrowserHover(int x, int y) {
        if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing) {
            if (normalThumbnailBrowserState_.hoverItem) {
                normalThumbnailBrowserState_.hoverItem.reset();
                ClearThumbnailFilenameTooltip();
                InvalidateImageViewport();
            }
            return;
        }
        const auto next = NormalThumbnailBrowserItemAtPoint(x, y);""",
    "normal thumbnail hover close guard",
)
replace_once(
    """            if (p == pane && ComparePaneShowsThumbnailBrowser(p)) {
                const auto next = CompareThumbnailBrowserItemAtPoint(p, x, y);""",
    """            if (p == pane && ComparePaneShowsThumbnailBrowser(p) &&
                !compareThumbnailBrowserStates_[roleIndex].closing) {
                const auto next = CompareThumbnailBrowserItemAtPoint(p, x, y);""",
    "compare thumbnail hover close guard",
)
replace_once(
    """            InvalidateCachedPath(result->sourcePath);
            if (!output.empty()) InvalidateCachedPath(output);
            result->rendered.reset();""",
    """            InvalidateCachedPath(result->sourcePath);
            if (!output.empty()) InvalidateCachedPath(output);
            const std::wstring browseTarget = CurrentSourcePath();
            if (delivered && isLatestForSource && committedFileMatches &&
                result->committedIdentity.valid && !output.empty() && !browseTarget.empty() &&
                LogicalCacheKey(std::filesystem::path(output).parent_path().wstring()) ==
                    LogicalCacheKey(std::filesystem::path(browseTarget).parent_path().wstring())) {
                ApplyVerifiedBrowseChange(
                    browseTarget, {}, {{output, result->committedIdentity}}, browseTarget);
            }
            result->rendered.reset();""",
    "edit save live folder reconciliation",
)
replace_once(
    """        const bool changed = !fasticc::CropStateEqual(current, next);
        if (changed) {""",
    """        const auto cropOutputDimensions = CropSelectionLogicalDimensions();
        const bool changed = !fasticc::CropStateEqual(current, next);
        if (changed) {""",
    "crop confirmation dimensions",
)
replace_once(
    """        const bool quickCrop = quickEditAction_ == QuickEditAction::Crop;
        cropDragMode_ = CropDragMode::None;
        if (GetCapture() == hwnd_) ReleaseCapture();
        editActiveTool_ = FullEditorVisible() ? fasticc::EditTool::ColorAdjustment : fasticc::EditTool::None;""",
    """        const bool keepFullEditorCropContext = FullEditorVisible();
        const bool quickCrop = quickEditAction_ == QuickEditAction::Crop;
        cropDragMode_ = CropDragMode::None;
        if (GetCapture() == hwnd_) ReleaseCapture();
        editActiveTool_ = keepFullEditorCropContext
            ? fasticc::EditTool::CropTransform : fasticc::EditTool::None;""",
    "keep crop inspector context",
)
replace_once(
    """        UpdateTitle();
        InvalidateImageViewport();
        if (quickCrop) {""",
    """        UpdateTitle();
        InvalidateImageViewport();
        if (keepFullEditorCropContext && cropOutputDimensions.width && cropOutputDimensions.height) {
            ShowToast(L"裁剪已确认 · " + std::to_wstring(cropOutputDimensions.width) + L" × " +
                std::to_wstring(cropOutputDimensions.height) + L" px", fasticc::UiToastKind::Status);
        }
        if (quickCrop) {""",
    "crop confirmation dimensions toast",
)
replace_once(
    "constexpr UINT kButtonCropAspectNineSixteen = 1068;",
    "constexpr UINT kButtonCropAspectNineSixteen = 1068;\nconstexpr UINT kButtonCropAspectFourFive = 1069;",
    "4:5 command id",
)
replace_once(
    """    ThreeFour,
    TwoThree,""",
    """    ThreeFour,
    FourFive,
    TwoThree,""",
    "4:5 preset enum",
)
replace_once(
    """            case kButtonCropAspectThreeFour: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::ThreeFour); return true;
            case kButtonCropAspectTwoThree:""",
    """            case kButtonCropAspectThreeFour: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::ThreeFour); return true;
            case kButtonCropAspectFourFive: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::FourFive); return true;
            case kButtonCropAspectTwoThree:""",
    "4:5 command dispatch",
)
replace_once(
    """            case CropAspectPreset::ThreeFour: return (3.0 / 4.0) * frameFactor;
            case CropAspectPreset::TwoThree:""",
    """            case CropAspectPreset::ThreeFour: return (3.0 / 4.0) * frameFactor;
            case CropAspectPreset::FourFive: return (4.0 / 5.0) * frameFactor;
            case CropAspectPreset::TwoThree:""",
    "4:5 ratio",
)
replace_once(
    """            case CropAspectPreset::ThreeFour: return L"3:4";
            case CropAspectPreset::TwoThree:""",
    """            case CropAspectPreset::ThreeFour: return L"3:4";
            case CropAspectPreset::FourFive: return L"4:5";
            case CropAspectPreset::TwoThree:""",
    "4:5 label",
)
replace_once(
    """        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::ThreeFour) ? MF_CHECKED : 0), kButtonCropAspectThreeFour, L"3:4 (竖向)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::TwoThree) ? MF_CHECKED : 0), kButtonCropAspectTwoThree, L"2:3 (竖向单反)");""",
    """        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::ThreeFour) ? MF_CHECKED : 0), kButtonCropAspectThreeFour, L"3:4 (竖向)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::FourFive) ? MF_CHECKED : 0), kButtonCropAspectFourFive, L"4:5 (人像)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::TwoThree) ? MF_CHECKED : 0), kButtonCropAspectTwoThree, L"2:3 (竖向单反)");""",
    "4:5 aspect menu",
)
replace_once(
    """        std::array<CropAspectPreset, 8> presets{{
            CropAspectPreset::NineSixteen, CropAspectPreset::TwoThree,
            CropAspectPreset::ThreeFour, CropAspectPreset::Square,""",
    """        std::array<CropAspectPreset, 9> presets{{
            CropAspectPreset::NineSixteen, CropAspectPreset::TwoThree,
            CropAspectPreset::FourFive, CropAspectPreset::ThreeFour, CropAspectPreset::Square,""",
    "4:5 quick crop wheel",
)
replace_once(
    """            (id == kButtonCropAspectNineSixteen && CropAspectPresetIsSelected(CropAspectPreset::NineSixteen)) ||""",
    """            (id == kButtonCropAspectNineSixteen && CropAspectPresetIsSelected(CropAspectPreset::NineSixteen)) ||
            (id == kButtonCropAspectFourFive && CropAspectPresetIsSelected(CropAspectPreset::FourFive)) ||""",
    "4:5 hover selection",
)

start = source.index("std::wstring CompactCompareFilenameToWidth(")
end = source.index("std::wstring BuildCompareFilenamePresentation(", start)
compact_helper = r"""std::wstring CompactCompareFilenameToWidth(
        const std::wstring& displayName, const std::wstring& suffix, float maximumTextWidth,
        const std::wstring& preferredStemTail = {}) const {
        if (displayName.empty()) return suffix;
        const std::wstring full = displayName + suffix;
        if (MeasureCompareInfoTextWidth(full, true) <= maximumTextWidth) return full;

        // The extension is already shown by the format badge, so the filename lane
        // intentionally works on an extension-free display name. Preserve the
        // useful beginning/end and any automatic compare-family suffix instead.
        if (!preferredStemTail.empty() && displayName.size() >= preferredStemTail.size() &&
            displayName.compare(displayName.size() - preferredStemTail.size(), preferredStemTail.size(), preferredStemTail) == 0) {
            const std::wstring tail = preferredStemTail + suffix;
            const std::wstring tailOnly = L"…" + tail;
            if (MeasureCompareInfoTextWidth(tailOnly, true) <= maximumTextWidth) {
                const std::size_t prefixLength = displayName.size() - preferredStemTail.size();
                std::size_t low = 0u;
                std::size_t high = prefixLength;
                std::wstring best = tailOnly;
                while (low <= high) {
                    const std::size_t keep = low + (high - low) / 2u;
                    const std::wstring candidate = displayName.substr(0u, keep) + L"…" + tail;
                    if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) {
                        best = candidate;
                        low = keep + 1u;
                    } else {
                        if (keep == 0u) break;
                        high = keep - 1u;
                    }
                }
                return best;
            }
            if (MeasureCompareInfoTextWidth(tail, true) <= maximumTextWidth) return tail;
            for (std::size_t keep = preferredStemTail.size(); keep > 0u; --keep) {
                const std::wstring candidate = L"…" + preferredStemTail.substr(preferredStemTail.size() - keep);
                if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) return candidate;
            }
        }

        // General middle ellipsis: keep both the beginning and the end of the
        // extension-free filename, with a slight bias toward the tail.
        std::size_t low = 1u;
        std::size_t high = displayName.size();
        std::wstring best = L"…" + displayName.substr(displayName.size() - 1u) + suffix;
        while (low <= high) {
            const std::size_t keepTotal = low + (high - low) / 2u;
            const std::size_t tailKeep = std::min(displayName.size(), std::max<std::size_t>(1u, (keepTotal * 3u) / 5u));
            const std::size_t headKeep = std::min(displayName.size() - tailKeep, keepTotal - tailKeep);
            const std::wstring candidate = displayName.substr(0u, headKeep) + L"…" +
                displayName.substr(displayName.size() - tailKeep) + suffix;
            if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) {
                best = candidate;
                low = keepTotal + 1u;
            } else {
                if (keepTotal == 0u) break;
                high = keepTotal - 1u;
            }
        }
        if (MeasureCompareInfoTextWidth(best, true) <= maximumTextWidth) return best;

        for (std::size_t keep = std::min<std::size_t>(displayName.size(), 6u); keep >= 1u; --keep) {
            const std::wstring candidate = L"…" + displayName.substr(displayName.size() - keep) + suffix;
            if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) return candidate;
            if (keep == 1u) break;
        }
        return MeasureCompareInfoTextWidth(L"…" + suffix, true) <= maximumTextWidth ? L"…" + suffix : L"…";
    }

    """
source = source[:start] + compact_helper + source[end:]

replace_once(
    """    void DrawComparePaneInfo(int pane, const D2D1_RECT_F& side, const D2D1_RECT_F& roleBox) {
        if (fileDetailsHidden_ || workspaceMode_ != WorkspaceMode::Compare ||
            !renderTarget_ || !imageInfoTextFormat_ || !dwriteFactory_) return;
        const std::size_t index = CompareStorageIndexForPane(pane);""",
    """    void DrawComparePaneInfo(int pane, const D2D1_RECT_F& side, const D2D1_RECT_F& roleBox) {
        if (pane < 0 || pane >= ComparePaneCount()) return;
        const std::size_t index = CompareStorageIndexForPane(pane);
        compareHudFilenameRects_[index] = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        compareHudFilenameFullNames_[index].clear();
        if (fileDetailsHidden_ || workspaceMode_ != WorkspaceMode::Compare ||
            !renderTarget_ || !imageInfoTextFormat_ || !dwriteFactory_) return;""",
    "compare filename rect reset",
)
replace_once(
    """        const bool showTimePill = timeWidth > 0.0f &&
            contentWidth > timeWidth + gap + padding * 2.0f + UiF(24.0f);""",
    """        const std::wstring preferredVariantTail = CompareRuleSuffixForFilename(displayName);
        const float variantTailWidth = preferredVariantTail.empty() ? UiF(0.0f)
            : MeasureCompareInfoTextWidth(L"…" + preferredVariantTail, true);
        const float minimumFilenameLane = std::max(UiF(96.0f), variantTailWidth + padding * 2.0f);
        const bool showTimePill = timeWidth > 0.0f &&
            contentWidth > timeWidth + gap + padding * 2.0f + minimumFilenameLane;""",
    "compare metadata pill yields filename width",
)
replace_once(
    """            const auto nameBox = D2D1::RectF(left, roleBox.top, left + nameWidth, roleBox.bottom);
            if (background) renderTarget_->FillRoundedRectangle(""",
    """            const auto nameBox = D2D1::RectF(left, roleBox.top, left + nameWidth, roleBox.bottom);
            compareHudFilenameRects_[index] = nameBox;
            compareHudFilenameFullNames_[index] = displayName;
            if (background) renderTarget_->FillRoundedRectangle(""",
    "compare filename hover data",
)

hover_method = r"""    void UpdateCompareHudFilenameHover(int x, int y) {
        int nextPane = -1;
        std::size_t nextIndex = 0u;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                const auto& rect = compareHudFilenameRects_[index];
                if (!compareHudFilenameFullNames_[index].empty() &&
                    IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y))) {
                    nextPane = pane;
                    nextIndex = index;
                    break;
                }
            }
        }
        if (nextPane == compareHudFilenameHoveredPane_) return;
        ClearThumbnailFilenameTooltip();
        if (nextPane >= 0) {
            SetThumbnailFilenameTooltip(
                compareHudFilenameFullNames_[nextIndex], compareHudFilenameRects_[nextIndex]);
        }
        compareHudFilenameHoveredPane_ = nextPane;
    }

"""
clear_anchor = "    void ClearThumbnailFilenameTooltip() {\n"
if source.count(clear_anchor) != 1:
    raise SystemExit("compare filename hover insertion anchor mismatch")
source = source.replace(clear_anchor, hover_method + clear_anchor, 1)

replace_once(
    """                if (UpdateRunningImagePanelHover(x, y)) return 0;
                if (normalThumbnailBrowserState_.visible) {""",
    """                if (UpdateRunningImagePanelHover(x, y)) return 0;
                UpdateCompareHudFilenameHover(x, y);
                if (normalThumbnailBrowserState_.visible) {""",
    "compare filename hover mouse routing",
)
replace_once(
    """    std::array<IDWriteTextLayout*, 4> compareHudFilenameLayout_{nullptr, nullptr, nullptr, nullptr};
    std::array<std::wstring, 4> compareHudFilenameLayoutText_{};""",
    """    std::array<IDWriteTextLayout*, 4> compareHudFilenameLayout_{nullptr, nullptr, nullptr, nullptr};
    std::array<std::wstring, 4> compareHudFilenameLayoutText_{};
    std::array<D2D1_RECT_F, 4> compareHudFilenameRects_{};
    std::array<std::wstring, 4> compareHudFilenameFullNames_{};
    int compareHudFilenameHoveredPane_ = -1;""",
    "compare filename hover state",
)

replace_once(
    """        const float countSpaceLeft = layout.sizeSmallButton.right + UiF(compact ? 8.0f : 10.0f);
        if (cmdRightLimit - countSpaceLeft >= UiF(compact ? 76.0f : 88.0f)) {
            layout.resultCountRect = D2D1::RectF(countSpaceLeft, commandTop, cmdRightLimit, commandBottom);
            const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
            std::size_t total = 0u, matched = 0u;
            if (compact) {
                const std::wstring originalPath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
                for (const auto& path : sourceFiles) {
                    if (!IsCompareRasterPath(path)) continue;
                    if (!originalPath.empty() && SamePath(path, originalPath)) continue;
                    ++total;
                    if (ThumbnailMetadataPassesFilter(path)) ++matched;
                }
            } else {
                matched = NormalThumbnailBrowserCandidateIndices().size();
                total = sourceFiles.size();
            }
            if (filterCount > 0 || ThumbnailSearchApplied()) {
                layout.resultCountLabel = L"匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total) + L" 项";
            } else {
                layout.resultCountLabel = L"共 " + std::to_wstring(matched) + L" 项";
            }
        }""",
    """        const std::size_t selectedCount = normalThumbnailSelection_.size();
        const float countSpaceLeft = layout.sizeSmallButton.right + UiF(compact ? 8.0f : 10.0f);
        const float minimumCountWidth = compact ? UiF(88.0f)
            : (selectedCount > 0u ? UiF(66.0f) : UiF(88.0f));
        if (cmdRightLimit - countSpaceLeft >= minimumCountWidth) {
            layout.resultCountRect = D2D1::RectF(countSpaceLeft, commandTop, cmdRightLimit, commandBottom);
            const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
            std::size_t total = 0u, matched = 0u;
            if (compact) {
                const std::wstring originalPath = compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
                for (const auto& path : sourceFiles) {
                    if (!IsCompareRasterPath(path)) continue;
                    if (!originalPath.empty() && SamePath(path, originalPath)) continue;
                    ++total;
                    if (ThumbnailMetadataPassesFilter(path)) ++matched;
                }
            } else {
                matched = NormalThumbnailBrowserCandidateIndices().size();
                total = sourceFiles.size();
            }
            if (compact) {
                layout.resultCountLabel = (filterCount > 0 || ThumbnailSearchApplied())
                    ? (L"匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total) + L" 项")
                    : (L"共 " + std::to_wstring(matched) + L" 项");
                const std::size_t candidateCount = matched;
                const std::size_t displayed = std::min(layout.visibleCapacity, candidateCount);
                if (candidateCount > displayed) {
                    layout.resultCountLabel += L" · 当前显示 " + std::to_wstring(displayed);
                }
            } else {
                if (selectedCount > 0u) {
                    layout.resultCountLabel = L"已选 " + std::to_wstring(selectedCount) + L" 张";
                    if (filterCount > 0 || ThumbnailSearchApplied()) {
                        layout.resultCountLabel += L" · 匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total);
                    } else {
                        layout.resultCountLabel += L" · 共 " + std::to_wstring(matched);
                    }
                } else if (filterCount > 0 || ThumbnailSearchApplied()) {
                    layout.resultCountLabel = L"匹配 " + std::to_wstring(matched) + L" / " + std::to_wstring(total) + L" 项";
                } else {
                    layout.resultCountLabel = L"共 " + std::to_wstring(matched) + L" 项";
                }
            }
            if (layout.resultCountLabel.empty()) {
                layout.resultCountLabel = L"共 " + std::to_wstring(matched) + L" 项";
            }
        }""",
    "thumbnail selection count label",
)

replace_once(
    """        if (comparePane < 0) {
            return similarityOn ? EffectiveThumbnailSimilarityReferencePath() : CurrentSourcePath();
        }""",
    """        if (comparePane < 0) {
            if (similarityOn) return EffectiveThumbnailSimilarityReferencePath();
            if (normalThumbnailSelection_.size() == 1u) return normalThumbnailSelection_.front();
            return CurrentSourcePath();
        }""",
    "selected thumbnail sidebar path",
)
replace_once(
    """        const float titleAndPadding = compact ? UiF(40.0f) : UiF(43.0f);""",
    """        const bool selectedInfo = !compact && !folderBrowse_.ThumbnailFilter().similarityEnabled &&
            normalThumbnailSelection_.size() == 1u && !SamePath(infoPath, CurrentSourcePath());
        const float titleAndPadding = compact ? UiF(40.0f) : UiF(selectedInfo ? 59.0f : 43.0f);""",
    "selected sidebar card height",
)
replace_once(
    """                    const float cardPad = UiF(compact ? 8.0f : 10.0f);
                    DrawThumbnailText(similarityOn ? L"相似基准图" : L"原图信息",
                        D2D1::RectF(card.left + cardPad, card.top + UiF(3), card.right - cardPad, card.top + UiF(compact ? 22.0f : 24.0f)), muted);
                    const D2D1_RECT_F imageBox = D2D1::RectF(
                        card.left + cardPad, card.top + UiF(compact ? 29.0f : 31.0f),
                        card.left + UiF(compact ? 62.0f : 68.0f),
                        std::min(card.bottom - UiF(compact ? 11.0f : 12.0f), card.top + UiF(compact ? 94.0f : 103.0f)));""",
    """                    const float cardPad = UiF(compact ? 8.0f : 10.0f);
                    const bool selectedInfo = !compact && !similarityOn &&
                        normalThumbnailSelection_.size() == 1u &&
                        !SamePath(infoPath, CurrentSourcePath());
                    const std::wstring browsingSourcePath = CurrentSourcePath();
                    const float sourceLineHeight = selectedInfo ? UiF(16.0f) : 0.0f;
                    DrawThumbnailText(selectedInfo ? L"已选项目" : (similarityOn ? L"相似基准图" : L"原图信息"),
                        D2D1::RectF(card.left + cardPad, card.top + UiF(3), card.right - cardPad, card.top + UiF(compact ? 22.0f : 24.0f)), muted);
                    const D2D1_RECT_F imageBox = D2D1::RectF(
                        card.left + cardPad, card.top + UiF(compact ? 29.0f : 31.0f) + sourceLineHeight,
                        card.left + UiF(compact ? 62.0f : 68.0f),
                        std::min(card.bottom - UiF(compact ? 11.0f : 12.0f), card.top + UiF(compact ? 94.0f : 103.0f) + sourceLineHeight));""",
    "selected sidebar card title and image",
)
replace_once(
    """                    DrawThumbnailInfoFilename(ThumbnailFilename(infoPath),
                        D2D1::RectF(infoLeft, card.top + UiF(compact ? 25.0f : 27.0f), card.right - UiF(compact ? 7.0f : 8.0f), filenameBottom), text, compact);""",
    """                    DrawThumbnailInfoFilename(ThumbnailFilename(infoPath),
                        D2D1::RectF(infoLeft, card.top + UiF(compact ? 25.0f : (selectedInfo ? 44.0f : 27.0f)), card.right - UiF(compact ? 7.0f : 8.0f), filenameBottom), text, compact);""",
    "selected sidebar filename offset",
)
replace_once(
    """                    else if (!compact && currentSourceFileSizeKnown_) infoBytes = currentSourceFileSize_;""",
    """                    else if (!compact && !selectedInfo && currentSourceFileSizeKnown_) infoBytes = currentSourceFileSize_;""",
    "selected sidebar size source",
)
replace_once(
    """                        const std::wstring detailLine = dimensionText + (infoBytes ? L"  ·  " + FormatFileSize(infoBytes) : L"");
                        DrawThumbnailText(detailLine, D2D1::RectF(infoLeft, card.bottom - UiF(46), card.right - UiF(8), card.bottom - UiF(22)), text);
                        if (similarityOn) {""",
    """                        const std::wstring detailLine = dimensionText + (infoBytes ? L"  ·  " + FormatFileSize(infoBytes) : L"");
                        if (selectedInfo) {
                            DrawThumbnailText(detailLine, D2D1::RectF(infoLeft, card.bottom - UiF(64), card.right - UiF(8), card.bottom - UiF(40)), text);
                            DrawThumbnailAddressText(L"浏览源图：" + ThumbnailFilename(browsingSourcePath),
                                D2D1::RectF(infoLeft, card.bottom - UiF(38), card.right - UiF(8), card.bottom - UiF(20)), muted);
                        } else {
                            DrawThumbnailText(detailLine, D2D1::RectF(infoLeft, card.bottom - UiF(46), card.right - UiF(8), card.bottom - UiF(22)), text);
                        }
                        if (similarityOn) {""",
    "selected sidebar source label",
)

MAIN_PATH.write_text(source, encoding="utf-8", newline="")
print("Applied PR #103 02A follow-up patches to src/main.cpp.")
