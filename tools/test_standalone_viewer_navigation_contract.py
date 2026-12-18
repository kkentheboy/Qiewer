#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body
ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
ROUTE = (ROOT/'external/QiewerAdvancedPreview/integration/qiewer/qiewer_preview_route.cpp').read_text(encoding='utf-8-sig')

assert 'if (fasticc::IsImageExtension(path)) return true;' in MAIN
assert 'route == qiewer::integration::BrowseRoute::QiewerRaster ||' in MAIN
assert 'route == qiewer::integration::BrowseRoute::DeferredPreview2D' in MAIN
assert 'if (route == qiewer::integration::BrowseRoute::ModelPlaceholder)' in MAIN
assert 'return BrowseContentKind::None;' in MAIN
assert 'return CurrentFileUsesStandaloneViewer() || IsStandaloneFileViewerPath(requestedPath);' in MAIN
drag = MAIN[MAIN.index('HRESULT HandleOleDragOver'):MAIN.index('HRESULT HandleOleDragLeave')]
assert drag.index('ShouldOpenPathInNewWindow(edgeOleDropPath_)') < drag.index('workspaceMode_ == WorkspaceMode::Compare')
drop = MAIN[MAIN.index('HRESULT HandleOleDrop'):MAIN.index('void HandleDropFiles')]
assert 'const bool openInNewWindow = !selected.empty() && ShouldOpenPathInNewWindow(selected);' in drop
assert drop.index('openInNewWindow') < drop.index('workspaceMode_ == WorkspaceMode::Compare')
handler = MAIN[MAIN.index('void HandleDroppedImagePath'):MAIN.index('HRESULT HandleOleDragEnter')]
assert handler.index('ShouldOpenPathInNewWindow(selected)') < handler.index('const bool comparisonDrop')
assert 'OpenPath(selected);' in handler
assert 'DrawThumbnailBrowserModelFallback' not in MAIN
assert 'Models and PreviewCore-only images participate in left/right browsing' not in ROUTE
assert 'Model3D\n    // is a standalone single-file viewer' in ROUTE
print('PASS: standalone PDF/3D viewer boundary and unsupported-route isolation')
