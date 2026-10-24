#include "operation_gate.h"

#include <cassert>
#include <cwchar>

using fasticc::OperationGate;
using fasticc::OperationGateBlock;
using fasticc::OperationGateState;

static OperationGateState NormalState() {
    OperationGateState state{};
    state.normalWorkspace = true;
    state.windowEnabled = true;
    state.hasSource = true;
    state.hasImage = true;
    state.dirty = true;
    state.currentImageReadyForEditing = true;
    state.currentImageVisuallyEditable = true;
    return state;
}

int main() {
    assert(!OperationGate::NativeRecycleAvailable());
    assert(std::wcscmp(
        OperationGate::NativeRecycleUnavailableReason(),
        L"当前版本暂不支持回收原文件") == 0);

    {
        const OperationGate gate(NormalState());
        assert(gate.CanNavigate().allowed);
        assert(gate.CanMutateImage().allowed);
        assert(gate.CanEnterEdit().allowed);
        assert(gate.CanStartExternalEdit().allowed);
        assert(gate.CanCommit().allowed);
        assert(!gate.CanDelete().allowed);
        assert(gate.CanRemoveSplitSource().allowed);
        assert(gate.CanDelete().block == OperationGateBlock::NativeRecycleUnavailable);
        assert(gate.CanPresentEditControls().allowed);
    }

    {
        auto state = NormalState();
        state.currentImageReadyForEditing = false;
        const OperationGate gate(state);
        assert(gate.CanPresentEditControls().allowed);
        assert(!gate.CanMutateImage().allowed);
        assert(!gate.CanEnterEdit().allowed);
    }

    {
        auto state = NormalState();
        state.clipboardPasteBusy = true;
        OperationGate gate(state);
        assert(!gate.CanNavigate().allowed);
        assert(!gate.CanMutateImage().allowed);
        assert(!gate.CanEnterEdit().allowed);
        assert(!gate.CanStartExternalEdit().allowed);
        assert(!gate.CanDelete().allowed);
        assert(!gate.CanRemoveSplitSource().allowed);
    }

    {
        auto state = NormalState();
        state.recipeSaveBusy = true;
        OperationGate gate(state);
        // Immutable background saves of other sources do not freeze ordinary
        // navigation/editing, but destructive/delete/external actions remain gated.
        assert(gate.CanMutateImage().allowed);
        assert(gate.CanEnterEdit().allowed);
        assert(!gate.CanStartExternalEdit().allowed);
        assert(!gate.CanDelete().allowed);
        assert(!gate.CanRemoveSplitSource().allowed);
        assert(gate.CanNavigate().allowed);
    }

    {
        auto state = NormalState();
        state.sourceSavePending = true;
        OperationGate gate(state);
        assert(!gate.CanMutateImage().allowed);
        assert(!gate.CanEnterEdit().allowed);
        assert(!gate.CanCommit().allowed);
    }

    {
        auto state = NormalState();
        state.editWorkspaceActive = true;
        state.editWorkspaceHasOriginalPreview = true;
        state.editWorkspaceHasSourcePath = true;
        state.editSaveBusy = true;
        OperationGate gate(state);
        const auto decision = gate.CanCommit();
        assert(!decision.allowed);
        assert(decision.block == OperationGateBlock::EditSaveBusy);
        assert(!gate.CanMutateImage().allowed);
    }

    {
        auto state = NormalState();
        state.fileCommitBusy = true;
        OperationGate gate(state);
        assert(gate.CanMutateImage().allowed);
        assert(!gate.CanStartExternalEdit().allowed);
        assert(!gate.CanDelete().allowed);
        assert(!gate.CanRemoveSplitSource().allowed);
    }

    {
        auto state = NormalState();
        state.compareMode = true;
        OperationGate gate(state);
        assert(!gate.CanNavigate().allowed);
        assert(!gate.CanMutateImage().allowed);
        assert(!gate.CanEnterEdit().allowed);
        assert(!gate.CanReplaceSource().allowed);
    }

    {
        auto state = NormalState();
        state.normalWorkspace = false;
        state.sequenceWorkspace = true;
        state.sequenceActive = true;
        OperationGate gate(state);
        assert(gate.CanNavigate().allowed);
        assert(!gate.CanEnterEdit().allowed);
        assert(!gate.CanMutateImage().allowed);
    }


    {
        fasticc::OperationGateState state = NormalState();
        state.closeDrainPending = true;
        const fasticc::OperationGate gate(state);
        assert(!gate.CanNavigate().allowed);
        assert(gate.CanNavigate().block == fasticc::OperationGateBlock::CloseDrainPending);
        assert(!gate.CanMutateImage().allowed);
        assert(!gate.CanCommit().allowed);
        assert(!gate.CanDelete().allowed);
        assert(!gate.CanEnterEdit().allowed);
        assert(!gate.CanStartExternalEdit().allowed);
    }

    {
        fasticc::OperationGateState state = NormalState();
        state.currentImageReadyForEditing = false;
        state.structuredDocument = true;
        state.structuredEditReady = true;
        const fasticc::OperationGate gate(state);
        assert(gate.CanEnterEdit().allowed);
        state.structuredEditReady = false;
        assert(!fasticc::OperationGate(state).CanEnterEdit().allowed);
    }
    return 0;
}
