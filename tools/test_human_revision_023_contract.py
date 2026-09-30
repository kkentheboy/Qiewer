#!/usr/bin/env python3
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'src/main.cpp').read_text(encoding='utf-8-sig').replace('\r\n', '\n')
GATE = ((ROOT / 'src/operation_gate.h').read_text(encoding='utf-8-sig') + '\n' +
        (ROOT / 'src/operation_gate.cpp').read_text(encoding='utf-8-sig'))
CMAKE = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8-sig')

# Revision 023 closes the last architecture family identified in the A-stage
# commit/save audit: operation legality has one pure policy authority.
for name in (
    'CanMutateImage', 'CanCommit', 'CanReplaceSource', 'CanNavigate',
    'CanDelete', 'CanEnterEdit', 'CanStartExternalEdit'):
    assert name in GATE, name

assert 'BuildOperationGateState() const' in MAIN
assert 'state.sourceSavePending' in MAIN
assert 'state.recipeSaveBusy' in MAIN
assert 'state.fileCommitBusy' in MAIN
assert 'state.externalEditPrepareBusy' in MAIN
assert 'state.deleteBusy' in MAIN

# The same gate is visible on UI enablement and actual handlers.
assert 'const fasticc::OperationGate operationGate = CurrentOperationGate();' in MAIN
assert 'operationGate.CanCommit().allowed' in MAIN
assert 'operationGate.CanNavigate().allowed' in MAIN
assert 'CurrentOperationGate().CanDelete()' in MAIN
assert 'CurrentOperationGate().CanStartExternalEdit()' in MAIN
assert 'CurrentOperationGate().CanEnterEdit()' in MAIN

# Keep the intentional presentation-vs-command distinction centralized. During
# same-source quality promotion toolbar buttons may stay visually stable while
# command handlers still require the stricter mutation gate.
assert 'CanPresentEditControls' in GATE
assert 'currentImageVisuallyEditable' in GATE

# Earlier architecture authorities remain present; 023 is the gate layer, not a
# rollback of commit/post-action/physical-publication work.
for token in ('EditCommitCoordinator', 'FileCommitTransaction', 'SourceRevisionToken'):
    assert token in MAIN or token in (ROOT / 'src/edit_commit_coordinator.h').read_text(encoding='utf-8-sig'), token

assert 'QiewerOperationGateTests' in CMAKE
assert 'QiewerOperationGateAuthorityContract' in CMAKE
assert 'QiewerHumanRevision023Contract' in CMAKE

print('PASS: human revision 023 OperationGate contract')
