#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
document = (ROOT / 'src/qiewer_document.h').read_text(encoding='utf-8-sig')
session = (ROOT / 'src/edit_session.h').read_text(encoding='utf-8-sig')
workspace_h = (ROOT / 'src/edit_workspace_runtime.h').read_text(encoding='utf-8-sig')
workspace_cpp = (ROOT / 'src/edit_workspace_runtime.cpp').read_text(encoding='utf-8-sig')
psd = (ROOT / 'src/psd_quick_edit.h').read_text(encoding='utf-8-sig')

# Persistent Document Core contains structure/content vocabulary and no session/runtime ownership.
for token in (
    'struct DocumentId', 'struct ObjectId', 'struct DocumentCanvas',
    'struct DocumentTransform', 'struct DocumentMaskReference',
    'struct DocumentResourceReference', 'enum class DocumentBlendMode',
    'enum class DocumentObjectKind', 'struct DocumentObject',
    'struct DocumentSnapshot', 'class QiewerDocument'):
    assert token in document, token
for forbidden in (
    'selection_', 'undo_', 'redo_', 'savedRevision_', 'HasUnsavedChanges',
    'EditTool', 'std::thread', 'UiAsyncGate', 'prepareBusy_', 'saveBusy_'):
    assert forbidden not in document, f'QiewerDocument owns forbidden session/runtime state: {forbidden}'

# PR07 evolves the existing writable authority in place. EditSession is only a type alias,
# never a second class/storage owner.
assert 'class DocumentSession' in session
assert 'using EditSession = DocumentSession;' in session
assert 'class EditSession' not in session
for token in ('undo_', 'redo_', 'revision_', 'savedRevision_', 'HasUnsavedChanges'):
    assert token in session, token

assert '#include "qiewer_document.h"' in workspace_h
assert 'QiewerDocument document_{};' in workspace_h
assert 'DocumentSession session_{};' in workspace_h
assert 'EditSession session_' not in workspace_h
assert 'QiewerDocument& Document()' in workspace_h
assert 'DocumentSession& Session()' in workspace_h
assert 'document_.BeginRaster(' in workspace_cpp
assert 'document_.Reset();' in workspace_cpp

# Raster is the only document adapter in PR07. PSD stays on the existing separate path for PR08.
assert 'QiewerDocument' not in psd
assert 'DocumentSession' not in psd

print('PASS PR07 QiewerDocument + single DocumentSession raster ownership contract')
