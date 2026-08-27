#!/usr/bin/env python3
from pathlib import Path
import re, sys
ROOT=Path(__file__).resolve().parents[1]
MAIN=(ROOT/'src/main.cpp').read_text(encoding='utf-8')
EDIT=(ROOT/'src/edit_workspace_runtime.h').read_text(encoding='utf-8')
CMAKE=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8')
fail=[]
def need(c,m):
    if not c: fail.append(m)

# Lifecycle/business state may be read, but ViewerApp must not receive mutable refs.
mutable_signatures = (
    r'^\s*bool& Active\(\)', r'^\s*bool& PrepareBusy\(\)',
    r'^\s*std::uint64_t& PrepareGeneration\(\)',
    r'^\s*std::shared_ptr<DecodedImage>& OriginalPreview\(\)',
    r'^\s*FileIdentityRecord& SourceIdentity\(\)', r'^\s*std::wstring& SourcePath\(\)',
    r'^\s*std::wstring& OriginalDiskPath\(\)', r'^\s*bool& ExitAfterSave\(\)',
    r'^\s*bool& SaveBusy\(\)', r'^\s*std::shared_ptr<DecodedImage>& RecipeSourceImage\(\)',
    r'^\s*EditRecipe& Recipe\(\)', r'^\s*std::atomic<std::uint64_t>& RecipePreviewGeneration\(\)')
for pattern in mutable_signatures:
    need(re.search(pattern, EDIT, re.MULTILINE) is None, f'Edit core state is still exposed mutably: {pattern}')

for token in (
    'BeginWorkspace(', 'ResetWorkspace()', 'CompletePrepareGeneration(',
    'MarkSaveQueued()', 'MarkSaveComplete()', 'MarkSaveFailed()',
    'RequestExitAfterSave()', 'ConsumeExitAfterSave()', 'AdoptOriginalDiskPath(',
    'AppendRecipeOperation(', 'TruncateRecipe(', 'NextRecipePreviewGeneration()'):
    need(token in EDIT, f'Edit behavior API missing: {token}')

# No direct writes to the lifecycle/read-only APIs in ViewerApp.
for field in ('Active','PrepareBusy','PrepareGeneration','OriginalPreview','SourceIdentity',
              'SourcePath','OriginalDiskPath','ExitAfterSave','SaveBusy','RecipeSourceImage','Recipe'):
    need(re.search(r'editWorkspaceRuntime_\.'+field+r'\(\)\s*=', MAIN) is None,
         f'ViewerApp still writes Edit state directly: {field}')
need('editWorkspaceRuntime_.Recipe().Append(' not in MAIN, 'ViewerApp still appends Recipe directly')
need('editWorkspaceRuntime_.Recipe().operations.resize' not in MAIN, 'ViewerApp still truncates Recipe directly')
need('editWorkspaceRuntime_.RecipePreviewGeneration()' not in MAIN,
     'ViewerApp still reaches mutable recipe preview generation')

for token in (
    'editWorkspaceRuntime_.BeginWorkspace(', 'editWorkspaceRuntime_.ResetWorkspace()',
    'editWorkspaceRuntime_.MarkSaveQueued()', 'editWorkspaceRuntime_.MarkSaveFailed()',
    'editWorkspaceRuntime_.ConsumeExitAfterSave()', 'editWorkspaceRuntime_.AppendRecipeOperation('):
    need(token in MAIN, f'ViewerApp is not routed through Edit behavior API: {token}')

# Compile-shape regression found while entering Phase11: keep the source identity declaration intact.
save_start=MAIN.find('bool QueueEditSessionSave(bool notifyUser')
save_end=MAIN.find('bool QueueRecipeSave(', save_start)
save=MAIN[save_start:save_end] if save_start>=0 and save_end>save_start else ''
need('FileIdentityRecord identity = editWorkspaceRuntime_.SourceIdentity().valid' in save,
     'QueueEditSessionSave lost its FileIdentityRecord identity declaration')
need('result->sourceFileIdentity = identity;' in save,
     'QueueEditSessionSave no longer binds the verified source identity to the save job')
need('? editWorkspaceRuntime_.SourceIdentity() : QueryFileIdentity(editWorkspaceRuntime_.SourcePath());' in save,
     'QueueEditSessionSave source identity fallback chain is incomplete')

need('QiewerModularizationV3Phase11EditBehaviorContract' in CMAKE, 'Phase11 contract not registered')
if fail:
    print('MODULARIZATION V3 PHASE11 EDIT BEHAVIOR CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: normal Edit workspace lifecycle/save/recipe behavior is owned by EditWorkspaceRuntime')
