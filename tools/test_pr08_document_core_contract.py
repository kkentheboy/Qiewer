#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
document_path = ROOT / 'src/qiewer_document.h'
layer_path = ROOT / 'src/qiewer_layer.h'
tree_path = ROOT / 'src/qiewer_layer_tree.h'
workspace_h = (ROOT / 'src/edit_workspace_runtime.h').read_text(encoding='utf-8-sig')
workspace_cpp = (ROOT / 'src/edit_workspace_runtime.cpp').read_text(encoding='utf-8-sig')

for path in (document_path, layer_path, tree_path):
    assert path.exists(), f'missing PR08 core file: {path.name}'

document = document_path.read_text(encoding='utf-8-sig')
layer = layer_path.read_text(encoding='utf-8-sig')
tree = tree_path.read_text(encoding='utf-8-sig')
core = '\n'.join((document, layer, tree))

# Static Document + Layer/Tree core extraction.
assert '#include "qiewer_layer_tree.h"' in document
assert 'struct QiewerLayer' in layer
assert 'using DocumentObject = QiewerLayer;' in layer
assert 'class QiewerLayerTree' in tree
assert 'QiewerLayerTree layerTree_{};' in document
assert 'const QiewerLayerTree& LayerTree() const noexcept' in document
assert 'std::vector<DocumentObject> roots_' not in document
assert 'FindRecursive' not in document
assert 'std::vector<QiewerLayer> roots_;' in tree
assert 'FindRecursive' in tree

# PR08 must not create a new runtime path or pull loaders/editors/UI/compositors into core.
# Comments may name those boundaries; actual dependencies/types are forbidden.
for forbidden in (
    '#include "edit_session.h"', '#include "edit_workspace_runtime.h"',
    '#include "psd_quick_edit.h"', '#include "editor_integration.h"',
    '#include "ui_async_gate.h"', '#include <windows.h>',
    'PSDReader ', 'PhotoshopAPI ', 'QiewerCompositor ', 'std::thread', 'HWND'):
    assert forbidden not in core, f'PR08 core contains forbidden runtime dependency: {forbidden}'

# Existing Raster adapter must keep using QiewerDocument exactly as before; no direct
# Layer/Tree runtime integration is permitted in this PR.
assert '#include "qiewer_document.h"' in workspace_h
assert 'document_.BeginRaster(' in workspace_cpp
assert 'document_.Reset();' in workspace_cpp
for forbidden in ('qiewer_layer.h', 'qiewer_layer_tree.h', 'QiewerLayer ', 'QiewerLayerTree '):
    assert forbidden not in workspace_h
    assert forbidden not in workspace_cpp

# Dependency direction: core headers may depend only on the lower core headers and STL.
assert '#include "qiewer_layer.h"' in tree
assert 'qiewer_document.h' not in layer
assert 'qiewer_document.h' not in tree
assert 'qiewer_layer_tree.h' not in layer

print('PASS PR08 static QiewerDocument + QiewerLayer/QiewerLayerTree core boundary')
