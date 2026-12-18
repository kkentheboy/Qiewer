#!/usr/bin/env python3
from pathlib import Path

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
LOAD = (ROOT / 'src' / 'image_load_runtime.h').read_text(encoding='utf-8-sig')

def require(text: str, where: str, message: str) -> None:
    if text not in where:
        raise AssertionError(message)

# QW-STALE-001: same-file source/native results must carry a content authority
# that is independent from navigation/load generation.
require('std::uint64_t contentRevision = 0u;', LOAD,
        'DecodeRequest must carry contentRevision authority')
require('result->contentRevision != contentMutationRevision_', MAIN,
        'source/native commit path must reject stale content revisions')
require('InvalidateSourceReplacementCommitAuthority(L"InvertCurrentImage")', MAIN,
        'Invert must invalidate older source/native commit authority')
require('InvalidateSourceReplacementCommitAuthority(L"RotateCurrent")', MAIN,
        'Rotate must invalidate older source/native commit authority')
require('InvalidateSourceReplacementCommitAuthority(L"FlipCurrent")', MAIN,
        'Flip must invalidate older source/native commit authority')
require('InvalidateSourceReplacementCommitAuthority(L"RestoreSnapshot")', MAIN,
        'Undo/Redo snapshot restoration must invalidate older source/native commit authority')
require('pendingUpgrade.contentRevision != contentMutationRevision_', MAIN,
        'delayed native upgrade must not be dispatched after a user mutation')
invert_start = MAIN.index('void InvertCurrentImage()')
invert_end = MAIN.index('void ApplyDetectedEditors(', invert_start)
invert = MAIN[invert_start:invert_end]
require('Session().State().color.invert', invert,
        'Ctrl+I inverse state must be owned by the existing DocumentSession')
require('Session().Checkpoint(L"反相")', invert,
        'Ctrl+I inverse action must checkpoint Session history')
require('dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges()', invert,
        'Ctrl+I inverse dirty state must use canonical saved Session comparison')

# QW-STALE-005: WebP external-edit preparation may complete, but launching an
# editor is a UI side effect and requires the original document authority.
require('std::uint64_t imageGeneration = 0u;', MAIN,
        'external edit result must bind image generation')
require('FileIdentityRecord sourceIdentity{};', MAIN,
        'external edit result must bind source file identity')
require('result->imageGeneration == imageLoad_.CurrentGeneration()', MAIN,
        'external edit callback must validate current image generation')
require('SamePath(result->sourcePath, CurrentSourcePath())', MAIN,
        'external edit callback must validate current document path')
require('sourceIdentityStillMatches', MAIN,
        'external edit callback must validate source file identity')
require('EXTERNAL_EDIT_STALE', MAIN,
        'stale external edit callback must retire without launching the editor')

print('PASS: async commit authority contract')
