#!/usr/bin/env python3
from pathlib import Path
import re, sys
ROOT=Path(__file__).resolve().parents[1]
MAIN=(ROOT/'src/main.cpp').read_text(encoding='utf-8')
COMPARE=(ROOT/'src/compare_session_runtime.h').read_text(encoding='utf-8')
CMAKE=(ROOT/'CMakeLists.txt').read_text(encoding='utf-8')
fail=[]
def need(c,m):
    if not c: fail.append(m)

# Core Compare business/load/view state may be read by ViewerApp, but it must not be exposed as mutable references.
for pattern in (
    r'^\s*std::array<float,4>& ZoomFactor\(\)', r'^\s*std::array<float,4>& CenterU\(\)',
    r'^\s*std::array<float,4>& CenterV\(\)', r'^\s*std::array<bool,4>& ActualSizePending\(\)',
    r'^\s*std::array<std::atomic<std::uint64_t>,4>& LoadGeneration\(\)',
    r'^\s*std::array<std::atomic<std::uint64_t>,4>& UpgradeGeneration\(\)',
    r'^\s*std::array<std::wstring,4>& PendingPathByPane\(\)',
    r'^\s*std::array<std::wstring,4>& PendingDisplayNameByPane\(\)',
    r'^\s*std::array<std::optional<ImageLoadSource>,4>& PendingSourceByRole\(\)',
    r'^\s*std::array<std::wstring,4>& PanePath\(\)', r'^\s*std::array<std::wstring,4>& PaneDisplayName\(\)',
    r'^\s*std::array<ImageLoadSourceKind,4>& PaneSourceKind\(\)',
    r'^\s*std::array<std::shared_ptr<const std::vector<BYTE>>,4>& PaneClipboardBytes\(\)',
    r'^\s*std::array<std::uint64_t,4>& PaneFileBytes\(\)', r'^\s*std::array<bool,4>& PaneFileBytesKnown\(\)',
    r'^\s*std::array<FileIdentityRecord,4>& PaneIdentity\(\)',
    r'^\s*std::array<std::shared_ptr<DecodedImage>,4>& PaneImage\(\)',
    r'^\s*CompareFamilyNavigationPlan& FamilyNavigationPlan\(\)'):
    need(re.search(pattern,COMPARE,re.MULTILINE) is None, f'Compare core state is still exposed mutably: {pattern}')

# The behavior API must own load completion, detail upgrade, transforms, family-follow transaction and exit snapshot.
for token in (
    'ResetTransforms()', 'ApplyPan(', 'ApplyZoom(', 'ApplyFitActualView(',
    'BeginLoadRequest(', 'TakePendingLoad(', 'CanCommitLoad(', 'DeliverLoadIfCurrent(', 'CommitLoadedPane(',
    'BeginUpgradeRequest(', 'CanCommitUpgrade(', 'DeliverUpgradeIfCurrent(', 'InvalidateUpgrade(', 'CommitPaneImage(',
    'SnapshotPane(', 'BeginFamilyNavigationPlan(', 'BeginNextFamilyFollower(', 'CompleteFamilyFollower(',
    'ResetFamilyNavigationPlan()', 'CommitPaneFilePreview('):
    need(token in COMPARE, f'Compare behavior API missing: {token}')

for token in (
    'compareSession_.ResetTransforms()', 'compareSession_.ApplyPan(', 'compareSession_.ApplyZoom(',
    'compareSession_.ApplyFitActualView(', 'compareSession_.TakePendingLoad(', 'compareSession_.CanCommitLoad(',
    'compareSession_.DeliverLoadIfCurrent(', 'compareSession_.CommitLoadedPane(',
    'compareSession_.BeginUpgradeRequest(', 'compareSession_.CanCommitUpgrade(',
    'compareSession_.DeliverUpgradeIfCurrent(', 'compareSession_.SnapshotPane(',
    'compareSession_.BeginFamilyNavigationPlan(', 'compareSession_.BeginNextFamilyFollower(',
    'compareSession_.CompleteFamilyFollower(', 'compareSession_.CommitPaneFilePreview('):
    need(token in MAIN, f'ViewerApp is not routed through Compare behavior API: {token}')

# ViewerApp may still own D2D bitmaps/thread handles/layout UI, but not mutate core business arrays directly.
core_accessors=(
    'ZoomFactor','CenterU','CenterV','ActualSizePending','LoadGeneration','UpgradeGeneration',
    'PendingPathByPane','PendingDisplayNameByPane','PendingSourceByRole','PendingReasonByRole',
    'PanePath','PaneDisplayName','PaneSourceKind','PaneClipboardBytes','PaneFileBytes','PaneFileBytesKnown','PaneIdentity','PaneImage',
    'FamilyNavigationPlan')
for field in core_accessors:
    base=rf'compareSession_\.{field}\(\)'
    mut=rf'{base}(?:\s*\[[^\]\n]+\])?\s*(?:=(?!=)|\+\+|--|\+=|-=|\.clear\(|\.reset\(|\.fill\(|\.assign\()'
    need(re.search(mut,MAIN) is None, f'ViewerApp still mutates Compare core state directly: {field}')

# Async gate generation and delivery for Compare load/detail must be hidden behind CompareSessionRuntime behavior.
for token in (
    'compareSession_.Async().Begin(', 'compareSession_.Async().CanCommit(', 'compareSession_.Async().DeliverIfCurrent('):
    need(token not in MAIN, f'ViewerApp still bypasses Compare behavior authority: {token}')

# Preserve the original behavioral protections.
need('Commit only after both decode and GPU bitmap creation succeeded' in MAIN,
     'Compare failed-replacement atomic commit protection was lost')
need('preserves the synchronized transform' in MAIN,
     'Compare replacement synchronized-view preservation is no longer explicit')
need('Followers are automatic background synchronization' in MAIN,
     'Compare serial follower navigation protection was lost')
need('SnapshotPane(originalIndex)' in MAIN,
     'Compare exit no longer snapshots the committed Original pane through the session owner')
need('QiewerModularizationV3Phase13CompareBehaviorContract' in CMAKE,
     'Phase13 Compare behavior contract not registered')

if fail:
    print('MODULARIZATION V3 PHASE13 COMPARE BEHAVIOR CONTRACT FAILED')
    for x in fail: print('-',x)
    sys.exit(1)
print('PASS: Compare pane/load/upgrade/view/follow/exit behavior is owned by CompareSessionRuntime')
