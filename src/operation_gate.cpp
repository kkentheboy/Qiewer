#include "operation_gate.h"

namespace fasticc {

OperationGateDecision OperationGate::CanNavigate() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (state_.compareTransferLeaseActive) return Block(OperationGateBlock::CompareTransferLease);
    if (!state_.normalWorkspace && !state_.sequenceWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    // Raster editor presentations keep WorkspaceMode::Normal. Only the
    // workspace owner may release their source/session before browse resumes.
    if (state_.editWorkspaceActive) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.compareMode || state_.compareVisualMode) return Block(OperationGateBlock::CompareMode);
    if (state_.cropMode) return Block(OperationGateBlock::CropMode);
    if (state_.chromaMode) return Block(OperationGateBlock::ChromaMode);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.psdQuickEditActive || state_.aiElementEditActive) return Block(OperationGateBlock::StructuredEditorActive);
    if (state_.sequenceActive && state_.sequenceBuffering) return Block(OperationGateBlock::SequenceBuffering);
    if (!state_.hasSource) return Block(OperationGateBlock::NoSource);
    if (state_.standaloneViewer) return Block(OperationGateBlock::StandaloneViewer);
    return Allow();
}

OperationGateDecision OperationGate::CanMutateImage() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (state_.editWorkspaceActive) {
        if (state_.editSaveBusy) return Block(OperationGateBlock::EditSaveBusy);
        if (state_.editExitVisualActive) return Block(OperationGateBlock::EditExitVisual);
        if (state_.editCommitBusy) return Block(OperationGateBlock::EditCommitBusy);
        return Allow();
    }
    if (!state_.normalWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.compareMode || state_.compareVisualMode) return Block(OperationGateBlock::CompareMode);
    if (state_.cropMode) return Block(OperationGateBlock::CropMode);
    if (state_.chromaMode) return Block(OperationGateBlock::ChromaMode);
    if (state_.redactMode) return Block(OperationGateBlock::RedactMode);
    if (state_.sequenceActive || state_.sequenceWorkspace) return Block(OperationGateBlock::SequenceMode);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.sourceSavePending) return Block(OperationGateBlock::SourceSavePending);
    if (!state_.currentImageReadyForEditing) return Block(OperationGateBlock::ImageNotEditable);
    return Allow();
}

OperationGateDecision OperationGate::CanCommit() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (state_.editWorkspaceActive) {
        if (!state_.editWorkspaceHasOriginalPreview || !state_.editWorkspaceHasSourcePath) {
            return Block(OperationGateBlock::NoSource);
        }
        if (state_.editSaveBusy) return Block(OperationGateBlock::EditSaveBusy);
        if (state_.editExitVisualActive) return Block(OperationGateBlock::EditExitVisual);
        if (state_.editCommitBusy) return Block(OperationGateBlock::EditCommitBusy);
        if (state_.editorTransientAction) return Block(OperationGateBlock::EditorTransientAction);
        return Allow();
    }
    if (!state_.normalWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.compareMode || state_.compareVisualMode) return Block(OperationGateBlock::CompareMode);
    if (state_.sequenceActive || state_.sequenceWorkspace) return Block(OperationGateBlock::SequenceMode);
    if (!state_.dirty) return Block(OperationGateBlock::NoChanges);
    if (!state_.hasSource) return Block(OperationGateBlock::NoSource);
    if (!state_.hasImage) return Block(OperationGateBlock::NoImage);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.sourceSavePending) return Block(OperationGateBlock::SourceSavePending);
    return Allow();
}

OperationGateDecision OperationGate::CanReplaceSource() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (state_.compareTransferLeaseActive) return Block(OperationGateBlock::CompareTransferLease);
    if (state_.editWorkspaceActive) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.ocrSplitWorkspace) return Block(OperationGateBlock::OcrSplitWorkspace);
    if (state_.splitWorkspace) return Block(OperationGateBlock::SplitWorkspace);
    if (state_.collageWorkspace) return Block(OperationGateBlock::CollageWorkspace);
    if (state_.compressionWorkspace) return Block(OperationGateBlock::CompressionWorkspace);
    if (state_.compareMode || state_.compareVisualMode) return Block(OperationGateBlock::CompareMode);
    if (state_.cropMode) return Block(OperationGateBlock::CropMode);
    if (state_.chromaMode) return Block(OperationGateBlock::ChromaMode);
    if (state_.redactMode) return Block(OperationGateBlock::RedactMode);
    if (state_.sequenceActive || state_.sequenceWorkspace) return Block(OperationGateBlock::SequenceMode);
    if (state_.folderRefreshBusy) return Block(OperationGateBlock::FolderRefresh);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    return Allow();
}

OperationGateDecision OperationGate::CanDelete() const noexcept {
    const auto ready = CanPrepareSourceRemoval();
    if (!ready.allowed) return ready;
    if (!NativeRecycleAvailable()) return Block(OperationGateBlock::NativeRecycleUnavailable);
    return Allow();
}

