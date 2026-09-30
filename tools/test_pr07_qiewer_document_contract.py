#!/usr/bin/env python3
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
document = (ROOT / 'src/qiewer_document.h').read_text(encoding='utf-8-sig')
layer = (ROOT / 'src/qiewer_layer.h').read_text(encoding='utf-8-sig')
tree = (ROOT / 'src/qiewer_layer_tree.h').read_text(encoding='utf-8-sig')
document_core = '\n'.join((document, layer, tree))
session = (ROOT / 'src/edit_session.h').read_text(encoding='utf-8-sig')
workspace_h = (ROOT / 'src/edit_workspace_runtime.h').read_text(encoding='utf-8-sig')
workspace_cpp = (ROOT / 'src/edit_workspace_runtime.cpp').read_text(encoding='utf-8-sig')
psd = (ROOT / 'external/PsdQuickEdit/src/psd_quick_edit.h').read_text(encoding='utf-8-sig')
architecture = (ROOT / 'docs/QIEWER_ARCHITECTURE_STANDARD.md').read_text(encoding='utf-8-sig')

# Persistent Document Core contains structure/content vocabulary and no session/runtime ownership.
for token in (
    'struct DocumentId', 'struct ObjectId', 'struct DocumentCanvas',
    'struct DocumentTransform', 'struct DocumentMaskReference',
    'struct DocumentResourceReference', 'enum class DocumentBlendMode',
    'enum class DocumentObjectKind', 'struct QiewerLayer',
    'class QiewerLayerTree', 'struct DocumentSnapshot', 'class QiewerDocument'):
    assert token in document_core, token
assert 'using DocumentObject = QiewerLayer;' in layer
for forbidden in (
    'selection_', 'undo_', 'redo_', 'savedRevision_', 'HasUnsavedChanges',
    'EditTool', 'std::thread', 'UiAsyncGate', 'prepareBusy_', 'saveBusy_'):
    assert forbidden not in document_core, f'Document Core owns forbidden session/runtime state: {forbidden}'

# PR07 evolves the existing writable authority in place. EditSession is only a source-
# compatibility alias, never a second class/storage owner.
assert 'class DocumentSession' in session
assert session.count('using EditSession = DocumentSession;') == 1
assert 'class EditSession' not in session
for token in ('undo_', 'redo_', 'revision_', 'savedRevision_', 'HasUnsavedChanges'):
    assert token in session, token

# Full src-tree old-authority scan. Legacy helper names such as EditSessionState and
# RenderEditSession are intentionally retained for raster behavior compatibility, but
# no second EditSession object/class/pointer/reference may exist anywhere in production.
source_texts = {}
for path in sorted((ROOT / 'src').rglob('*')):
    if path.suffix.lower() not in {'.h', '.hpp', '.cpp', '.cc', '.cxx', '.inc'}:
        continue
    source_texts[path] = path.read_text(encoding='utf-8-sig')

for path, text in source_texts.items():
    relative = path.relative_to(ROOT).as_posix()
    assert not re.search(r'\bclass\s+EditSession\b', text), f'second EditSession class in {relative}'
    assert not re.search(r'\bstruct\s+EditSession\b', text), f'second EditSession struct in {relative}'
    assert not re.search(r'\bEditSession\s+[A-Za-z_]\w*\s*[;={]', text), f'old EditSession object storage in {relative}'
    assert not re.search(r'\b(?:unique_ptr|shared_ptr|weak_ptr)\s*<\s*EditSession\s*>', text), f'old EditSession smart pointer in {relative}'
    assert not re.search(r'\bEditSession\s*[*&]', text), f'old EditSession pointer/reference in {relative}'

assert '#include "qiewer_document.h"' in workspace_h
assert 'QiewerDocument document_{};' in workspace_h
assert 'DocumentSession session_{};' in workspace_h
assert 'EditSession session_' not in workspace_h
assert 'QiewerDocument& Document()' in workspace_h
assert 'DocumentSession& Session()' in workspace_h
assert 'document_.BeginRaster(' in workspace_cpp
assert 'document_.Reset();' in workspace_cpp

# Raster remains the only runtime document adapter after the PR08 static extraction.
assert 'QiewerDocument' not in psd
assert 'DocumentSession' not in psd

# The long-lived architecture contract must name the same ownership model as source.
# Source checks above enforce uniqueness; documentation checks below intentionally test
# semantic ownership terms instead of binding to one historical sentence verbatim.
assert '`QiewerDocument`' in architecture
assert '`DocumentSession`' in architecture
architecture_lower = architecture.lower()
for token in ('history', 'dirty', 'revision'):
    assert token in architecture_lower, f'architecture no longer documents DocumentSession {token} authority'

print('PASS PR07 persistent Document Core + single DocumentSession raster ownership contract')
