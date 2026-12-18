from pathlib import Path
import re

from viewer_app_source import read_viewer_app_main_body

ROOT = Path(__file__).resolve().parents[1]
MAIN = read_viewer_app_main_body(ROOT)
GATE = (ROOT / 'src' / 'ui_async_gate.h').read_text(encoding='utf-8')
PIPE_H = (ROOT / 'src' / 'viewer_pipeline_runtime.h').read_text(encoding='utf-8')
COMPARE_H = (ROOT / 'src' / 'compare_session_runtime.h').read_text(encoding='utf-8')

for token in (
    'UiAsyncTicket Begin(std::wstring sourceIdentity);',
    'void Cancel();',
    'bool CanCommit(const UiAsyncTicket& ticket) const;',
    'bool DeliverIfCurrent(const UiAsyncTicket& ticket, const std::function<bool()>& deliver) const;',
):
    assert token in GATE, f'missing standard async authority API: {token}'

for token in (
    'Foreground = 0',
    'Upgrade,',
    'Prefetch,',
    'std::array<UiAsyncGate',
):
    assert token in PIPE_H, f'missing pipeline authority structure: {token}'

def pipeline_call_exists(method: str, lane: str) -> bool:
    # Formatting may span lines after ownership refactors; keep the same semantic
    # contract by requiring the exact runtime, method, and lane in one call.
    pattern = (
        rf'viewerPipeline_\.{method}\(\s*'
        rf'fasticc::ViewerPipelineLane::{lane}\s*,'
    )
    return re.search(pattern, MAIN) is not None

for lane in ('Foreground', 'Upgrade', 'Prefetch'):
    assert pipeline_call_exists('Begin', lane), f'missing pipeline Begin authority for {lane}'
    assert pipeline_call_exists('CanCommit', lane), f'missing pipeline CanCommit authority for {lane}'
    assert pipeline_call_exists('DeliverIfCurrent', lane), f'missing pipeline delivery authority for {lane}'
for dead in ('loadAsyncGate_', 'upgradeAsyncGate_', 'prefetchAsyncGate_'):
    assert dead not in MAIN, f'old pipeline gate owner returned: {dead}'

# Major workspaces keep using the same UiAsyncGate authority primitive even when
# their feature-specific ownership is moved in later phases.
for token in (
    'pdfRuntime_.Async().CanCommit(result->kind, result->ticket)',
    'editWorkspaceRuntime_.CanCommitPrepare(result->ticket)',
    'compareSession_.CanCommitLoad(roleIndex, result->generation, result->ticket)',
    'ocrAsyncGate_.CanCommit(',
):
    assert token in MAIN, f'feature lost common async authority: {token}'


assert 'async_.CanCommit(index,CompareAsyncLane::Load,ticket)' in COMPARE_H, \
    'CompareSessionRuntime no longer delegates load authority to UiAsyncGate'
assert 'async_.DeliverIfCurrent(index,CompareAsyncLane::Load,ticket,deliver)' in COMPARE_H, \
    'CompareSessionRuntime no longer delegates load delivery to UiAsyncGate'
assert 'async_.CanCommit(index,CompareAsyncLane::Upgrade,ticket)' in COMPARE_H, \
    'CompareSessionRuntime no longer delegates upgrade authority to UiAsyncGate'

print('PASS: common async authority + main viewer pipeline ownership contract')
