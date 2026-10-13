from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
main = (ROOT / 'src/main.cpp').read_text(encoding='utf-8')
ui = (ROOT / 'external/PsdQuickEdit/src/psd_quick_edit_window.cpp').read_text(encoding='utf-8')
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
    'five PSD tools': all(x in ui for x in ('选择/移动','文字','图片替换','变换','批量修改')),
    'right layer search/tree': 'g_layerSearchEdit' in ui and 'g_layerList' in ui and 'g_collapsedGroupStackIndices' in ui,
    'unsupported layers stay visible read-only': '[只读]' in ui and 'UnifiedLayerKind::Other' in ui,
    'lazy layer thumbnails': 'RequestLayerThumbAsync' in ui and 'g_layerThumbCache' in ui and '64' in ui,
    'PSD preview helper declared before early reload use': ui.find('void RefreshImageBasePreview(bool includeCurrentTextEdits);') < ui.find('void ReloadWorkspaceAfterSnapshot('),
    'batch thumbnail uses async request API': 'if (!thumb) RequestLayerThumbAsync(ref);' in ui and 'RequestLayerThumb(ref)' not in ui,
    'single WM_NOTIFY switch case': ui.count('case WM_NOTIFY:') == 1,
    'batch thumbnail sizing normalizes Win32 LONG to int': 'const int cellHeight = static_cast<int>(cell.bottom - cell.top);' in ui and 'const int cellWidth = static_cast<int>(cell.right - cell.left);' in ui,
    'batch table has real thumbnail draw': 'NM_CUSTOMDRAW' in ui and 'CachedLayerThumb(ref)' in ui and 'StretchDIBits' in ui,
    'pending text blocks layer switch': 'g_textEditPending' in ui and 'g_pendingTextLayerIndex' in ui and 'SetFocus(g_textEdit)' in ui,
    'text confirm is one operation': 'ConfirmPendingTextEdit' in ui and 'CommitOperationFromBaseline' in ui,
    'restoring PSD history cannot write stale native form values back':
        'if (g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedLayer < 0 ||' in ui and
        'if (g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedImageLayer < 0 ||' in ui and
        ui.index('g_historyRestoreInProgress = true;', ui.index('void ReloadWorkspaceAfterSnapshot(')) <
        ui.index('PopulateLayerList();', ui.index('void ReloadWorkspaceAfterSnapshot(')),
    'text overflow red warning': 'textWouldOverflow' in ui and '超出原框' in ui and '0.92f, 0.18f, 0.16f' in ui,
    'text color metadata persistence': 'setTextColor' in core_h and 'mutateTyShTextColor' in core,
    'text alignment metadata persistence': 'setTextJustification' in core_h and 'mutateTyShTextJustification' in core,
    'image content/container separated': all(x in ui for x in ('imageRotation','originalContainer','currentContainer','ContainerMode')),
    'content position rotation controls': all(x in ui for x in ('IDC_IMAGE_OFFSET_X','IDC_IMAGE_OFFSET_Y','IDC_IMAGE_ROTATION')),
    'container aspect lock enforced': 'containerAspectLocked' in ui and 'const double aspect' in ui,
    'remove container makes image own frame': all(x in ui for x in ('BakeImageIntoRemovedContainer','removedBaseContainer','MoveRemovedImageContainer','ScaleRemovedImageContainer')),
    'removed container stays reversible': 'ii.currentContainer = ii.originalContainer' in ui and 'ii.removedBaseValid = false' in ui,
    'shared smart source keeps instance transforms local': 'Placed-instance transforms are intentionally local' in ui and 'copySourceImage' in ui,
    'batch rejects conflicting shared smart source replacements': 'stagedSmartSources' in ui and '这些实例共享源内容' in ui,
    'operation history survives save': 'g_savedRevision = g_currentRevision' in ui and 'g_undoHistory' in ui and 'g_redoHistory' in ui,
    'batch confirm one undo node': 'CommitOperationFromBaseline(std::move(baseline), L"批量修改")' in ui,
    'preview budgets 1024/1600': 'IMAGE_INTERACTION_SOURCE_MAX_EDGE = 1024' in ui and 'IMAGE_PREVIEW_MAX_EDGE = 1600' in ui,
    'embedded thumbnail fallback is disclosed in the inspector':
        'row(g_imagePreviewHint, 40);' in ui and '当前为内嵌缩略图预览，清晰度受限。' in ui,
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
        ui[ui.index('void RenderAsImageAndEdit()'):ui.index('std::filesystem::path TransactionTempPath(')] and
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
