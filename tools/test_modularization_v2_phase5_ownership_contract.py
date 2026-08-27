#!/usr/bin/env python3
from pathlib import Path
import re, sys
ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT/'src/main.cpp').read_text(encoding='utf-8')
FOLDER = (ROOT/'src/folder_browse_runtime.h').read_text(encoding='utf-8')
RECIPE = (ROOT/'src/recipe_save_runtime.h').read_text(encoding='utf-8')
TEMP = (ROOT/'src/temporary_group_runtime.h').read_text(encoding='utf-8')
COMPARE = (ROOT/'src/compare_session_runtime.h').read_text(encoding='utf-8')
CMAKE = (ROOT/'CMakeLists.txt').read_text(encoding='utf-8')
fail=[]
def need(c,m):
    if not c: fail.append(m)

for token in (
    'fasticc::FolderBrowseRuntime folderBrowse_;',
    'fasticc::RecipeSaveRuntime recipeSave_;',
    'fasticc::TemporaryGroupRuntime temporaryGroupRuntime_;'):
    need(token in MAIN, f'missing runtime ownership in ViewerApp: {token}')

legacy = (
    'folderScanGeneration_', 'folderScanAsyncGate_', 'initialPathGeneration_', 'initialPathAsyncGate_',
    'initialPathResolveThread_', 'folderScanQueue_', 'folderScanThread_', 'folderFileFingerprints_',
    'pendingRecipeSaves_', 'queuedRecipeRevisions_', 'latestRecipeSaveGeneration_', 'failedRecipeSaves_',
    'recipeSaveQueue_', 'recipeSaveWorker_', 'temporaryGroupState_', 'temporaryGroupAvailabilityGeneration_',
    'temporaryGroupAvailabilityAsyncGate_', 'temporaryGroupAvailabilityThread_', 'temporaryGroupFallbackImages_',
    'temporaryGroupSourceFingerprints_', 'temporaryGroupThumbnailCacheWriteAsyncGates_',
    'temporaryGroupFileIdentities_', 'comparePrefixRuleActive_', 'comparePrefixRuleBase_',
    'pendingPrefixCompareAfterFolderScan_')
for token in legacy:
    need(re.search(r'\b'+re.escape(token)+r'\b', MAIN) is None, f'legacy ViewerApp-owned state remains: {token}')

for token in ('class FolderBrowseRuntime','scanGeneration_','scanGate_','initialPathGeneration_',
              'initialPathResolveThread_','rawRasterCompanionPaths_','rasterCompanionByStem_','folderFileFingerprints_','scanQueue_','scanThread_'):
    need(token in FOLDER, f'folder runtime missing ownership: {token}')
for token in ('class RecipeSaveRuntime','generation_','generationTokens_','pendingCount_',
              'queuedRevisions_','latestGenerationBySource_','failedSaves_','queue_','worker_'):
    need(token in RECIPE, f'recipe save runtime missing ownership: {token}')
for token in ('class TemporaryGroupRuntime','state_','fileIdentities_','availabilityGeneration_',
              'availabilityGate_','availabilityThread_','fallbackImages_','sourceFingerprints_',
              'thumbnailCacheWriteGates_'):
    need(token in TEMP, f'temporary group runtime missing ownership: {token}')
for token in ('prefixRuleActive_','prefixRuleBase_','pendingPrefixAfterFolderScan_'):
    need(token in COMPARE, f'Compare session missing prefix-rule ownership: {token}')

# Presentation-only temporary group state intentionally remains with ViewerApp.
for token in ('temporaryGroupGestureBitmap_', 'temporaryGroupAnimationActive_', 'temporaryGroupGapAnimationActive_'):
    need(token in MAIN, f'temporary-group presentation state was incorrectly moved: {token}')

need('QiewerFolderBrowseRuntimeTests' in CMAKE, 'folder runtime C++ test not registered')
need('QiewerTemporaryGroupRuntimeTests' in CMAKE, 'temporary group runtime C++ test not registered')
need('QiewerModularizationV2Phase5OwnershipContract' in CMAKE, 'phase5 ownership contract not registered')

if fail:
    print('MODULARIZATION V2 PHASE5 OWNERSHIP CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: Phase 5 folder/save/temporary-group ownership is modularized')