OperationGateDecision OperationGate::CanRemoveSplitSource() const noexcept {
    const auto ready = CanPrepareSourceRemoval();
    if (!ready.allowed) return ready;
    if (!state_.normalWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    if (!state_.hasSource) return Block(OperationGateBlock::NoSource);
    return Allow();
}

OperationGateDecision OperationGate::CanPrepareSourceRemoval() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (state_.deleteBusy) return Block(OperationGateBlock::DeleteBusy);
    if (state_.deletedUndoBusy) return Block(OperationGateBlock::DeletedUndoBusy);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.foregroundLoadBusy) return Block(OperationGateBlock::ForegroundLoad);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.folderRefreshBusy) return Block(OperationGateBlock::FolderRefresh);
    if (state_.recipeSaveBusy) return Block(OperationGateBlock::RecipeSaveBusy);
    if (state_.fileCommitBusy) return Block(OperationGateBlock::FileCommitBusy);
    return Allow();
}

OperationGateDecision OperationGate::CanEnterEdit() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (!state_.normalWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.compareMode || state_.compareVisualMode) return Block(OperationGateBlock::CompareMode);
    if (state_.sequenceActive || state_.sequenceWorkspace) return Block(OperationGateBlock::SequenceMode);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.sourceSavePending) return Block(OperationGateBlock::SourceSavePending);
    if (state_.structuredDocument) {
        if (!state_.structuredEditReady) return Block(OperationGateBlock::ImageNotEditable);
        return Allow();
    }
    if (!state_.currentImageReadyForEditing) return Block(OperationGateBlock::ImageNotEditable);
    return Allow();
}

OperationGateDecision OperationGate::CanStartExternalEdit() const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (!state_.normalWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    if (!state_.hasSource) return Block(OperationGateBlock::NoSource);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.foregroundLoadBusy) return Block(OperationGateBlock::ForegroundLoad);
    if (state_.folderRefreshBusy) return Block(OperationGateBlock::FolderRefresh);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.externalEditPrepareBusy) return Block(OperationGateBlock::ExternalEditPrepareBusy);
    if (state_.recipeSaveBusy) return Block(OperationGateBlock::RecipeSaveBusy);
    if (state_.fileCommitBusy) return Block(OperationGateBlock::FileCommitBusy);
    return Allow();
}

OperationGateDecision OperationGate::CanOpenImageOutputDialog(bool requireSettledBrowse) const noexcept {
    if (state_.shuttingDown) return Block(OperationGateBlock::ShuttingDown);
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (state_.closeDrainPending) return Block(OperationGateBlock::CloseDrainPending);
    if (state_.compareTransferLeaseActive) return Block(OperationGateBlock::CompareTransferLease);
    if (!state_.normalWorkspace && !state_.compareMode) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.editWorkspaceActive) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.splitWorkspace) return Block(OperationGateBlock::SplitWorkspace);
    if (state_.collageWorkspace) return Block(OperationGateBlock::CollageWorkspace);
    if (state_.compressionWorkspace) return Block(OperationGateBlock::CompressionWorkspace);
    if (state_.cropMode) return Block(OperationGateBlock::CropMode);
    if (state_.chromaMode) return Block(OperationGateBlock::ChromaMode);
    if (state_.redactMode) return Block(OperationGateBlock::RedactMode);
    if (state_.sequenceActive || state_.sequenceWorkspace) return Block(OperationGateBlock::SequenceMode);
    if (state_.psdQuickEditActive || state_.aiElementEditActive) return Block(OperationGateBlock::StructuredEditorActive);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (state_.clipboardPasteBusy) return Block(OperationGateBlock::ClipboardPasteBusy);
    if (state_.deleteBusy) return Block(OperationGateBlock::DeleteBusy);
    if (state_.deletedUndoBusy) return Block(OperationGateBlock::DeletedUndoBusy);
    if (state_.externalEditPrepareBusy) return Block(OperationGateBlock::ExternalEditPrepareBusy);
    if (state_.recipeSaveBusy) return Block(OperationGateBlock::RecipeSaveBusy);
    if (state_.fileCommitBusy) return Block(OperationGateBlock::FileCommitBusy);
    if (state_.editSaveBusy) return Block(OperationGateBlock::EditSaveBusy);
    if (state_.editExitVisualActive) return Block(OperationGateBlock::EditExitVisual);
    if (state_.editCommitBusy) return Block(OperationGateBlock::EditCommitBusy);
    if (requireSettledBrowse) {
        if (state_.folderRefreshBusy) return Block(OperationGateBlock::FolderRefresh);
        if (state_.normalWorkspace && state_.foregroundLoadBusy) return Block(OperationGateBlock::ForegroundLoad);
    }
    return Allow();
}

OperationGateDecision OperationGate::CanStartAutoImageExport() const noexcept {
    return CanOpenImageOutputDialog(true);
}

OperationGateDecision OperationGate::CanStartBatchConversion() const noexcept {
    return CanOpenImageOutputDialog(false);
}

OperationGateDecision OperationGate::CanPresentEditControls() const noexcept {
    if (!state_.windowEnabled) return Block(OperationGateBlock::WindowDisabled);
    if (!state_.normalWorkspace) return Block(OperationGateBlock::WorkspaceMode);
    if (state_.compressionBusy) return Block(OperationGateBlock::CompressionBusy);
    if (!state_.currentImageVisuallyEditable) return Block(OperationGateBlock::ImageNotEditable);
    return Allow();
}

} // namespace fasticc
