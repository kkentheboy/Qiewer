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

    {
        // CanStartAutoImageExport permits Normal and Compare entry points,
        // even when a thumbnail/pane caller supplies an explicit path while hasSource is false,
        // and blocks conflicting workspaces, busy pipelines, shutdown, and Compare transfer lease.
        fasticc::OperationGateState state = NormalState();
        state.hasSource = false;
        assert(fasticc::OperationGate(state).CanStartAutoImageExport().allowed);

        auto compareState = state;
        compareState.normalWorkspace = false;
        compareState.compareMode = true;
        compareState.foregroundLoadBusy = true; // Compare background loads must not block pane/thumbnail export.
        assert(fasticc::OperationGate(compareState).CanStartAutoImageExport().allowed);

        auto checkBlocked = [](auto mutate, OperationGateBlock expected) {
            auto s = NormalState();
            mutate(s);
            const auto decision = fasticc::OperationGate(s).CanStartAutoImageExport();
            assert(!decision.allowed);
            assert(decision.block == expected);
        };
        checkBlocked([](auto& s) { s.shuttingDown = true; }, OperationGateBlock::ShuttingDown);
        checkBlocked([](auto& s) { s.windowEnabled = false; }, OperationGateBlock::WindowDisabled);
        checkBlocked([](auto& s) { s.closeDrainPending = true; }, OperationGateBlock::CloseDrainPending);
        checkBlocked([](auto& s) { s.compareTransferLeaseActive = true; }, OperationGateBlock::CompareTransferLease);
        checkBlocked([](auto& s) { s.normalWorkspace = false; }, OperationGateBlock::WorkspaceMode);
        checkBlocked([](auto& s) { s.editWorkspaceActive = true; }, OperationGateBlock::WorkspaceMode);
        checkBlocked([](auto& s) { s.splitWorkspace = true; }, OperationGateBlock::SplitWorkspace);
        checkBlocked([](auto& s) { s.collageWorkspace = true; }, OperationGateBlock::CollageWorkspace);
        checkBlocked([](auto& s) { s.compressionWorkspace = true; }, OperationGateBlock::CompressionWorkspace);
        checkBlocked([](auto& s) { s.cropMode = true; }, OperationGateBlock::CropMode);
        checkBlocked([](auto& s) { s.chromaMode = true; }, OperationGateBlock::ChromaMode);
        checkBlocked([](auto& s) { s.redactMode = true; }, OperationGateBlock::RedactMode);
        checkBlocked([](auto& s) { s.sequenceActive = true; }, OperationGateBlock::SequenceMode);
        checkBlocked([](auto& s) { s.sequenceWorkspace = true; }, OperationGateBlock::SequenceMode);
        checkBlocked([](auto& s) { s.psdQuickEditActive = true; }, OperationGateBlock::StructuredEditorActive);
        checkBlocked([](auto& s) { s.aiElementEditActive = true; }, OperationGateBlock::StructuredEditorActive);
        checkBlocked([](auto& s) { s.compressionBusy = true; }, OperationGateBlock::CompressionBusy);
        checkBlocked([](auto& s) { s.clipboardPasteBusy = true; }, OperationGateBlock::ClipboardPasteBusy);
        checkBlocked([](auto& s) { s.folderRefreshBusy = true; }, OperationGateBlock::FolderRefresh);
        checkBlocked([](auto& s) { s.deleteBusy = true; }, OperationGateBlock::DeleteBusy);
        checkBlocked([](auto& s) { s.deletedUndoBusy = true; }, OperationGateBlock::DeletedUndoBusy);
        checkBlocked([](auto& s) { s.externalEditPrepareBusy = true; }, OperationGateBlock::ExternalEditPrepareBusy);
        checkBlocked([](auto& s) { s.recipeSaveBusy = true; }, OperationGateBlock::RecipeSaveBusy);
        checkBlocked([](auto& s) { s.fileCommitBusy = true; }, OperationGateBlock::FileCommitBusy);
        checkBlocked([](auto& s) { s.editSaveBusy = true; }, OperationGateBlock::EditSaveBusy);
        checkBlocked([](auto& s) { s.editExitVisualActive = true; }, OperationGateBlock::EditExitVisual);
        checkBlocked([](auto& s) { s.editCommitBusy = true; }, OperationGateBlock::EditCommitBusy);
        checkBlocked([](auto& s) { s.foregroundLoadBusy = true; }, OperationGateBlock::ForegroundLoad);

        // Batch conversion shares workspace/commit safety while permitting initial browse warmup.
        auto warmupState = NormalState();
        warmupState.folderRefreshBusy = true;
        warmupState.foregroundLoadBusy = true;
        assert(fasticc::OperationGate(warmupState).CanStartBatchConversion().allowed);
        warmupState.cropMode = true;
        assert(fasticc::OperationGate(warmupState).CanStartBatchConversion().block == OperationGateBlock::CropMode);
    }
    return 0;
}
