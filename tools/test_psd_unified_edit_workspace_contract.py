from pathlib import Path

from viewer_app_source import read_psd_quick_edit_source, read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
main = read_viewer_app_main_body(ROOT)
ui = read_psd_quick_edit_source(ROOT)
api = (ROOT / 'external/PsdQuickEdit/src/psd_quick_edit.h').read_text(encoding='utf-8')
core_h = (ROOT / 'external/PsdQuickEdit/src/psd_text_core.h').read_text(encoding='utf-8')
core = (ROOT / 'external/PsdQuickEdit/src/psd_text_core.cpp').read_text(encoding='utf-8')
encoder = (ROOT / 'external/PsdQuickEdit/src/thumbnail_encoder_win.cpp').read_text(encoding='utf-8')

checks = {
    'PSD routes through normal Edit entry': 'IsPsdExtension(editSource)' in main and 'EnterPsdQuickEdit();' in main,
    'legacy PSD context menu removed': '快速编辑 PSD' not in main,
    'workspace is hidden child overlay until host commit':
        'WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS' in ui and
        'WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS' not in ui,
    'full Qiewer canvas retained without erase repaint':
        'SetWindowPos(g_imagePreview, nullptr, 0, 0, clientW, clientH' in ui and
        'SWP_NOREDRAW' in ui,
    'Qiewer canvas background': 'D2D1::ColorF(0.84f, 0.84f, 0.84f)' in ui and 'editorshell::kCanvasColor' in ui,
    'floating panel chrome': all(x in ui for x in ('g_leftPanelRect','g_topPanelRect','g_rightPanelRect','g_bottomPanelRect','g_batchPanelRect','DrawPsdWorkspaceChromeD2D')),
    'floating panel chrome has no sibling z-order race':
        'setVisible(panel, false)' in ui and 'g_imagePreviewZOrderInitialized' in ui and
        'DrawPsdWorkspaceChromeGdi' in ui,
    'single select tool plus batch and content adjust substate':
        all(x in ui for x in ('IDC_TOOL_SELECT_MOVE', 'IDC_TOOL_BATCH', 'g_imageContentAdjustMode',
                              'PsdImageContentAdjustActive', 'SetImageContentAdjustMode')) and
        all(x not in ui for x in ('IDC_TOOL_TEXT', 'IDC_TOOL_IMAGE', 'IDC_TOOL_TRANSFORM',
                                  'g_toolTextButton', 'g_toolImageButton', 'g_toolTransformButton')),
    'UI v2.1 controls eliminate legacy Win32 edges, ticks and ChooseColorW':
        all(x not in ui for x in ('WS_EX_CLIENTEDGE', 'ChooseColorW', 'TBS_AUTOTICKS', 'LBS_OWNERDRAWFIXED')) and
        all(x in ui for x in ('EnableCenteredEditRoundedBorder(', 'ShowHslColorPicker(',
                              'DrawPropertyTrackbar(', 'CBS_OWNERDRAWFIXED', 'TBS_NOTICKS')),
    'compact variable-height layer list and dynamic inspector card':
        all(x in ui for x in ('LBS_OWNERDRAWVARIABLE', 'case WM_MEASUREITEM:', 'DesiredLayerRowHeightPx(',
                              'SyncLayerListItemHeights(', 'g_propertyCardRect', 'DrawPsdInspectorChromeD2D')),
    'warm amber selection overlay and UiPalette history pane':
        'RGB(255, 186, 0)' not in ui and 'RGB(255,186,0)' not in ui and
        all(x in ui for x in ('BuildPsdSelectionOverlay', 'DrawPsdSelectionOverlayD2D',
                              'UiPalette::kBrandLightFill', 'UiPalette::kBrandLightBorder')),
    'right layer search/tree': 'g_layerSearchEdit' in ui and 'g_layerList' in ui and 'g_collapsedGroupStackIndices' in ui,
    'quick/complete view is session-owned and reset on open':
        'LayerViewFilter g_layerView = LayerViewFilter::All' in ui and 'ResetLayerViewState();' in ui and
        'g_layerView = LayerViewFilter::All;' in ui and 'CB_SETCURSEL, 1, 0' in ui and
        all(x in ui for x in ('LayerViewFilter::All', 'LayerViewFilter::Text', 'LayerViewFilter::Image', 'LayerViewFilter::Smart', 'LayerViewFilter::Restricted', 'LayerViewFilter::Protected')),
    'search traverses collapsed groups and matches actual text and alias':
        'g_layerView == LayerViewFilter::All && query.empty()' in ui and 'li.editedText' in ui[ui.index('bool UnifiedLayerMatchesSearch'):ui.index('std::optional<UnifiedLayerRef> CurrentUnifiedSelectionRef()')] and
        'g_layerAliases.find(ref.stackIndex)' in ui[ui.index('bool UnifiedLayerMatchesSearch'):ui.index('std::optional<UnifiedLayerRef> CurrentUnifiedSelectionRef()')],
    'canvas uses complete layer index and reveals filtered hits':
        'for (const auto& ref : g_allUnifiedLayers)' in ui[ui.index('std::optional<UnifiedLayerRef> HitTestWorkspaceLayer(double canvasX, double canvasY) {'):ui.index('void PopulateLayerList(')] and
        'g_revealedLayerStack = ref.stackIndex;' in ui and 'LB_SETTOPINDEX' in ui,
    'view changes preserve pending text selection and clear stale inspector on empty search':
        'if (!pending && !revealed' in ui and 'if (pending || (!g_textEditPending' in ui and '没有匹配的图层' in ui,
    'manual target and alias editing are wired to native controls':
        'IDC_LAYER_TARGET_MENU && code == BN_CLICKED' in ui and 'IDC_LAYER_ALIAS_EDIT && code == EN_CHANGE' in ui and
        'SetQuickLayerTarget(*ref' in ui and 'g_layerAliases[ref->stackIndex] = alias;' in ui,
    'existing controlled GUI regression exercises filter/alias/selection without dirty state':
        'Qiewer_Phase3_NoMatch_4e10f9' in ui and 'Qiewer_Phase3_Alias_4e10f9' in ui and 'Qiewer_Phase3_Pending_NoMatch' in ui and
        'g_undoHistory.size() != initialUndoHistory.size()' in ui,

    'unsupported layers stay visible read-only': '[只读]' in ui and 'UnifiedLayerKind::Other' in ui,
    'lazy layer thumbnails': 'RequestLayerThumbAsync' in ui and 'g_layerThumbCache' in ui and '64' in ui,
    'PSD preview helper declared before early reload use': ui.find('void RefreshImageBasePreview(bool includeCurrentTextEdits);') < ui.find('void ReloadWorkspaceAfterSnapshot('),
    'batch thumbnail uses async request API': 'if (!thumb) RequestLayerThumbAsync(ref);' in ui and 'RequestLayerThumb(ref)' not in ui,
    'single WM_NOTIFY switch case': ui.count('case WM_NOTIFY:') == 1,
    'batch thumbnail sizing uses bounded integer dimensions':
        'const int headerH = BatchRowHeaderHeightPx(g_hwnd);' in ui and
        'const int iconSz = px(30);' in ui and
        'const int maxSide = std::max(16, std::min(headerH - 6, iconSz));' in ui and
        'const int dw = std::max(1, static_cast<int>(std::lround(thumb->width * sc)));' in ui and
        'const int dh = std::max(1, static_cast<int>(std::lround(thumb->height * sc)));' in ui,
    'batch table has real thumbnail draw': 'NM_CUSTOMDRAW' in ui and 'CachedLayerThumb(ref)' in ui and 'StretchDIBits' in ui,
    'pending text blocks layer switch': 'g_textEditPending' in ui and 'g_pendingTextLayerIndex' in ui and 'SetFocus(g_textEdit)' in ui,
    'text confirm is one operation': 'ConfirmPendingTextEdit' in ui and 'CommitOperationFromBaseline' in ui,
    'restoring PSD history cannot write stale native form values back':
        'if (!PsdCanMutate() || g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedLayer < 0 ||' in ui and
        'if (!PsdCanMutate() || g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedImageLayer < 0 ||' in ui and
        ui.index('g_historyRestoreInProgress = true;', ui.index('void ReloadWorkspaceAfterSnapshot(')) <
        ui.index('PopulateLayerList();', ui.index('void ReloadWorkspaceAfterSnapshot(')),
    'text overflow red warning is derived on the exact worker and cached by identity':
        'textWouldOverflow' not in ui and 'MeasurePsdTextOverflow' not in ui and
        'editedTextPreview(0, textNote, &overflowWarnings,' in ui and
        'g_textOverflowWarnings = std::move(result->overflowWarnings)' in ui and
        all(x in ui[ui.index('std::optional<RECT> CachedTextOverflowBounds'):ui.index('bool DocumentHasPendingImageReplacement')] for x in
            ('g_textOverflowGeneration', 'g_textOverflowSession', 'g_textOverflowDocument', 'g_textOverflowRevision')) and
        '超出原框' in ui and '0.92f, 0.18f, 0.16f' in ui,
    'text visual change predicate covers all five properties and is shared by save/preview/dirty':
        all(x in ui[ui.index('bool HasTextRasterChange'):ui.index('using TextOverflowWarnings')] for x in
            ('editedText', 'fontChanged', 'fontSizeChanged', 'colorChanged', 'alignmentChanged')) and
        'const bool visualDirty = HasTextRasterChange(li);' in ui and
        'li.dirty = li.nameChanged || HasVisualTextChange(li);' in ui and
        'const bool visualChanged = HasTextRasterChange(e);' in ui,
    'text capability is checked by inspector, mutation, preview, batch and save':
        all(x in ui for x in ('TextVisualEditCapability(*this, i)',
            'TextVisualEditCapability(doc, i)', 'TextVisualEditCapability(*g_doc, edit.sourceIndex)',
            'TextVisualEditCapability(*g_doc, static_cast<size_t>(idx))',
            'TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer))',
            'TextVisualEditCapability(*g_doc, i)')) and
        'LayerOperation::EditText' in ui and
        'depth_ != 8 || color_mode_ != 3' in core[core.index('if (operation == LayerOperation::EditText)'):] and
        'IsWindowEnabled(g_fontSizeEdit)' in ui and 'invalid.editedFontSize = invalid.originalFontSize + 1.0;' in ui,
    'text draft invalidates the previous exact result before queueing':
        'CancelExactPreviewWork();' in ui[ui.index('void ScheduleExactPreviewAsync() {'):ui.index('void StopPreviewWorker() {')] and
        ui.index('CancelExactPreviewWork();', ui.index('void ScheduleExactPreviewAsync() {')) <
        ui.index('QueueExactPreviewAsync();', ui.index('void ScheduleExactPreviewAsync() {')) <
        ui.index('SetTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE', ui.index('void ScheduleExactPreviewAsync() {')),
    'text color metadata persistence': 'setTextColor' in core_h and 'mutateTyShTextColor' in core,
    'text alignment metadata persistence': 'setTextJustification' in core_h and 'mutateTyShTextJustification' in core,
    'image content/container separated': all(x in ui for x in ('imageRotation','originalContainer','currentContainer','ContainerMode')),
    'content position rotation controls': all(x in ui for x in ('IDC_IMAGE_OFFSET_X','IDC_IMAGE_OFFSET_Y','IDC_IMAGE_ROTATION')),
    'container aspect lock enforced': 'containerAspectLocked' in ui and 'const double aspect' in ui,
    'remove container makes image own frame': all(x in ui for x in ('BakeImageIntoRemovedContainer','removedBaseContainer','MoveRemovedImageContainer','ScaleRemovedImageContainer')),
    'removed container stays reversible': 'ii.currentContainer = ii.originalContainer' in ui and 'ii.removedBaseValid = false' in ui,
    'dual-mode image replace and SectionCard inspector':
        all(x in ui for x in ('IDC_IMAGE_CHOOSE_FRAME_BUTTON', 'IDC_IMAGE_BOUNDARY_FREE',
                              'IDC_IMAGE_BOUNDARY_FRAME', 'IDC_IMAGE_FIT_OPT_0',
                              'PsdInspectorItemKind::SectionCard', 'g_inspectorUsesSectionCards',
                              'ApplyFreeBoundsFitPlacement', 'SwitchCurrentImageBoundaryMode')) and
        'if (image.containerMode == ContainerMode::Removed)' in ui[ui.index('ComputeImageMaskBounds'):ui.index('ViewportImagePlacement')] and
        'rebuildChannelTableWithAlpha' in core,
    'shared smart source keeps instance transforms local': 'Placed-instance transforms are intentionally local' in ui and 'copySourceImage' in ui,
    'batch rejects conflicting shared smart source replacements': 'stagedSmartSources' in ui and '这些实例共享源内容' in ui,
    'operation history survives save': 'g_savedRevision = g_currentRevision' in ui and 'g_undoHistory' in ui and 'g_redoHistory' in ui,
    'batch confirm one undo node': 'CommitOperationFromBaseline(std::move(baseline), L"批量修改")' in ui,
    'preview budgets 1024/1600': 'IMAGE_INTERACTION_SOURCE_MAX_EDGE = 1024' in ui and 'IMAGE_PREVIEW_MAX_EDGE = 1600' in ui,
    'embedded thumbnail fallback is disclosed in the inspector':
        'addSectionRow(g_imagePreviewHint, 40);' in ui and '当前为内嵌缩略图预览，清晰度受限。' in ui,
    'save PSD stays in workspace': 'void SaveOriginalDocument()' in ui and 'DestroyWindow(g_hwnd)' not in ui[ui.find('void SaveOriginalDocument()'):ui.find('void OnFontSelectionChanged()')],
    'render then normal image edit message': 'kMessageQuickEditRenderAsImage' in api and 'RenderAsImageAndEdit' in ui and 'pendingEditWorkspaceRequestPath_ = FullPath(*rendered);' in main and 'pendingPsdRenderedEditPath_' not in main,
    'queued ready cannot reveal an accepted closing workspace':
        'bool IsClosing(HWND workspace) noexcept' in api and
        'qiewer::psdedit::IsClosing(psdQuickEditWindow_)' in
        main[main.index('case qiewer::psdedit::kMessageQuickEditReady:'):
             main.index('case qiewer::psdedit::kMessageQuickEditSaved:')],
    'native export and render require edited or full source composite':
        'auto full = NativeImagePreviewBase(note);' in
        ui[ui.index('void ExportImageModulePreview()'):ui.index('void StoreCurrentImageEdits() {')] and
        'auto full = NativeImagePreviewBase(note);' in
        ui[ui.index('void RenderAsImageAndEdit()'):ui.index('void SaveDocument()')] and
        'LoadPsdEmbeddedThumbnailWic' not in
        ui[ui.index('std::optional<psdtext::RgbRaster> NativeImagePreviewBase('):
           ui.index('void ReleasePreviewD2DTarget()')],
    'export PNG JPG TIFF': 'TIFF 图像' in ui and 'GUID_ContainerFormatTiff' in encoder,
}

failed = [name for name, ok in checks.items() if not ok]
if failed:
    print('PSD UNIFIED EDIT WORKSPACE CONTRACT FAILED')
    for name in failed:
        print('-', name)
    raise SystemExit(1)
print('PSD UNIFIED EDIT WORKSPACE CONTRACT PASSED')
for name in checks:
    print('-', name)
