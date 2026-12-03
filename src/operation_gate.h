#pragma once

namespace fasticc {

enum class OperationGateBlock {
    None,
    ShuttingDown,
    WindowDisabled,
    CompareTransferLease,
    WorkspaceMode,
    CompareMode,
    SplitWorkspace,
    CollageWorkspace,
    CompressionWorkspace,
    CropMode,
    ChromaMode,
    RedactMode,
    SequenceMode,
    SequenceBuffering,
    StructuredEditorActive,
    FolderRefresh,
    CompressionBusy,
    ClipboardPasteBusy,
    ForegroundLoad,
    RecipeSaveBusy,
    FileCommitBusy,
    NativeRecycleUnavailable,
    SourceSavePending,
    EditSaveBusy,
    EditExitVisual,
    EditCommitBusy,
    EditorTransientAction,
    DeleteBusy,
    DeletedUndoBusy,
    ExternalEditPrepareBusy,
    CloseDrainPending,
    OcrSplitWorkspace,
    NoSource,
    NoImage,
    NoChanges,
    ImageNotEditable,
    AnimatedImage,
    StandaloneViewer
};

struct OperationGateDecision {
    bool allowed = false;
    OperationGateBlock block = OperationGateBlock::None;

    explicit operator bool() const noexcept { return allowed; }
};

struct OperationGateState {
    bool shuttingDown = false;
    bool windowEnabled = true;
    bool compareTransferLeaseActive = false;

    bool normalWorkspace = false;
    bool sequenceWorkspace = false;
    bool compareMode = false;
    bool compareVisualMode = false;
    bool splitWorkspace = false;
    bool collageWorkspace = false;
    bool compressionWorkspace = false;
    bool cropMode = false;
    bool chromaMode = false;
    bool redactMode = false;
    bool sequenceActive = false;
    bool sequenceBuffering = false;
    bool psdQuickEditActive = false;
    bool aiElementEditActive = false;
    bool standaloneViewer = false;

    bool folderRefreshBusy = false;
    bool compressionBusy = false;
    bool clipboardPasteBusy = false;
    bool foregroundLoadBusy = false;
    bool recipeSaveBusy = false;
    bool fileCommitBusy = false;
    bool sourceSavePending = false;
    bool editSaveBusy = false;
    bool editExitVisualActive = false;
    bool editCommitBusy = false;
    bool editorTransientAction = false;
    bool deleteBusy = false;
    bool deletedUndoBusy = false;
    bool externalEditPrepareBusy = false;
    bool closeDrainPending = false;
    bool ocrSplitWorkspace = false;

    bool hasSource = false;
    bool hasImage = false;
    bool dirty = false;
    bool currentImageReadyForEditing = false;
    bool currentImageVisuallyEditable = false;
    bool currentImageAnimated = false;
    bool structuredDocument = false;
    bool structuredEditReady = false;
    bool editWorkspaceActive = false;
    bool editWorkspaceHasOriginalPreview = false;
    bool editWorkspaceHasSourcePath = false;
};

// Pure policy object. ViewerApp is responsible only for taking one snapshot of
// current application state; every UI/keyboard/mouse entry point asks this same
// object whether the operation is legal.
class OperationGate {
public:
    explicit OperationGate(OperationGateState state) noexcept : state_(state) {}

    const OperationGateState& State() const noexcept { return state_; }

    // Standard Windows native recycle/restore is a production capability.
    // Callers must still validate the source version/identity at the execution
    // boundary and retain the existing confirmation and Undo/recovery paths;
    // this query only projects capability and is not a test or settings switch.
    static constexpr bool NativeRecycleAvailable() noexcept { return true; }
    static constexpr const wchar_t* NativeRecycleUnavailableReason() noexcept {
        return L"当前版本暂不支持回收原文件";
    }

    OperationGateDecision CanNavigate() const noexcept;
    OperationGateDecision CanMutateImage() const noexcept;
    OperationGateDecision CanCommit() const noexcept;
    OperationGateDecision CanReplaceSource() const noexcept;
    OperationGateDecision CanDelete() const noexcept;
    OperationGateDecision CanRemoveSplitSource() const noexcept;
    OperationGateDecision CanEnterEdit() const noexcept;
    OperationGateDecision CanStartExternalEdit() const noexcept;
    OperationGateDecision CanStartAutoImageExport() const noexcept;
    OperationGateDecision CanStartBatchConversion() const noexcept;
    OperationGateDecision CanPresentEditControls() const noexcept;

private:
    OperationGateDecision CanPrepareSourceRemoval() const noexcept;
    OperationGateDecision CanOpenImageOutputDialog(bool requireSettledBrowse) const noexcept;
    static OperationGateDecision Allow() noexcept { return {true, OperationGateBlock::None}; }
    static OperationGateDecision Block(OperationGateBlock reason) noexcept { return {false, reason}; }

    OperationGateState state_{};
};

} // namespace fasticc
