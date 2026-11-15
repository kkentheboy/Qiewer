#include "operation_gate.h"

#include <cassert>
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
    assert(OperationGate::NativeRecycleAvailable());

    {
        const OperationGate gate(NormalState());
        assert(gate.CanNavigate().allowed);
        assert(gate.CanMutateImage().allowed);
        assert(gate.CanEnterEdit().allowed);
        assert(gate.CanStartExternalEdit().allowed);
        assert(gate.CanCommit().allowed);
        assert(gate.CanDelete().allowed);
        assert(gate.CanRemoveSplitSource().allowed);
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
        // Detached background save/commit of another source leaves the newly opened
        // source unblocked (editSaveBusy=false, sourceSavePending=false) even while
        // recipeSaveBusy and fileCommitBusy are true.
        auto state = NormalState();
        state.recipeSaveBusy = true;
        state.fileCommitBusy = true;
        state.sourceSavePending = false;
        state.editSaveBusy = false;
        OperationGate gate(state);
        assert(gate.CanNavigate().allowed);
        assert(gate.CanMutateImage().allowed);
        assert(gate.CanEnterEdit().allowed);
        assert(gate.CanCommit().allowed);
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
        assert(!gate.CanNavigate().allowed);
    }

    // Full Editor and QuickOverlay both retain the Normal workspace enum.
    // Browsing must not detach the displayed source from their live Session,
    // including during a save or accepted exit animation.
    for (int phase = 0; phase != 4; ++phase) {
        auto state = NormalState();
        state.editWorkspaceActive = true;
        state.dirty = phase != 0;
        state.editSaveBusy = phase == 2;
        state.editExitVisualActive = phase == 3;
        const OperationGate gate(state);
        assert(!gate.CanNavigate().allowed);
        assert(gate.CanNavigate().block == OperationGateBlock::WorkspaceMode);
        assert(!gate.CanReplaceSource().allowed);
        assert(gate.CanReplaceSource().block == OperationGateBlock::WorkspaceMode);
        state.editWorkspaceActive = false;
        state.editSaveBusy = false;
        state.editExitVisualActive = false;
        assert(OperationGate(state).CanNavigate().allowed);
        assert(OperationGate(state).CanReplaceSource().allowed);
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
