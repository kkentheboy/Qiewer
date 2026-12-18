#!/usr/bin/env python3
from pathlib import Path
import re, sys

from viewer_app_source import read_viewer_app_main_body
ROOT=Path(__file__).resolve().parents[1]
MAIN=read_viewer_app_main_body(ROOT)
SEQ=(ROOT/'src/sequence_session_runtime.h').read_text(encoding='utf-8')
EDIT=(ROOT/'src/edit_workspace_runtime.h').read_text(encoding='utf-8')
RECIPE=(ROOT/'src/recipe_save_runtime.h').read_text(encoding='utf-8')
CMAKE=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8')
SUITE=(ROOT/'tools/run_contract_suite.py').read_text(encoding='utf-8')
fail=[]
def need(c,m):
    if not c: fail.append(m)
need('#include "sequence_session_runtime.h"' in MAIN, 'sequence session header not used by main')
need('fasticc::SequenceSessionRuntime sequenceSession_;' in MAIN, 'ViewerApp does not own one sequence session')
need('fasticc::EditWorkspaceRuntime editWorkspaceRuntime_;' in MAIN, 'ViewerApp does not own one edit workspace runtime')
need('fasticc::RecipeSaveRuntime recipeSave_;' in MAIN, 'recipe disk-save protocol does not have a dedicated runtime')
legacy_seq=(
 'currentSequenceAvailable_','sequenceUsesEmbeddedAnimation_','sequenceAnimatedSource_','sequenceAnimationTimeline_',
 'sequenceRuntimeState_','sequencePlaying_','sequencePlaybackRequested_','sequenceBuffering_','sequenceFrames_',
 'sequenceFrameNumbers_','sequenceCursor_','sequenceFps_','sequenceGpuBudgetBytes_','sequenceCandidateFlags_'
)
legacy_edit=(
 'editWorkspaceActive_','editWorkspacePrepareBusy_','editWorkspacePrepareGeneration_','editSession_',
 'editSessionOriginalPreview_','editSessionSourceIdentity_','editSessionSourcePath_','editSessionOriginalDiskPath_',
 'editExitAfterSave_','editSaveBusy_','recipeSourceImage_','editRecipe_','recipeSaveGeneration_',
 'recipePreviewGeneration_','recipeSaveGenerationTokens_','recipePreviewThreads_', 'pendingRecipeSaves_',
 'queuedRecipeRevisions_','latestRecipeSaveGeneration_','failedRecipeSaves_','recipeSaveQueue_','recipeSaveWorker_'
)
for token in legacy_seq+legacy_edit:
    need(re.search(r'\b'+re.escape(token)+r'\b',MAIN) is None, f'legacy ViewerApp-owned state remains: {token}')
for token in ('class SequenceSessionRuntime','frames_','frameNumbers_','runtimeState_','playbackRequested_','buffering_','cursor_','fps_','candidateFlags_'):
    need(token in SEQ, f'sequence session missing state: {token}')
for token in ('class EditWorkspaceRuntime','active_','session_','originalPreview_','sourceIdentity_','sourcePath_','recipeSourceImage_','recipe_','recipePreviewGeneration_','recipePreviewThreads_'):
    need(token in EDIT, f'edit workspace runtime missing state: {token}')
for token in ('class RecipeSaveRuntime','generation_','generationTokens_','pendingCount_','queuedRevisions_','latestGenerationBySource_','failedSaves_','queue_','worker_'):
    need(token in RECIPE, f'recipe save runtime missing state: {token}')
# Platform scheduler/presentation state is intentionally not forced into portable business sessions.
for token in ('fasticc::PlaybackTicker playbackTicker_;','LARGE_INTEGER qpcFrequency_','LARGE_INTEGER sequenceClockOrigin_'):
    need(token in MAIN, f'platform sequence scheduler was incorrectly moved: {token}')
# PSD/AI editors remain separate.
need('HWND aiElementEditWindow_' in MAIN and 'HWND psdQuickEditWindow_' in MAIN, 'PSD/AI editor ownership was unexpectedly merged')
need('QiewerSequenceSessionRuntimeTests' in CMAKE, 'sequence session C++ test not registered')
need('QiewerEditWorkspaceSessionStateTests' in CMAKE, 'edit workspace session C++ test not registered')
need('test_sequence_edit_session_ownership_contract.py' in SUITE and 'QiewerArchitectureContracts' in CMAKE, 'phase4 ownership contract not registered')
if fail:
    print('SEQUENCE/EDIT SESSION OWNERSHIP CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: Sequence/Edit business state is owned by dedicated runtimes')
