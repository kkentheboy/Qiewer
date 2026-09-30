from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src' / 'main.cpp').read_text(encoding='utf-8')
LIFECYCLE = (ROOT / 'src' / 'async_lifecycle.h').read_text(encoding='utf-8')

assert 'void CloseAsyncOwners(Owners&... owners)' in LIFECYCLE
assert 'std::array<T, N>& owners' in LIFECYCLE

start = MAIN.index('~ViewerApp()')
end = MAIN.index('HRESULT Initialize(', start)
destructor = MAIN[start:end]

expected = (
    'fasticc::CloseAsyncOwners(\n'
    '            folderBrowse_, ocrAsyncGate_, monitorColorAsyncGate_, viewerPipeline_,\n'
    '            pdfRuntime_.Async(), compareSession_.Async(), temporaryGroupRuntime_, editWorkspaceRuntime_);'
)
assert expected in destructor, 'ViewerApp shutdown must use the shared async lifecycle helper'
assert '.SetClosing(true)' not in destructor, 'manual async closing returned to ViewerApp destructor'
assert '.SetWindowAlive(false)' not in destructor, 'manual window-dead propagation returned to ViewerApp destructor'

print('PASS: shared async lifecycle shutdown contract')
