#include "test_hooks.h"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <commctrl.h>
#include <dwrite.h>
#include <dwrite_1.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include "../../../src/editor_shell_theme.h"
#include "../../../src/performance_metrics.h"
#include "psd_output_stage.h"
#include "../../../src/file_commit_transaction.h"
#include "../../../src/diagnostics.h"
#include "../../../src/ui/popup_toggle_guard.h"
#include "../../../src/ui/numeric_scrub_edit.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cstring>
#include <deque>
#include <cwctype>
#include <iterator>
#include <limits>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "psd_text_core.h"
#include "psd_layer_view_preferences.h"
#include "psd_preview_occlusion.h"
#include "text_rasterizer_win.h"
#include "thumbnail_encoder_win.h"
#include "image_replace_win.h"
#include "psd_quick_edit.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr int IDC_LAYER_LIST   = 1001;
constexpr int IDC_TEXT_EDIT    = 1002;
constexpr int IDC_FONT_COMBO   = 1003;
constexpr int IDC_FONT_STATUS  = 1004;
constexpr int IDC_SAVE_BUTTON  = 1005;
constexpr int IDC_PATH_LABEL   = 1006;
constexpr int IDC_INFO_LABEL   = 1007;
constexpr int IDC_LAYER_NAME_EDIT = 1008;
constexpr int IDC_FONT_ADOBE_BUTTON = 1009;
constexpr int IDC_FONT_GOOGLE_BUTTON = 1010;
constexpr int IDC_FONT_WEB_BUTTON = 1011;
constexpr int IDC_LAYER_FEATURE_STATUS = 1012;
constexpr int IDC_IMAGE_NAME_EDIT = 1102;
constexpr int IDC_IMAGE_PATH_EDIT = 1103;
constexpr int IDC_IMAGE_CHOOSE_BUTTON = 1104;
constexpr int IDC_IMAGE_FIT_COMBO = 1105;
constexpr int IDC_IMAGE_STATUS = 1106;
constexpr int IDC_IMAGE_PREVIEW = 1107;
constexpr int IDC_IMAGE_SCALE_TRACK = 1108;
constexpr int IDC_IMAGE_TRANSFORM_STATUS = 1109;
constexpr int IDC_IMAGE_RESET_BUTTON = 1110;
constexpr int IDC_IMAGE_EXPORT_BUTTON = 1111;
constexpr int IDC_IMAGE_PREVIEW_HINT = 1112;
constexpr int IDC_LAYER_SEARCH_EDIT = 1201;
constexpr int IDC_LAYER_VIEW_FILTER = 1212;
constexpr int IDC_LAYER_TARGET_MENU = 1213;
constexpr int IDC_LAYER_ALIAS_EDIT = 1214;
constexpr int IDC_REPLACE_EDIT = 1202;
constexpr int IDC_REPLACE_CURRENT_BUTTON = 1203;
constexpr int IDC_REPLACE_ALL_BUTTON = 1204;
constexpr int IDC_FONT_SEARCH_EDIT = 1205;
constexpr int IDC_SAVE_ORIGINAL_BUTTON = 1206;
constexpr int IDC_CLOSE_BUTTON = 1207;
constexpr int IDC_DIRTY_STATUS = 1208;
constexpr int IDC_FONT_SIZE_EDIT = 1209;
constexpr int IDC_FONT_SIZE_MINUS = 1210;
constexpr int IDC_FONT_SIZE_PLUS = 1211;
// Unified PSD Edit Workspace controls. These live inside the same Qiewer client
// surface; the workspace is a visual overlay, not a second top-level editor.
constexpr int IDC_TOOL_SELECT_MOVE = 1301;
constexpr int IDC_TOOL_TEXT = 1302;
constexpr int IDC_TOOL_IMAGE = 1303;
constexpr int IDC_TOOL_TRANSFORM = 1304;
constexpr int IDC_TOOL_BATCH = 1305;
constexpr int IDC_TEXT_CANCEL = 1310;
constexpr int IDC_TEXT_CONFIRM = 1311;
constexpr int IDC_UNDO = 1312;
constexpr int IDC_REDO = 1313;
constexpr int IDC_RENDER_TO_IMAGE = 1314;
constexpr int IDC_CONTAINER_ADJUST = 1315;
constexpr int IDC_CONTAINER_REMOVE = 1316;
constexpr int IDC_CONTAINER_RESTORE = 1317;
constexpr int IDC_CONTAINER_X = 1320;
constexpr int IDC_CONTAINER_Y = 1321;
constexpr int IDC_CONTAINER_W = 1322;
constexpr int IDC_CONTAINER_H = 1323;
constexpr int IDC_CONTAINER_ROTATION = 1324;
constexpr int IDC_CONTAINER_LOCK = 1325;
constexpr int IDC_TEXT_COLOR = 1330;
constexpr int IDC_TEXT_ALIGN = 1331;
constexpr int IDC_BATCH_LIST = 1340;
constexpr int IDC_BATCH_SEARCH = 1341;
constexpr int IDC_BATCH_FILTER = 1342;
constexpr int IDC_BATCH_NEW_CONTENT = 1343;
constexpr int IDC_BATCH_CHOOSE_IMAGE = 1344;
constexpr int IDC_BATCH_STAGE = 1345;
constexpr int IDC_BATCH_CANCEL = 1346;
constexpr int IDC_BATCH_CONFIRM = 1347;
constexpr int IDC_IMAGE_OFFSET_X = 1350;
constexpr int IDC_IMAGE_OFFSET_Y = 1351;
constexpr int IDC_IMAGE_ROTATION = 1352;
constexpr int IDC_CLIPPING_MOVE_INDEPENDENT = 1360;
constexpr int IDC_CLIPPING_MOVE_LINKED = 1361;
constexpr int IDC_CLIPPING_MOVE_CANCEL = 1362;
constexpr UINT_PTR IDT_IMAGE_PREVIEW_SETTLE_BASE = 0x40000000u;
constexpr UINT_PTR IDT_IMAGE_EXACT_PREVIEW_QUEUE = 2102;
constexpr UINT_PTR IDT_IMAGE_DRAG_FRAME = 2103;
constexpr UINT_PTR IDT_IMAGE_SCALE_FRAME = 2104;
constexpr UINT_PTR IDT_PSD_ASYNC_RECOVERY = 2105;
constexpr UINT_PTR IDT_PSD_FONT_CATALOG = 2106;
constexpr UINT IMAGE_PREVIEW_SETTLE_MS = 90;
constexpr UINT IMAGE_DRAG_FRAME_MS = 8; // high-rate pointer input paced to <= ~125Hz
constexpr UINT IMAGE_EXACT_PREVIEW_DEBOUNCE_MS = 140;
constexpr UINT WM_APP_IMAGE_PREVIEW_READY = WM_USER + 37;
constexpr UINT WM_APP_LAYER_THUMB_READY = WM_USER + 38;
constexpr UINT WM_APP_PSD_OPEN_READY = WM_USER + 39;
constexpr UINT WM_APP_PSD_PREVIEW_READY = WM_USER + 40;
constexpr uint32_t IMAGE_PREVIEW_MAX_EDGE = 1600;
constexpr uint32_t IMAGE_PREVIEW_MIN_EDGE = 640;
constexpr uint32_t IMAGE_INTERACTION_SOURCE_MAX_EDGE = 1024;

HWND g_hwnd = nullptr;
HWND g_parentHwnd = nullptr;
HINSTANCE g_instance = nullptr;
std::uint64_t g_sessionGeneration = 0;
bool g_forceClose = false;
HWND g_layerSearchEdit = nullptr;
HWND g_layerViewFilter = nullptr;
HWND g_layerTargetMenu = nullptr;
HWND g_layerAliasEdit = nullptr;
HWND g_replaceEdit = nullptr;
HWND g_replaceCurrentButton = nullptr;
HWND g_replaceAllButton = nullptr;
HWND g_fontSearchEdit = nullptr;
HWND g_fontSizeLabel = nullptr;
HWND g_fontSizeEdit = nullptr;
HWND g_fontSizeMinusButton = nullptr;
HWND g_fontSizePlusButton = nullptr;
HWND g_saveOriginalButton = nullptr;
HWND g_closeButton = nullptr;
HWND g_dirtyStatus = nullptr;
HWND g_layerList = nullptr;
HWND g_layerTooltip = nullptr;
std::wstring g_layerTooltipText;
HWND g_textEdit = nullptr;
HWND g_layerNameEdit = nullptr;
HWND g_fontCombo = nullptr;
HWND g_fontStatus = nullptr;
HWND g_fontAdobeButton = nullptr;
HWND g_fontGoogleButton = nullptr;
HWND g_fontWebButton = nullptr;
HWND g_layerFeatureStatus = nullptr;
HWND g_pathLabel = nullptr;
HWND g_infoLabel = nullptr;
HWND g_saveButton = nullptr;
HWND g_textNameLabel = nullptr;
HWND g_textContentLabel = nullptr;
HWND g_textFontLabel = nullptr;
HWND g_imageNameLabel = nullptr;
HWND g_imageNameEdit = nullptr;
HWND g_imageReplaceLabel = nullptr;
HWND g_imagePathEdit = nullptr;
HWND g_imageChooseButton = nullptr;
HWND g_imageFitLabel = nullptr;
HWND g_imageFitCombo = nullptr;
HWND g_imageStatus = nullptr;
HWND g_imagePreview = nullptr;
bool g_imagePreviewZOrderInitialized = false;
HWND g_imageScaleTrack = nullptr;
HWND g_imageTransformStatus = nullptr;
HWND g_imageResetButton = nullptr;
HWND g_imageExportButton = nullptr;
HWND g_imageOffsetXEdit = nullptr;
HWND g_imageOffsetYEdit = nullptr;
HWND g_imageRotationEdit = nullptr;
HWND g_imageOffsetXLabel = nullptr;
HWND g_imageOffsetYLabel = nullptr;
HWND g_imageRotationLabel = nullptr;
HWND g_containerXLabel = nullptr;
HWND g_containerYLabel = nullptr;
HWND g_containerWLabel = nullptr;
HWND g_containerHLabel = nullptr;
HWND g_containerRotationLabel = nullptr;
HWND g_layerAliasLabel = nullptr;
HWND g_imagePreviewHint = nullptr;
HFONT g_uiFont = nullptr;
RECT g_hostImageRect{};
bool g_hostImageRectValid = false;
ULONGLONG g_entryAnimationStartedAt = 0u;
bool g_animateEntry = true;
constexpr UINT_PTR IDT_EDITOR_ENTRY_ANIMATION = 2191;
bool g_closing = false;
bool g_closeAnimate = true;
bool g_exitAnimationActive = false;
RECT g_exitAnimationStartRect{};
ULONGLONG g_exitAnimationStartedAt = 0u;
constexpr UINT_PTR IDT_EDITOR_EXIT_ANIMATION = 2192;
HWND g_hoveredOwnerDrawButton = nullptr;
constexpr UINT_PTR kOwnerDrawButtonHoverSubclassId = 2;
qiewer::editorshell::InspectorSplit g_inspectorSplit{};
int g_historyHeight = qiewer::editorshell::kHistoryHeight;
int g_historyScroll = 0;
bool g_historyCollapsed = false;
bool g_historyDividerDragging = false;
std::vector<uint8_t> g_hostEntryPreviewBgra;
std::uint32_t g_hostEntryPreviewWidth = 0;
std::uint32_t g_hostEntryPreviewHeight = 0;
std::wstring g_psdWorkspaceReadyInfoText;

void ClearHostEntryPreview() {
    std::vector<uint8_t>().swap(g_hostEntryPreviewBgra);
    g_hostEntryPreviewWidth = 0;
    g_hostEntryPreviewHeight = 0;
}
// The host Viewer rectangle is only an entry-transition hint. Once a PSD
// document has produced its own composite, PSD viewport geometry must be
// derived from the document + editor client, never from the Viewer zoom/pan.
bool g_psdDocumentViewportReady = false;
enum class PsdWorkspaceReadiness : uint8_t {
    Parsing,
    ModelReady,
    PreviewPending,
    PreviewReady,
    PreviewDegraded,
    Failed,
    Closing,
};
PsdWorkspaceReadiness g_psdReadiness = PsdWorkspaceReadiness::Parsing;
// When requested by the host, the child remains hidden until the structured
// document and first bounded editor preview are both ready. This prevents the
// user from ever seeing a partially assembled PSD workspace.
bool g_deferShowUntilReady = false;

bool g_readyNotified = false;
bool g_readyNotificationPending = false;
bool g_readyNotificationSuccess = true;
// Set only while the controlled save sequence is running on the UI thread.
// It provides a deterministic capture seam for save/close dialogs without
// changing normal interactive behavior or bypassing the save transaction.
bool g_controlledSaveSequenceActive = false;
bool g_controlledSaveCtrl = false;
bool g_controlledSaveShift = false;

// Floating-panel workspace chrome.
HWND g_toolSelectMoveButton = nullptr;
HWND g_toolTextButton = nullptr;
HWND g_toolImageButton = nullptr;
HWND g_toolTransformButton = nullptr;
HWND g_toolBatchButton = nullptr;
HWND g_textCancelButton = nullptr;
HWND g_textConfirmButton = nullptr;
HWND g_undoButton = nullptr;
HWND g_redoButton = nullptr;
HWND g_renderToImageButton = nullptr;
HWND g_containerAdjustButton = nullptr;
HWND g_containerRemoveButton = nullptr;
HWND g_containerRestoreButton = nullptr;
HWND g_containerXEdit = nullptr;
HWND g_containerYEdit = nullptr;
HWND g_containerWEdit = nullptr;
HWND g_containerHEdit = nullptr;
HWND g_containerRotationEdit = nullptr;
HWND g_containerLockButton = nullptr;
HWND g_clippingIndependentButton = nullptr;
HWND g_clippingLinkedButton = nullptr;
HWND g_clippingCancelButton = nullptr;
HWND g_textColorButton = nullptr;
HWND g_textAlignCombo = nullptr;
HWND g_batchList = nullptr;
HWND g_batchSearchEdit = nullptr;
HWND g_batchFilterCombo = nullptr;
HWND g_batchNewContentEdit = nullptr;
HWND g_batchChooseImageButton = nullptr;
HWND g_batchStageButton = nullptr;
HWND g_batchCancelButton = nullptr;
HWND g_batchConfirmButton = nullptr;
HIMAGELIST g_batchRowImageList = nullptr;

RECT g_leftPanelRect{};
RECT g_topPanelRect{};
RECT g_rightPanelRect{};
RECT g_rightLayersRect{};
RECT g_rightPropertiesRect{};
RECT g_canvasRect{};
HWND g_propertyScrollBar = nullptr;
HWND g_moreCommandsButton = nullptr;
fasticc::PopupButtonToggleGuard g_popupToggleGuard{};
int g_propertyScroll = 0;
int g_propertyScrollMaximum = 0;
constexpr int IDC_PROPERTY_SCROLL = 1490;
constexpr int IDC_MORE_COMMANDS = 1491;
RECT g_bottomPanelRect{};
RECT g_batchPanelRect{};
HBRUSH g_panelBrush = nullptr;
HBRUSH g_editBrush = nullptr;
HWND g_leftPanelBg = nullptr;
HWND g_topPanelBg = nullptr;
HWND g_rightPanelBg = nullptr;
HWND g_bottomPanelBg = nullptr;
HWND g_batchPanelBg = nullptr;

// PSD workspace tool selection follows the normal Qiewer pattern: left chooses
// the operation, top controls its parameters, bottom owns the whole session.
enum class PsdWorkspaceTool : uint8_t {
    SelectMove = 0,
    Text = 1,
    ImageReplace = 2,
    Transform = 3,
    Batch = 4,
};
PsdWorkspaceTool g_workspaceTool = PsdWorkspaceTool::SelectMove;
// Session-only clipping move policy. Independent coordinates are the default;
// linked movement is an explicit opt-in for each session. This is presentation
// intent, not a second document or history owner.
enum class PsdClippingMoveMode : uint8_t {
    Independent = 0,
    Linked = 1,
};
PsdClippingMoveMode g_clippingMoveMode = PsdClippingMoveMode::Independent;
// Canvas view zoom is presentation only. It never enters g_doc, history, dirty,
// preview snapshots or PSD save. 1.0 means the Fit-to-canvas presentation.
double g_canvasZoom = 1.0;

struct PsdHistoryNode {
    std::shared_ptr<class ITextDocument> document;
    std::uint64_t revision = 0;
    std::wstring label;
};
std::vector<PsdHistoryNode> g_undoHistory;
std::vector<PsdHistoryNode> g_redoHistory;
std::uint64_t g_currentRevision = 0;
std::uint64_t g_savedRevision = 0;
// Session-owned node identity allocator. Undo/Redo move the cursor but never
// rewind this allocator, including across a new branch after a saved node.
std::uint64_t g_revisionSequence = 0;
// Monotonic identity for the document currently occupying this workspace.
// Revisions restart at zero for every newly opened PSD, so revision alone is not
// sufficient to reject thumbnail work started for the previous document.
std::uint64_t g_documentGeneration = 1;
std::shared_ptr<class ITextDocument> g_pendingTextBaseline;
bool g_textEditPending = false;
std::shared_ptr<class ITextDocument> g_imageInteractionBaseline;
int g_imageInteractionLayer = -1;
std::shared_ptr<class ITextDocument> g_imageNameBaseline;
struct LayerThumbBitmap { uint32_t width=0, height=0; std::vector<uint8_t> bgra; };
struct TextMoveProxyBitmap {
    uint32_t width = 0, height = 0, glyphWidth = 0, glyphHeight = 0;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    std::vector<uint8_t> backgroundBgra, glyphBgra;
};
// Presentation-only cache, owned by the existing native session. Neither
// the document snapshots nor the history include this worker result.
std::shared_ptr<TextMoveProxyBitmap> g_textMoveProxy;
uint64_t g_textMoveProxyDocument = 0;
int g_textMoveProxyLayer = -1;
bool g_textMoveProxyLive = false;
bool TextMoveProxyCurrent(size_t index) noexcept {
    return g_textMoveProxyDocument == g_documentGeneration &&
        g_textMoveProxyLayer >= 0 && static_cast<size_t>(g_textMoveProxyLayer) == index;
}

struct LayerThumbReady {
    uint64_t key = 0;
    uint64_t sessionGeneration = 0;
    uint64_t documentGeneration = 0;
    uint64_t revision = 0;
    size_t sourceIndex = 0;
    bool interactionSourceOnly = false;
    bool textMoveProxyOnly = false;
    std::shared_ptr<TextMoveProxyBitmap> textMoveProxy;
    std::shared_ptr<LayerThumbBitmap> bitmap;
    std::shared_ptr<DecodedReplacementImage> interactionSource;
};
std::mutex g_layerThumbMutex;
std::unordered_map<uint64_t, std::shared_ptr<LayerThumbBitmap>> g_layerThumbCache;
std::unordered_set<uint64_t> g_layerThumbPending;


bool g_historyRestoreInProgress = false;
size_t g_pendingTextLayerIndex = 0;


std::wstring g_openPath;
fasticc::FileIdentityRecord g_openIdentity{};
struct PsdFileVersion {
    bool valid = false;
    DWORD volumeSerial = 0u;
    std::uint64_t fileId = 0u;
    std::uint64_t bytes = 0u;
    FILETIME lastWrite{};
    LONGLONG changeTime = 0;
};
fasticc::FileIdentityRecord PsdVersionAsFileIdentity(const PsdFileVersion& version) {
    fasticc::FileIdentityRecord identity{};
    identity.valid = version.valid;
    identity.hasStableFileId = version.valid;
    identity.hasChangeTime = version.valid;
    identity.volumeSerialNumber = version.volumeSerial;
    identity.fileIndex = version.fileId;
    identity.fileSize = version.bytes;
    identity.lastWrite = version.lastWrite;
    identity.changeTime = version.changeTime;
    return identity;
}

PsdFileVersion PsdVersionFromCommittedIdentity(const fasticc::FileIdentityRecord& identity) {
    PsdFileVersion version{};
    version.valid = identity.valid && identity.hasStableFileId && identity.hasChangeTime;
    version.volumeSerial = identity.volumeSerialNumber;
    version.fileId = identity.fileIndex;
    version.bytes = identity.fileSize;
    version.lastWrite = identity.lastWrite;
    version.changeTime = identity.changeTime;
    return version;
}

bool ReadPsdFileVersion(const std::wstring& path, PsdFileVersion& out) {
    out = {};
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
    const bool ok = GetFileInformationByHandle(file, &info) != FALSE &&
        GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic)) != FALSE;
    CloseHandle(file);
    if (!ok || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    out.valid = true;
    out.volumeSerial = info.dwVolumeSerialNumber;
    out.fileId = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32u) | info.nFileIndexLow;
    out.bytes = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32u) | info.nFileSizeLow;
    out.lastWrite = info.ftLastWriteTime;
    out.changeTime = basic.ChangeTime.QuadPart;
    return out.fileId != 0u;
}
bool SamePsdFileVersion(const PsdFileVersion& a, const PsdFileVersion& b) {
    return a.valid && b.valid && a.volumeSerial == b.volumeSerial &&
        a.fileId == b.fileId && a.bytes == b.bytes &&
        CompareFileTime(&a.lastWrite, &b.lastWrite) == 0 &&
        a.changeTime == b.changeTime;
}
bool PsdSourceStillAtVersion(const std::wstring& path, const PsdFileVersion& expected) {
    PsdFileVersion current{};
    return ReadPsdFileVersion(path, current) && SamePsdFileVersion(expected, current);
}

PsdFileVersion g_openVersion{};
int g_selectedLayer = -1;
int g_selectedImageLayer = -1;
int g_editorMode = 0; // 0 text editor, 1 image editor, 2 read-only PSD layer
bool g_loadingUi = false;
std::wstring g_fontSearchName;
std::vector<std::wstring> g_recentFontPs;
std::shared_ptr<const psdtext::RgbRaster> g_imageNativeBasePreview;
psdtext::RgbRaster g_imageBasePreview;
psdtext::RgbRaster g_imageCompositedPreview;
std::vector<uint8_t> g_imagePreviewBgra;
bool g_previewDragging = false;
POINT g_previewDragLast{};
POINT g_previewDragLatest{};
bool g_previewDragFramePending = false;
bool g_previewDragFrameTimerArmed = false;
int g_previewScaleLatestPos = 100;
bool g_previewScaleFramePending = false;
bool g_previewScaleFrameTimerArmed = false;
UINT_PTR g_imagePreviewSettleTimerId = 0;
std::uint32_t g_imagePreviewSettleTimerSerial = 0;
std::wstring g_imagePreviewSourceNote;
std::wstring g_imageStackApproxNote;

// GPU interaction preview. The Photoshop merged composite + exact CPU delta
// renderer remains the settled visual truth. During drag/zoom we build one
// selected-layer-neutral backdrop on the CPU, then let Direct2D scale/translate
// the decoded replacement on the GPU until the interaction settles.
ComPtr<ID2D1Factory> g_previewD2dFactory;
ComPtr<ID2D1HwndRenderTarget> g_previewD2dTarget;
ComPtr<ID2D1DeviceContext> g_previewD2dContext;
ComPtr<ID2D1SolidColorBrush> g_previewChromeFillBrush;
ComPtr<ID2D1SolidColorBrush> g_previewChromeBorderBrush;
ComPtr<ID2D1SolidColorBrush> g_previewHistoryTextBrush;
ComPtr<ID2D1SolidColorBrush> g_previewHistoryEdgeBrush;
ComPtr<ID2D1SolidColorBrush> g_previewHistorySelectedBrush;
ComPtr<IDWriteTextFormat> g_previewHistoryTextFormat;
ComPtr<ID2D1Bitmap> g_previewD2dExactBitmap;
ComPtr<ID2D1Bitmap> g_previewD2dBackdropBitmap;
ComPtr<ID2D1Bitmap> g_previewD2dSourceBitmap;
ComPtr<ID2D1Bitmap> g_textMoveBackgroundBitmap;
ComPtr<ID2D1Bitmap> g_textMoveGlyphBitmap;
ComPtr<ID2D1SolidColorBrush> g_previewD2dOutlineBrush;
const DecodedReplacementImage* g_previewD2dSourceIdentity = nullptr;
bool g_previewD2dHardware = false;
bool g_previewExactBitmapDirty = true;
bool g_previewBackdropBitmapDirty = true;
bool g_previewSourceBitmapDirty = true;
bool g_previewFastInteraction = false;
bool g_previewGpuLive = false;
const DecodedReplacementImage* g_previewFastBackdropSourceIdentity = nullptr;
int g_previewFastBackdropLayer = -1;
psdtext::RgbRaster g_imageFastBackdropPreview;
std::vector<uint8_t> g_imageFastBackdropBgra;
std::vector<size_t> g_previewFastSuppressedLayers;
std::vector<qiewer::psdedit::PreviewLayerBounds> g_previewFastOccluderBounds;
ULONGLONG g_previewTransformUiTick = 0;

void SetFontSearchButtonsEnabled(bool enabled);

struct InstalledFont {
    std::wstring postscript;
    std::wstring display;
    std::wstring family;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
    DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL;
    std::vector<std::wstring> aliases;
};

std::vector<InstalledFont> g_fonts;
std::future<std::vector<InstalledFont>> g_fontCatalogTask;
bool g_fontCatalogReady = false;
bool g_fontCatalogFailed = false;
// Exact PostScript-name lookup is kept for combo selection.
std::unordered_map<std::wstring, size_t> g_fontIndexLower;
// Detection uses all known DirectWrite names plus a punctuation-insensitive key.
std::unordered_map<std::wstring, size_t> g_fontAliasIndexLower;
std::unordered_map<std::wstring, size_t> g_fontAliasIndexNormalized;
std::unordered_map<size_t, ComPtr<IDWriteFontFace>> g_fontFaceCache;
std::unordered_map<size_t, uint32_t> g_fontCjkCountCache;

std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(towlower(c));
    });
    return s;
}

std::wstring NormalizeFontKey(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (iswalnum(c)) out.push_back(static_cast<wchar_t>(towlower(c)));
    }
    return out;
}

std::string WideToUtf8(const std::wstring& s);

std::wstring HumanizePostScriptName(const std::wstring& ps) {
    if (ps.empty()) return {};
    std::wstring out;
    out.reserve(ps.size() + 8);
    wchar_t prev = 0;
    for (wchar_t c : ps) {
        if (c == L'-' || c == L'_') {
            if (!out.empty() && out.back() != L' ') out.push_back(L' ');
            prev = c;
            continue;
        }
        const bool camelBoundary =
            prev && iswlower(prev) && iswupper(c) && !out.empty() && out.back() != L' ';
        if (camelBoundary) out.push_back(L' ');
        out.push_back(c);
        prev = c;
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

std::string UrlEncodeUtf8(const std::wstring& text) {
    const std::string u8 = WideToUtf8(text);
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(u8.size() * 3);
    for (unsigned char c : u8) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0x0f]);
            out.push_back(hex[c & 0x0f]);
        }
    }
    return out;
}

void OpenUrl(const std::wstring& url) {
    ShellExecuteW(g_hwnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                                nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) {
        n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0) return {};
        std::wstring out(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
        return out;
    }
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                        static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring GetWindowTextString(HWND hwnd) {
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring s(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, s.data(), len + 1);
    s.resize(static_cast<size_t>(len));
    return s;
}

std::wstring PsdTextToEditControl(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size() + 16);
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (c == L'\r') {
            out += L"\r\n";
            if (i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        } else if (c == L'\n') {
            out += L"\r\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::wstring EditControlToPsdText(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (c == L'\r') {
            out.push_back(L'\r');
            if (i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        } else if (c == L'\n') {
            out.push_back(L'\r');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

void SetUiFont(HWND hwnd) {
    if (hwnd && g_uiFont) SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), TRUE);
}

std::wstring GetLocalizedString(IDWriteLocalizedStrings* strings) {
    if (!strings || strings->GetCount() == 0) return {};
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);

    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(strings->FindLocaleName(locale, &index, &exists)) || !exists) {
        if (FAILED(strings->FindLocaleName(L"en-us", &index, &exists)) || !exists) {
            index = 0;
        }
    }
    UINT32 length = 0;
    if (FAILED(strings->GetStringLength(index, &length))) return {};
    std::wstring result(static_cast<size_t>(length) + 1, L'\0');
    if (FAILED(strings->GetString(index, result.data(), length + 1))) return {};
    result.resize(length);
    return result;
}

std::wstring FontInfoString(IDWriteFont* font, DWRITE_INFORMATIONAL_STRING_ID id) {
    BOOL exists = FALSE;
    ComPtr<IDWriteLocalizedStrings> strings;
    if (!font || FAILED(font->GetInformationalStrings(id, &strings, &exists)) || !exists) return {};
    return GetLocalizedString(strings.Get());
}

std::vector<std::wstring> GetAllLocalizedStrings(IDWriteLocalizedStrings* strings) {
    std::vector<std::wstring> out;
    if (!strings) return out;
    const UINT32 count = strings->GetCount();
    out.reserve(count);
    for (UINT32 i = 0; i < count; ++i) {
        UINT32 length = 0;
        if (FAILED(strings->GetStringLength(i, &length))) continue;
        std::wstring value(static_cast<size_t>(length) + 1, L'\0');
        if (FAILED(strings->GetString(i, value.data(), length + 1))) continue;
        value.resize(length);
        if (!value.empty()) out.push_back(std::move(value));
    }
    return out;
}

std::vector<std::wstring> FontInfoStrings(IDWriteFont* font, DWRITE_INFORMATIONAL_STRING_ID id) {
    BOOL exists = FALSE;
    ComPtr<IDWriteLocalizedStrings> strings;
    if (!font || FAILED(font->GetInformationalStrings(id, &strings, &exists)) || !exists) return {};
    return GetAllLocalizedStrings(strings.Get());
}

void AddUniqueAlias(std::vector<std::wstring>& aliases, const std::wstring& value) {
    if (value.empty()) return;
    for (const auto& existing : aliases) {
        if (_wcsicmp(existing.c_str(), value.c_str()) == 0) return;
    }
    aliases.push_back(value);
}

void RebuildFontLookupIndexes() {
    g_fontIndexLower.clear();
    g_fontAliasIndexLower.clear();
    g_fontAliasIndexNormalized.clear();

    for (size_t i = 0; i < g_fonts.size(); ++i) {
        const auto& f = g_fonts[i];
        if (!f.postscript.empty()) g_fontIndexLower.emplace(Lower(f.postscript), i);

        auto add = [&](const std::wstring& alias) {
            if (alias.empty()) return;
            g_fontAliasIndexLower.emplace(Lower(alias), i);
            const auto normalized = NormalizeFontKey(alias);
            if (!normalized.empty()) g_fontAliasIndexNormalized.emplace(normalized, i);
        };

        add(f.postscript);
        add(f.display);
        for (const auto& alias : f.aliases) add(alias);
    }
}

std::vector<InstalledFont> EnumerateInstalledFonts() {
    std::vector<InstalledFont> fonts;
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ApartmentScope {
        HRESULT result;
        ~ApartmentScope() { if (SUCCEEDED(result)) CoUninitialize(); }
    } scope{apartment};
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        throw std::runtime_error("Font catalog COM initialization failed.");

    ComPtr<IDWriteFactory> factory;
    HRESULT hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
    if (FAILED(hr)) throw std::runtime_error("DWriteCreateFactory failed.");

    ComPtr<IDWriteFontCollection> collection;
    hr = factory->GetSystemFontCollection(&collection, FALSE);
    if (FAILED(hr)) throw std::runtime_error("GetSystemFontCollection failed.");

    const UINT32 familyCount = collection->GetFontFamilyCount();
    for (UINT32 fi = 0; fi < familyCount; ++fi) {
        ComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(fi, &family))) continue;

        ComPtr<IDWriteLocalizedStrings> familyNames;
        std::wstring familyDisplay;
        std::vector<std::wstring> allFamilyNames;
        if (SUCCEEDED(family->GetFamilyNames(&familyNames))) {
            familyDisplay = GetLocalizedString(familyNames.Get());
            allFamilyNames = GetAllLocalizedStrings(familyNames.Get());
        }

        const UINT32 fontCount = family->GetFontCount();
        for (UINT32 j = 0; j < fontCount; ++j) {
            ComPtr<IDWriteFont> font;
            if (FAILED(family->GetFont(j, &font))) continue;

            std::wstring ps = FontInfoString(font.Get(), DWRITE_INFORMATIONAL_STRING_POSTSCRIPT_NAME);
            if (ps.empty()) continue; // Required when writing a replacement font back to PSD.

            std::wstring full = FontInfoString(font.Get(), DWRITE_INFORMATIONAL_STRING_FULL_NAME);
            if (full.empty()) full = familyDisplay;
            if (full.empty()) full = ps;

            InstalledFont entry;
            entry.postscript = ps;
            entry.display = full;
            entry.family = !familyDisplay.empty() ? familyDisplay : full;
            entry.weight = font->GetWeight();
            entry.style = font->GetStyle();
            entry.stretch = font->GetStretch();
            AddUniqueAlias(entry.aliases, ps);
            AddUniqueAlias(entry.aliases, full);
            AddUniqueAlias(entry.aliases, familyDisplay);
            for (const auto& name : allFamilyNames) AddUniqueAlias(entry.aliases, name);

            auto winFamilies = FontInfoStrings(font.Get(), DWRITE_INFORMATIONAL_STRING_WIN32_FAMILY_NAMES);
            auto winSubfamilies = FontInfoStrings(font.Get(), DWRITE_INFORMATIONAL_STRING_WIN32_SUBFAMILY_NAMES);
            auto typoFamilies = FontInfoStrings(font.Get(), DWRITE_INFORMATIONAL_STRING_TYPOGRAPHIC_FAMILY_NAMES);
            auto typoSubfamilies = FontInfoStrings(font.Get(), DWRITE_INFORMATIONAL_STRING_TYPOGRAPHIC_SUBFAMILY_NAMES);

            for (const auto& name : winFamilies) AddUniqueAlias(entry.aliases, name);
            for (const auto& name : winSubfamilies) AddUniqueAlias(entry.aliases, name);
            for (const auto& name : typoFamilies) AddUniqueAlias(entry.aliases, name);
            for (const auto& name : typoSubfamilies) AddUniqueAlias(entry.aliases, name);

            // PSD stores PostScript-ish names such as NotoSansSC-Medium while
            // Windows may expose "Noto Sans SC" + "Medium". Add the combinations.
            std::vector<std::wstring> familyCandidates = allFamilyNames;
            familyCandidates.insert(familyCandidates.end(), winFamilies.begin(), winFamilies.end());
            familyCandidates.insert(familyCandidates.end(), typoFamilies.begin(), typoFamilies.end());
            std::vector<std::wstring> subCandidates = winSubfamilies;
            subCandidates.insert(subCandidates.end(), typoSubfamilies.begin(), typoSubfamilies.end());
            for (const auto& fam : familyCandidates) {
                for (const auto& sub : subCandidates) {
                    if (!fam.empty() && !sub.empty()) AddUniqueAlias(entry.aliases, fam + L" " + sub);
                }
            }

            // Deduplicate on PostScript name. Keep the first DirectWrite face.
            bool duplicate = false;
            for (const auto& existing : fonts) {
                if (_wcsicmp(existing.postscript.c_str(), entry.postscript.c_str()) == 0) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) fonts.push_back(std::move(entry));
        }
    }

    std::sort(fonts.begin(), fonts.end(), [](const InstalledFont& a, const InstalledFont& b) {
        return _wcsicmp(a.display.c_str(), b.display.c_str()) < 0;
    });
    return fonts;
}

// A single process-lifetime task prepares data only. It captures no HWND or
// document and never mutates the UI-owned font tables. The table is published
// once, before any visual text operation can reach the preview worker.
void StartFontCatalogLoad(HWND hwnd) {
    if (g_fontCatalogReady) return;
    if (!g_fontCatalogTask.valid() && !g_fontCatalogFailed) {
        try {
            g_fontCatalogTask = std::async(std::launch::async, [] {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                return EnumerateInstalledFonts();
            });
        } catch (...) { g_fontCatalogFailed = true; }
    }
    if (g_fontCatalogTask.valid() && hwnd && !SetTimer(hwnd, IDT_PSD_FONT_CATALOG, 100, nullptr))
        g_fontCatalogFailed = true;
}

bool PollFontCatalog() {
    if (!g_fontCatalogTask.valid() ||
        g_fontCatalogTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return false;
    try {
        auto fonts = g_fontCatalogTask.get();
        if (fonts.empty()) throw std::runtime_error("Empty font catalog.");
        g_fonts = std::move(fonts);
        RebuildFontLookupIndexes();
        g_fontCatalogReady = true;
        g_fontCatalogFailed = false;
    } catch (...) {
        g_fonts.clear();
        g_fontIndexLower.clear();
        g_fontAliasIndexLower.clear();
        g_fontAliasIndexNormalized.clear();
        g_fontCatalogFailed = true;
    }
    return true;
}

std::optional<std::wstring> FindInstalledPostScript(const std::wstring& maybeDisplayOrPs) {
    if (maybeDisplayOrPs.empty()) return std::nullopt;

    auto exactPs = g_fontIndexLower.find(Lower(maybeDisplayOrPs));
    if (exactPs != g_fontIndexLower.end()) return g_fonts[exactPs->second].postscript;

    auto alias = g_fontAliasIndexLower.find(Lower(maybeDisplayOrPs));
    if (alias != g_fontAliasIndexLower.end()) return g_fonts[alias->second].postscript;

    const auto normalized = NormalizeFontKey(maybeDisplayOrPs);
    auto normalizedIt = g_fontAliasIndexNormalized.find(normalized);
    if (normalizedIt != g_fontAliasIndexNormalized.end()) {
        return g_fonts[normalizedIt->second].postscript;
    }
    return std::nullopt;
}

bool IsFontInstalled(const std::wstring& postscriptOrAlias) {
    return FindInstalledPostScript(postscriptOrAlias).has_value();
}

bool IsSameInstalledFontIdentity(const std::wstring& originalName, const std::wstring& chosenPostScript) {
    if (_wcsicmp(originalName.c_str(), chosenPostScript.c_str()) == 0) return true;

    auto originalResolved = FindInstalledPostScript(originalName);
    auto chosenResolved = FindInstalledPostScript(chosenPostScript);
    if (!originalResolved || !chosenResolved) return false;

    return _wcsicmp(originalResolved->c_str(), chosenResolved->c_str()) == 0;
}


std::optional<size_t> FindInstalledFontIndex(const std::wstring& postscriptOrAlias) {
    if (postscriptOrAlias.empty()) return std::nullopt;
    if (auto it = g_fontIndexLower.find(Lower(postscriptOrAlias)); it != g_fontIndexLower.end()) return it->second;
    if (auto it = g_fontAliasIndexLower.find(Lower(postscriptOrAlias)); it != g_fontAliasIndexLower.end()) return it->second;
    const auto normalized = NormalizeFontKey(postscriptOrAlias);
    if (auto it = g_fontAliasIndexNormalized.find(normalized); it != g_fontAliasIndexNormalized.end()) return it->second;
    return std::nullopt;
}

struct GlyphCoverage {
    bool faceAvailable = false;
    uint32_t cjkUnifiedIdeographCount = 0; // cmap coverage inside U+4E00..U+9FFF
    std::vector<uint32_t> missingCodepoints;
};

std::vector<uint32_t> WideToCodepoints(const std::wstring& text) {
    std::vector<uint32_t> cps;
    cps.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t cp = static_cast<uint16_t>(text[i]);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < text.size()) {
            const uint32_t lo = static_cast<uint16_t>(text[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                ++i;
            }
        }
        cps.push_back(cp);
    }
    return cps;
}

std::wstring CodepointToWide(uint32_t cp) {
    if (cp <= 0xFFFFu) return std::wstring(1, static_cast<wchar_t>(cp));
    cp -= 0x10000u;
    std::wstring out;
    out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
    out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
    return out;
}

GlyphCoverage AnalyzeGlyphCoverage(size_t fontIndex, const std::wstring& text) {
    GlyphCoverage result;
    if (fontIndex >= g_fonts.size()) return result;
    const auto& info = g_fonts[fontIndex];

    ComPtr<IDWriteFontFace> face;
    if (auto cached = g_fontFaceCache.find(fontIndex); cached != g_fontFaceCache.end()) {
        face = cached->second;
    } else {
        ComPtr<IDWriteFactory> factory;
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) {
            return result;
        }
        ComPtr<IDWriteFontCollection> collection;
        if (FAILED(factory->GetSystemFontCollection(&collection, FALSE))) return result;

        UINT32 familyIndex = 0;
        BOOL exists = FALSE;
        if (FAILED(collection->FindFamilyName(info.family.c_str(), &familyIndex, &exists)) || !exists) {
            return result;
        }
        ComPtr<IDWriteFontFamily> family;
        if (FAILED(collection->GetFontFamily(familyIndex, &family))) return result;
        ComPtr<IDWriteFont> font;
        if (FAILED(family->GetFirstMatchingFont(info.weight, info.stretch, info.style, &font))) return result;
        if (FAILED(font->CreateFontFace(&face))) return result;
        g_fontFaceCache.emplace(fontIndex, face);
    }
    result.faceAvailable = true;

    const auto cps = WideToCodepoints(text);
    if (!cps.empty()) {
        std::vector<UINT16> glyphs(cps.size(), 0);
        if (SUCCEEDED(face->GetGlyphIndices(cps.data(), static_cast<UINT32>(cps.size()), glyphs.data()))) {
            std::unordered_set<uint32_t> seen;
            for (size_t i = 0; i < cps.size(); ++i) {
                const uint32_t cp = cps[i];
                // Ignore control/newline characters; DirectWrite legitimately maps
                // them to glyph 0 because they are layout controls, not missing glyphs.
                if (cp == '\r' || cp == '\n' || cp == '\t' || cp == 0x03) continue;
                if (glyphs[i] == 0 && seen.insert(cp).second) {
                    result.missingCodepoints.push_back(cp);
                }
            }
        }
    }

    // Independently inspect the font's cmap for Chinese/CJK capability even
    // when the current text is pure ASCII. This is different from checking only
    // the currently typed characters.
    if (auto cached = g_fontCjkCountCache.find(fontIndex); cached != g_fontCjkCountCache.end()) {
        result.cjkUnifiedIdeographCount = cached->second;
    } else {
        ComPtr<IDWriteFontFace1> face1;
        if (SUCCEEDED(face.As(&face1))) {
            UINT32 rangeCount = 0;
            face1->GetUnicodeRanges(0, nullptr, &rangeCount);
            if (rangeCount > 0 && rangeCount < 65536) {
                std::vector<DWRITE_UNICODE_RANGE> ranges(rangeCount);
                if (SUCCEEDED(face1->GetUnicodeRanges(rangeCount, ranges.data(), &rangeCount))) {
                    uint64_t covered = 0;
                    for (const auto& r : ranges) {
                        const uint32_t first = std::max<uint32_t>(r.first, 0x4E00u);
                        const uint32_t last = std::min<uint32_t>(r.last, 0x9FFFu);
                        if (first <= last) covered += static_cast<uint64_t>(last) - first + 1u;
                    }
                    result.cjkUnifiedIdeographCount =
                        static_cast<uint32_t>(std::min<uint64_t>(covered, 0x5200u));
                }
            }
        }
        g_fontCjkCountCache.emplace(fontIndex, result.cjkUnifiedIdeographCount);
    }
    return result;
}

std::wstring MissingGlyphPreview(const std::vector<uint32_t>& cps) {
    std::wstring out;
    const size_t limit = std::min<size_t>(8, cps.size());
    for (size_t i = 0; i < limit; ++i) {
        if (i) out += L"、";
        out += CodepointToWide(cps[i]);
    }
    if (cps.size() > limit) out += L"…";
    return out;
}

psdtext::RasterizedText RasterizePsdTextLayer(const psdtext::TextRenderSpec& spec) {
    if (!spec.horizontal) {
        throw std::runtime_error("v36 raster refresh currently supports horizontal Photoshop text layers only.");
    }
    if (spec.path_text) {
        throw std::runtime_error("This Photoshop layer is text-on-path. v36 preserves it but does not flatten the path layout into a wrong local text cache.");
    }
    if (spec.warped_text) {
        throw std::runtime_error("This Photoshop text layer uses text warp. v36 preserves the PSD metadata but will not rasterize a wrong unwarped cache.");
    }
    if (spec.rotated_or_skewed) {
        throw std::runtime_error("This Photoshop text layer uses rotation/skew/reflection. v36 refuses to rasterize it incorrectly. Positive axis-aligned text scaling is supported.");
    }
    if (spec.advanced_text_style) {
        throw std::runtime_error("This Photoshop text layer uses advanced character/paragraph geometry that the local DirectWrite cache does not yet reproduce safely.");
    }

    auto resolveFont = [&](const std::string& ps) -> const InstalledFont* {
        auto index = FindInstalledFontIndex(Utf8ToWide(ps));
        return index ? &g_fonts[*index] : nullptr;
    };

    const InstalledFont* targetFont = resolveFont(spec.font_postscript_name);
    if (!targetFont) {
        throw std::runtime_error(
            "The PSD font cannot be resolved by Windows DirectWrite, so the Demo cannot refresh the layer pixels without Photoshop.");
    }

    double localToDocX = 1.0;
    double localToDocY = 1.0;
    if (spec.has_reference_raster_ink && spec.has_bounding_box) {
        const double refW = spec.reference_ink_right - spec.reference_ink_left;
        const double refH = spec.reference_ink_bottom - spec.reference_ink_top;
        const double boxW = spec.bounding_right - spec.bounding_left;
        const double boxH = spec.bounding_bottom - spec.bounding_top;
        if (refW > 1.0 && refH > 1.0 && std::fabs(boxW) > 1e-6 && std::fabs(boxH) > 1e-6) {
            localToDocX = std::fabs(refW / boxW);
            localToDocY = std::fabs(refH / boxH);
        }
    }

    double paragraphTargetPxW = 0.0;
    double paragraphTargetPxH = 0.0;
    if (spec.paragraph_text && spec.has_text_box) {
        paragraphTargetPxW = (spec.text_box_right - spec.text_box_left) * localToDocX;
        paragraphTargetPxH = (spec.text_box_bottom - spec.text_box_top) * localToDocY;
        if (!(paragraphTargetPxW > 1.0) || !(paragraphTargetPxH > 1.0)) {
            paragraphTargetPxW = paragraphTargetPxH = 0.0;
        }
    }

    auto toAlignment = [&]() -> DWRITE_TEXT_ALIGNMENT {
        switch (spec.justification) {
            case 1: return DWRITE_TEXT_ALIGNMENT_TRAILING;
            case 2: return DWRITE_TEXT_ALIGNMENT_CENTER;
            case 3:
            case 4:
            case 5:
            case 6: return DWRITE_TEXT_ALIGNMENT_JUSTIFIED;
            default: return DWRITE_TEXT_ALIGNMENT_LEADING;
        }
    };

    auto makeRequest = [&](const std::wstring& text, const InstalledFont& font, double fontSize, float sx, float sy) {
        textraster::Request request;
        request.text = text;
        request.family_name = font.family;
        request.font_size = static_cast<float>(fontSize);
        request.tracking = static_cast<float>(spec.tracking);
        request.horizontal_scale = sx;
        request.vertical_scale = sy;
        request.weight = font.weight;
        request.style = font.style;
        request.stretch = font.stretch;
        request.faux_bold = spec.faux_bold;
        request.faux_italic = spec.faux_italic;
        request.underline = spec.underline;
        request.strikethrough = spec.strikethrough;
        request.word_wrap = spec.paragraph_text && paragraphTargetPxW > 1.0;
        request.alignment = toAlignment();
        if (request.word_wrap) {
            const double safeSx = std::max(0.001, static_cast<double>(sx));
            const double safeSy = std::max(0.001, static_cast<double>(sy));
            request.layout_width = static_cast<float>(paragraphTargetPxW / safeSx);
            request.layout_height = static_cast<float>(paragraphTargetPxH / safeSy);
            if (!spec.auto_leading && spec.leading > 0.01) {
                request.use_custom_line_spacing = true;
                // Keep the requested baseline spacing stable in document pixels
                // while calibration adjusts DirectWrite's glyph geometry.
                const double desiredPx = spec.leading * localToDocY;
                request.line_spacing = static_cast<float>(desiredPx / safeSy);
            }
        }
        return request;
    };

    // Calibrate DirectWrite against the actual Photoshop-rendered alpha pixels
    // saved in the original text layer. Paragraph text keeps a fixed document-
    // pixel layout box during calibration, so line wrapping does not drift as
    // the glyph scale is corrected.
    double calibrationX = 1.0;
    double calibrationY = 1.0;
    bool referenceCalibrated = false;
    double documentAnchorX = spec.origin_x;
    double documentAnchorY = spec.origin_y;

    const InstalledFont* originalFont = resolveFont(spec.original_font_postscript_name);
    if (originalFont && !spec.original_text_utf8.empty()) {
        auto uncalibratedOriginal = textraster::Rasterize(makeRequest(
            Utf8ToWide(spec.original_text_utf8),
            *originalFont,
            spec.original_font_size,
            static_cast<float>(spec.horizontal_scale),
            static_cast<float>(spec.vertical_scale)));

        const double dwW = static_cast<double>(
            uncalibratedOriginal.local_ink_right - uncalibratedOriginal.local_ink_left);
        const double dwH = static_cast<double>(
            uncalibratedOriginal.local_ink_bottom - uncalibratedOriginal.local_ink_top);

        if (spec.has_reference_raster_ink) {
            const double refW = spec.reference_ink_right - spec.reference_ink_left;
            const double refH = spec.reference_ink_bottom - spec.reference_ink_top;
            if (dwW > 1.0 && dwH > 1.0 && refW > 1.0 && refH > 1.0) {
                calibrationX = std::clamp(refW / dwW, 0.10, 10.0);
                calibrationY = std::clamp(refH / dwH, 0.10, 10.0);

                auto calibratedOriginal = textraster::Rasterize(makeRequest(
                    Utf8ToWide(spec.original_text_utf8),
                    *originalFont,
                    spec.original_font_size,
                    static_cast<float>(spec.horizontal_scale * calibrationX),
                    static_cast<float>(spec.vertical_scale * calibrationY)));
                documentAnchorX = spec.reference_ink_left -
                    static_cast<double>(calibratedOriginal.local_ink_left);
                documentAnchorY = spec.reference_ink_top -
                    static_cast<double>(calibratedOriginal.local_ink_top);
                referenceCalibrated = true;
            }
        }

        if (!referenceCalibrated && spec.has_bounding_box) {
            const double psW = spec.bounding_right - spec.bounding_left;
            const double psH = spec.bounding_bottom - spec.bounding_top;
            if (dwW > 1.0 && dwH > 1.0 && psW > 1.0 && psH > 1.0) {
                calibrationX = std::clamp(psW / dwW, 0.10, 10.0);
                calibrationY = std::clamp(psH / dwH, 0.10, 10.0);
                auto calibratedOriginal = textraster::Rasterize(makeRequest(
                    Utf8ToWide(spec.original_text_utf8),
                    *originalFont,
                    spec.original_font_size,
                    static_cast<float>(spec.horizontal_scale * calibrationX),
                    static_cast<float>(spec.vertical_scale * calibrationY)));
                documentAnchorX = spec.origin_x + spec.bounding_left -
                    static_cast<double>(calibratedOriginal.local_ink_left);
                documentAnchorY = spec.origin_y + spec.bounding_top -
                    static_cast<double>(calibratedOriginal.local_ink_top);
            }
        }
    }

    psdtext::RasterizedText out;
    out.red = static_cast<uint8_t>(std::clamp(std::lround(spec.fill_r * 255.0), 0l, 255l));
    out.green = static_cast<uint8_t>(std::clamp(std::lround(spec.fill_g * 255.0), 0l, 255l));
    out.blue = static_cast<uint8_t>(std::clamp(std::lround(spec.fill_b * 255.0), 0l, 255l));

    if (spec.text_utf8.empty()) {
        out.left = static_cast<int32_t>(std::floor(documentAnchorX));
        out.top = static_cast<int32_t>(std::floor(documentAnchorY));
        out.right = out.left + 1;
        out.bottom = out.top + 1;
        out.local_ink_left = out.local_ink_top = 0.0;
        out.local_ink_right = out.local_ink_bottom = 0.0;
        out.alpha = {0};
        return out;
    }

    auto rendered = textraster::Rasterize(makeRequest(
        Utf8ToWide(spec.text_utf8),
        *targetFont,
        spec.font_size,
        static_cast<float>(spec.horizontal_scale * calibrationX),
        static_cast<float>(spec.vertical_scale * calibrationY)));

    const int width = rendered.local_crop_right - rendered.local_crop_left;
    const int height = rendered.local_crop_bottom - rendered.local_crop_top;
    if (width <= 0 || height <= 0 ||
        rendered.alpha.size() != static_cast<size_t>(width) * static_cast<size_t>(height)) {
        throw std::runtime_error("DirectWrite returned an inconsistent text raster.");
    }

    const double absInkLeft = documentAnchorX + rendered.local_ink_left;
    const double absInkTop = documentAnchorY + rendered.local_ink_top;
    const double absInkRight = documentAnchorX + rendered.local_ink_right;
    const double absInkBottom = documentAnchorY + rendered.local_ink_bottom;

    out.left = static_cast<int32_t>(std::floor(documentAnchorX + rendered.local_crop_left));
    out.top = static_cast<int32_t>(std::floor(documentAnchorY + rendered.local_crop_top));
    out.right = out.left + width;
    out.bottom = out.top + height;

    if (referenceCalibrated && spec.has_bounding_box) {
        const double refW = spec.reference_ink_right - spec.reference_ink_left;
        const double refH = spec.reference_ink_bottom - spec.reference_ink_top;
        const double boxW = spec.bounding_right - spec.bounding_left;
        const double boxH = spec.bounding_bottom - spec.bounding_top;
        const double pxPerLocalX = (std::fabs(boxW) > 1e-6) ? refW / boxW : 1.0;
        const double pxPerLocalY = (std::fabs(boxH) > 1e-6) ? refH / boxH : 1.0;
        out.local_ink_left = spec.bounding_left + (absInkLeft - spec.reference_ink_left) / pxPerLocalX;
        out.local_ink_top = spec.bounding_top + (absInkTop - spec.reference_ink_top) / pxPerLocalY;
        out.local_ink_right = spec.bounding_left + (absInkRight - spec.reference_ink_left) / pxPerLocalX;
        out.local_ink_bottom = spec.bounding_top + (absInkBottom - spec.reference_ink_top) / pxPerLocalY;
    } else {
        out.local_ink_left = rendered.local_ink_left;
        out.local_ink_top = rendered.local_ink_top;
        out.local_ink_right = rendered.local_ink_right;
        out.local_ink_bottom = rendered.local_ink_bottom;
    }

    out.line_count = rendered.line_count;
    out.alpha = std::move(rendered.alpha);
    if (spec.fill_a < 0.999) {
        const double a = std::clamp(spec.fill_a, 0.0, 1.0);
        for (auto& px : out.alpha) {
            px = static_cast<uint8_t>(std::clamp(std::lround(static_cast<double>(px) * a), 0l, 255l));
        }
    }
    return out;
}

struct LayerInfo {
    std::wstring originalName;
    std::wstring editedName;
    std::wstring originalText;
    std::wstring editedText;
    std::vector<std::wstring> originalFonts;
    std::optional<std::wstring> chosenFontPs;
    double originalFontSize = 12.0;
    double editedFontSize = 12.0;
    double originalFillR = 1.0;
    double originalFillG = 1.0;
    double originalFillB = 1.0;
    double editedFillR = 1.0;
    double editedFillG = 1.0;
    double editedFillB = 1.0;
    int originalJustification = 0;
    int editedJustification = 0;
    std::optional<std::array<int32_t, 4>> originalBounds;
    int32_t translationX = 0;
    int32_t translationY = 0;
    bool dirty = false;
    bool fontChanged = false;
    bool fontSizeChanged = false;
    bool colorChanged = false;
    bool alignmentChanged = false;
    bool nameChanged = false;

    bool paragraphText = false;
    bool pathText = false;
    bool verticalText = false;
    bool warpedText = false;
    bool nontrivialTransform = false;
    bool rotatedOrSkewed = false;
    bool multipleStyleRuns = false;
    bool multipleParagraphRuns = false;
    bool advancedTextStyle = false;
    bool hasLayerEffects = false;
    std::vector<std::wstring> layerEffectNames;
    bool hasPixelMask = false;
    bool hasVectorMask = false;
    bool hasExtraChannels = false;
    bool multipleFonts = false;
    size_t stackIndex = 0;
    bool visible = true;
    std::string blendMode = "norm";
    uint8_t opacity = 255;
    uint8_t clipping = 0;
    uint32_t protectionFlags = 0;
};

bool HasTextTranslation(const LayerInfo& layer) noexcept {
    return layer.translationX != 0 || layer.translationY != 0;
}

bool HasTextRasterChange(const LayerInfo& layer) noexcept {
    return layer.editedText != layer.originalText || layer.fontChanged ||
           layer.fontSizeChanged || layer.colorChanged || layer.alignmentChanged;
}

bool HasVisualTextChange(const LayerInfo& layer) noexcept {
    return HasTextRasterChange(layer) || HasTextTranslation(layer);
}

// A warning is derived from the exact raster already produced for this request.
// Coordinates are document pixels; no image pixels are retained for painting.
using TextOverflowWarnings = std::vector<std::optional<RECT>>;

enum class ContainerMode : uint8_t {
    Original = 0,
    Adjusted = 1,
    Removed = 2,
};

struct LayerContainerState {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    double rotation = 0.0;
};

struct ImageLayerUiInfo {
    std::wstring originalName;
    std::wstring editedName;
    bool nameChanged = false;
    bool dirty = false;
    bool replaceSupported = false;
    bool smartObject = false;
    bool smartObjectEmbedded = false;
    bool smartObjectExternal = false;
    std::wstring smartObjectId;
    std::wstring smartObjectFilename;
    std::string smartObjectFiletype;
    uint32_t smartObjectSourceWidth = 0;
    uint32_t smartObjectSourceHeight = 0;
    size_t stackIndex = 0;
    bool visible = true;
    bool adjustmentOrFill = false;
    bool shapeLayer = false;
    bool curvesAdjustment = false;
    psdtext::CurvesAdjustmentInfo curves;
    bool hasAlpha = false;
    bool hasPixelMask = false;
    bool hasVectorMask = false;
    bool hasLayerEffects = false;
    std::vector<std::wstring> layerEffectNames;
    std::string blendMode = "norm";
    uint8_t opacity = 255;
    uint8_t clipping = 0;
    uint32_t protectionFlags = 0;
    int32_t top = 0;
    int32_t left = 0;
    int32_t bottom = 0;
    int32_t right = 0;
    LayerContainerState originalContainer{};
    LayerContainerState currentContainer{};
    // When ContainerMode::Removed, the image itself becomes the movable frame.
    // Keep the frame from the moment of removal so Reset can be reversible
    // without touching OriginalContainer.
    LayerContainerState removedBaseContainer{};
    bool removedBaseValid = false;
    double removedScale = 1.0;
    ContainerMode containerMode = ContainerMode::Original;
    bool containerAspectLocked = true;
    std::wstring unsupportedReason;
    std::wstring replacementPath;
    uint32_t sourceWidth = 0;
    uint32_t sourceHeight = 0;
    ImageFitMode fitMode = ImageFitMode::Contain;
    double userScale = 1.0;
    double offsetX = 0.0;
    double offsetY = 0.0;
    // Content transform is independent from the container transform.
    // Rotating the container must not silently rotate/rewrite the image content.
    double imageRotation = 0.0;
    std::shared_ptr<DecodedReplacementImage> sourceImage;
    // Bounded, worker-prepared source pixels used only by the interactive D2D
    // preview when editing an existing layer. This is not a replacement and
    // never participates in Dirty, history or PSD serialization.
    std::shared_ptr<DecodedReplacementImage> interactionSourcePreview;
    std::shared_ptr<psdtext::ImageRaster> originalRaster;
    std::optional<psdtext::ImageRaster> pendingRaster;
};

bool ImageContainerChanged(const ImageLayerUiInfo& ii) {
    const auto& a = ii.originalContainer;
    const auto& b = ii.currentContainer;
    const auto different = [](double x, double y) { return std::fabs(x - y) > 1e-6; };
    return ii.containerMode != ContainerMode::Original || different(a.x, b.x) || different(a.y, b.y) ||
           different(a.width, b.width) || different(a.height, b.height) || different(a.rotation, b.rotation);
}

bool ImageContentTransformChanged(const ImageLayerUiInfo& ii) {
    return std::fabs(ii.userScale - 1.0) > 1e-6 ||
           std::fabs(ii.offsetX) > 1e-6 || std::fabs(ii.offsetY) > 1e-6 ||
           std::fabs(ii.imageRotation) > 1e-6;
}

void SyncImageBoundsFromContainer(ImageLayerUiInfo& ii) {
    const auto& c = ii.currentContainer;
    ii.left = static_cast<int32_t>(std::lround(c.x));
    ii.top = static_cast<int32_t>(std::lround(c.y));
    ii.right = ii.left + static_cast<int32_t>(std::max<long long>(1, std::llround(c.width)));
    ii.bottom = ii.top + static_cast<int32_t>(std::max<long long>(1, std::llround(c.height)));
}

std::pair<double, double> ImageIntrinsicSize(const ImageLayerUiInfo& ii) {
    if (ii.sourceImage && ii.sourceImage->width > 0 && ii.sourceImage->height > 0) {
        return {static_cast<double>(ii.sourceImage->width), static_cast<double>(ii.sourceImage->height)};
    }
    if (ii.originalRaster && ii.originalRaster->width > 0 && ii.originalRaster->height > 0) {
        return {static_cast<double>(ii.originalRaster->width), static_cast<double>(ii.originalRaster->height)};
    }
    if (ii.sourceWidth > 0 && ii.sourceHeight > 0) {
        return {static_cast<double>(ii.sourceWidth), static_cast<double>(ii.sourceHeight)};
    }
    return {std::max(1.0, ii.currentContainer.width), std::max(1.0, ii.currentContainer.height)};
}

LayerContainerState CurrentImageContentFrame(const ImageLayerUiInfo& ii) {
    const auto [sourceW, sourceH] = ImageIntrinsicSize(ii);
    const double targetW = std::max(1.0, ii.currentContainer.width);
    const double targetH = std::max(1.0, ii.currentContainer.height);
    const ImagePlacement placement = ResolveImagePlacement(
        sourceW, sourceH, targetW, targetH, ii.fitMode,
        ii.userScale, ii.offsetX, ii.offsetY);
    LayerContainerState frame;
    frame.x = ii.currentContainer.x + placement.offset_x;
    frame.y = ii.currentContainer.y + placement.offset_y;
    frame.width = placement.width;
    frame.height = placement.height;
    frame.rotation = ii.currentContainer.rotation + ii.imageRotation;
    return frame;
}

void BakeImageIntoRemovedContainer(ImageLayerUiInfo& ii) {
    ii.currentContainer = CurrentImageContentFrame(ii);
    ii.removedBaseContainer = ii.currentContainer;
    ii.removedBaseValid = true;
    ii.removedScale = 1.0;
    ii.containerMode = ContainerMode::Removed;
    // The image now *is* its own container. Content-local transforms are baked
    // into the new frame so later move/scale/rotate operations follow that frame.
    ii.fitMode = ImageFitMode::Stretch;
    ii.userScale = 1.0;
    ii.offsetX = 0.0;
    ii.offsetY = 0.0;
    ii.imageRotation = 0.0;
    ii.pendingRaster.reset();
    SyncImageBoundsFromContainer(ii);
}

void MoveRemovedImageContainer(ImageLayerUiInfo& ii, double dx, double dy) {
    ii.currentContainer.x += dx;
    ii.currentContainer.y += dy;
    SyncImageBoundsFromContainer(ii);
}

void ScaleRemovedImageContainer(ImageLayerUiInfo& ii, double factor) {
    factor = std::clamp(factor, 0.05, 20.0);
    const double cx = ii.currentContainer.x + ii.currentContainer.width * 0.5;
    const double cy = ii.currentContainer.y + ii.currentContainer.height * 0.5;
    ii.currentContainer.width = std::max(1.0, ii.currentContainer.width * factor);
    ii.currentContainer.height = std::max(1.0, ii.currentContainer.height * factor);
    ii.currentContainer.x = cx - ii.currentContainer.width * 0.5;
    ii.currentContainer.y = cy - ii.currentContainer.height * 0.5;
    SyncImageBoundsFromContainer(ii);
}

struct RectD {
    double left = 0.0;
    double top = 0.0;
    double right = 0.0;
    double bottom = 0.0;
    bool contains(double px, double py) const noexcept {
        return px >= left && px <= right && py >= top && py <= bottom;
    }
};

RectD ExactLayerFootprint(const ImageLayerUiInfo& ii) {
    const auto cf = CurrentImageContentFrame(ii);
    const double l = std::min(ii.currentContainer.x, cf.x);
    const double t = std::min(ii.currentContainer.y, cf.y);
    const double r = std::max(ii.currentContainer.x + std::max(0.0, ii.currentContainer.width), cf.x + std::max(0.0, cf.width));
    const double b = std::max(ii.currentContainer.y + std::max(0.0, ii.currentContainer.height), cf.y + std::max(0.0, cf.height));
    return RectD{l, t, r, b};
}

struct UnifiedLayerRef;
std::optional<UnifiedLayerRef> HitTestWorkspaceLayer(double canvasX, double canvasY);
void SelectUnifiedLayerByRef(const UnifiedLayerRef& ref);
void FinishPsdImageInteraction();
void CancelPsdImageInteraction();
void KillImagePreviewSettleTimer(HWND hwnd);
bool CommitOperationFromBaseline(std::shared_ptr<class ITextDocument> baseline, const wchar_t* label);
void ConfirmPendingTextEdit();

std::wstring BuildImageStatus(const ImageLayerUiInfo& ii);
// These UI helpers are called by the unified layer-list code before their
// function bodies appear later in this translation unit. MSVC requires an
// explicit declaration at the call site.
void StoreCurrentImageEdits();
bool BeginPendingTextEdit(bool visual = true);
void LoadImageLayerIntoUi(int idx);
void SetEditorMode(int mode);
UINT PsdWorkspaceDpi(HWND hwnd) noexcept;
int PsdUiPx(HWND hwnd, int logical) noexcept;
void Layout(HWND hwnd);
void SetPsdDynamicLabelText(HWND control, const std::wstring& text);
bool ScrollPropertyWheel(WPARAM wParam, LPARAM lParam);
void LoadContainerControls();
void RefreshTextOverflowWarningUi();
void SetDoubleControl(HWND edit, double value);
void RebuildImagePreviewCache();
void RefreshImageBasePreview(bool includeCurrentTextEdits);
void UpdateImagePreviewHint();
void SetPsdOperationStatus(const std::wstring& text);
void UpdateImageTransformTextOnly(bool force = false);
void InvalidateFastInteractionBackdrop();
void ReleasePreviewD2DTarget();
void RequestTextMoveProxy(size_t index);
void SelectFontInCombo(const std::wstring& ps);
int PsdSaveMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type);
bool PsdControlledGuiValidationMode() noexcept;
bool ReadPsdControlledEnvironment(const wchar_t* name, std::wstring& out);
bool ReadControlledRenderExportTarget(
    std::filesystem::path& out, unsigned int& filterIndex);

enum class UnifiedLayerKind {
    Text,
    Image,
    Other,
};

struct BatchPendingEdit {
    UnifiedLayerKind kind = UnifiedLayerKind::Other;
    size_t sourceIndex = 0;
    std::wstring newContent;
};
std::unordered_map<std::size_t, BatchPendingEdit> g_batchPending;

struct UnifiedLayerRef {
    UnifiedLayerKind kind = UnifiedLayerKind::Text;
    size_t sourceIndex = 0;
    size_t stackIndex = 0;
    unsigned depth = 0;
    bool group = false;
};

// Layer thumbnails are deliberately bounded. The old implementation detached one
// full-layer decode thread per visible row; a 4K layer panel could therefore launch
// dozens of 100MB-class decodes at once and starve the UI. Two process-lifetime
// workers keep CPU/memory bandwidth predictable, while document/session epochs make
// queued work cancellable without ever joining a heavy decoder on the UI thread.
struct LayerThumbJob {
    std::shared_ptr<class ITextDocument> document;
    UnifiedLayerRef ref;
    uint64_t key = 0;
    HWND notify = nullptr;
    uint64_t sessionGeneration = 0;
    uint64_t documentGeneration = 0;
    uint64_t revision = 0;
    uint64_t epoch = 0;
    bool includeInteractionSource = false;
};
std::mutex g_layerThumbQueueMutex;
std::condition_variable g_layerThumbQueueCv;
std::deque<LayerThumbJob> g_layerThumbQueue;
std::vector<std::thread> g_layerThumbWorkers;
bool g_layerThumbWorkersStop = false;
std::atomic<uint64_t> g_layerThumbEpoch{1};

void RefreshUnifiedLayerRow(UnifiedLayerKind kind, size_t sourceIndex);
void UpdateDirtyStatus();

std::vector<UnifiedLayerRef> g_unifiedLayers;
std::vector<UnifiedLayerRef> g_allUnifiedLayers;
std::unordered_set<size_t> g_collapsedGroupStackIndices;
// Presentation-only state owned by this open PSD session. Stack identities are
// persisted only for a confirmed exact file version; never as PSD metadata.
enum class LayerViewFilter : int { Quick, All, Text, Image, Smart, Restricted, Protected };
// v2.1 shows the complete tree by default. Quick edit remains an explicit
// filter, not a visibility gate for read-only/protected/structural rows.
LayerViewFilter g_layerView = LayerViewFilter::All;
std::unordered_map<size_t, bool> g_quickTargetOverrides;
std::unordered_map<size_t, std::wstring> g_layerAliases;
bool g_layerViewPreferencesDirty = false;
std::optional<size_t> g_revealedLayerStack;

void ResetLayerViewState() {
    g_layerView = LayerViewFilter::All;
    g_quickTargetOverrides.clear();
    g_layerAliases.clear();
    g_layerViewPreferencesDirty = false;
    g_revealedLayerStack.reset();
    g_collapsedGroupStackIndices.clear();
    if (g_layerViewFilter) SendMessageW(g_layerViewFilter, CB_SETCURSEL, 1, 0);
    if (g_layerSearchEdit) SetWindowTextW(g_layerSearchEdit, L"");
    if (g_layerAliasEdit) SetWindowTextW(g_layerAliasEdit, L"");
}

bool ImageLayerVisibleInUnifiedPanel(const ImageLayerUiInfo& ii) {
    // The unified editor intentionally hides adjustment/fill/shape layers and
    // diagnostic-only layer records. Keep actual pixel layers and Smart Objects.
    if (ii.adjustmentOrFill) return false;
    if (ii.right <= ii.left || ii.bottom <= ii.top) return false;
    if (ii.smartObject) return true;
    return ii.replaceSupported;
}

struct LayerCapability {
    bool supported = false;
    std::wstring reason;
    constexpr operator bool() const noexcept { return supported; }
};

class ITextDocument {
public:
    virtual ~ITextDocument() = default;
    virtual size_t layerCount() const = 0;
    virtual LayerInfo& info(size_t i) = 0;
    virtual const LayerInfo& info(size_t i) const = 0;
    virtual size_t imageLayerCount() const = 0;
    virtual ImageLayerUiInfo& imageInfo(size_t i) = 0;
    virtual size_t rawLayerCount() const = 0;
    virtual psdtext::LayerRecordInfo rawLayerInfo(size_t i) const = 0;
    virtual const ImageLayerUiInfo& imageInfo(size_t i) const = 0;
    virtual uint16_t depth() const = 0;
    virtual uint16_t colorMode() const = 0;
    virtual bool supportsCompositeRefresh() const = 0;
    virtual uint32_t documentWidth() const = 0;
    virtual uint32_t documentHeight() const = 0;
    virtual std::optional<psdtext::ImageRaster> originalImageRaster(size_t i) const = 0;
    virtual std::optional<psdtext::AlphaMaskRaster> originalImageMask(size_t i) const = 0;
    virtual std::optional<psdtext::PositionedImageRaster> currentTextRaster(size_t i) const = 0;
    virtual std::optional<psdtext::TextTranslationProxy> prepareTextTranslationProxy(size_t i) const = 0;
    virtual std::optional<psdtext::RgbRaster> mergedPreview(uint32_t maxEdge, std::string& note) const = 0;
    virtual std::optional<psdtext::RgbRaster> editedTextPreview(uint32_t maxEdge, std::string& note,
        TextOverflowWarnings* overflow = nullptr) const = 0;
    virtual psdtext::SaveReport saveAs(const std::wstring& path) const = 0;
    virtual std::shared_ptr<ITextDocument> snapshot() const = 0;
    virtual bool hasVisualTextEdit() const = 0;
    virtual LayerCapability imageSourceReplacementCapability(size_t i) const = 0;
    virtual LayerCapability imageContainerTransformCapability(size_t i) const = 0;
    virtual LayerCapability imageContentTransformCapability(size_t i) const = 0;
    virtual LayerCapability textContainerTransformCapability(size_t i) const = 0;
};

// Reuse the existing exact image compositor for save; no second document owner.
bool ComposeImageEditsForSave(const ITextDocument& doc, psdtext::RgbRaster& canvas, std::wstring& note);

bool DocumentHasTextTranslation(const ITextDocument& doc) {
    for (size_t i=0; i<doc.layerCount(); ++i) if (HasTextTranslation(doc.info(i))) return true;
    return false;
}

// Deliberately disabled until a native, non-destructive geometry write-back is
// implemented and validated (Part 2). UI/capabilities must tell the truth.
constexpr bool PsdTextGeometryScaleEnabled() noexcept { return false; }

LayerCapability TextVisualEditCapability(const ITextDocument& doc, size_t i) {
    if (i >= doc.layerCount()) return {false, L"文字图层索引无效"};
    const auto& li = doc.info(i);
    if (doc.colorMode() != 3 || doc.depth() != 8)
        return {false, L"文字预览与保存同步目前仅开放 8-bit RGB；图层名称仍可修改"};
    if (!doc.supportsCompositeRefresh())
        return {false, L"当前 PSD 合并预览格式不能安全同步，文字仅查看"};
    if (li.protectionFlags & 0x80000003u) return {false, L"文字图层内容已锁定"};
    if (!li.visible) return {false, L"隐藏文字层仅查看，避免修改合成画面"};
    if (li.pathText) return {false, L"路径文字需在 Photoshop 修改"};
    if (li.verticalText) return {false, L"竖排文字需在 Photoshop 修改"};
    if (li.warpedText) return {false, L"Warp 变形文字需在 Photoshop 修改"};
    if (li.rotatedOrSkewed) return {false, L"旋转、斜切或翻转文字需在 Photoshop 修改"};
    if (li.advancedTextStyle) return {false, L"高级文字排版需在 Photoshop 修改"};
    return {true, L""};
}

class TextDocument final : public ITextDocument {
public:
    explicit TextDocument(const std::wstring& path)
        : doc_(std::make_shared<const psdtext::Document>(
              psdtext::Document::load(std::filesystem::path(path)))) {
        entries_.reserve(doc_->textLayerCount());
        for (size_t i = 0; i < doc_->textLayerCount(); ++i) {
            const auto& src = doc_->textLayer(i);
            LayerInfo li;
            li.originalName = Utf8ToWide(src.name_utf8);
            li.editedName = li.originalName;
            li.originalText = Utf8ToWide(src.text_utf8);
            li.editedText = li.originalText;
            for (const auto& font : src.font_postscript_names) {
                li.originalFonts.push_back(Utf8ToWide(font));
            }
            const auto initialSpec = doc_->renderSpec(i);
            li.originalFontSize = initialSpec.font_size;
            li.editedFontSize = li.originalFontSize;
            li.originalFillR = initialSpec.fill_r;
            li.originalFillG = initialSpec.fill_g;
            li.originalFillB = initialSpec.fill_b;
            li.editedFillR = li.originalFillR;
            li.editedFillG = li.originalFillG;
            li.editedFillB = li.originalFillB;
            li.originalJustification = initialSpec.justification;
            li.originalBounds = doc_->textLayerBounds(i);
            li.editedJustification = li.originalJustification;
            li.paragraphText = src.paragraph_text;
            li.pathText = src.path_text;
            li.verticalText = src.vertical_text;
            li.warpedText = src.warped_text;
            li.nontrivialTransform = src.nontrivial_transform;
            li.rotatedOrSkewed = src.rotated_or_skewed;
            li.multipleStyleRuns = src.multiple_style_runs;
            li.multipleParagraphRuns = src.multiple_paragraph_runs;
            li.advancedTextStyle = src.advanced_text_style;
            li.hasLayerEffects = src.has_layer_effects;
            for (const auto& fx : src.layer_effect_names) li.layerEffectNames.push_back(Utf8ToWide(fx));
            li.hasPixelMask = src.has_pixel_mask;
            li.hasVectorMask = src.has_vector_mask;
            li.hasExtraChannels = src.has_extra_channels;
            li.multipleFonts = src.multiple_fonts;
            li.stackIndex = src.stack_index;
            li.visible = src.visible;
            li.blendMode = src.blend_mode;
            li.opacity = src.opacity;
            li.clipping = src.clipping;
            li.protectionFlags = src.protection_flags;
            entries_.push_back(std::move(li));
        }

        image_entries_.reserve(doc_->imageLayerCount());
        for (size_t i = 0; i < doc_->imageLayerCount(); ++i) {
            const auto& src = doc_->imageLayer(i);
            ImageLayerUiInfo ii;
            ii.originalName = Utf8ToWide(src.name_utf8);
            ii.editedName = ii.originalName;
            ii.replaceSupported = src.replace_supported;
            ii.smartObject = src.smart_object;
            ii.smartObjectEmbedded = src.smart_object_embedded;
            ii.smartObjectExternal = src.smart_object_external;
            ii.smartObjectId = Utf8ToWide(src.smart_object_id);
            ii.smartObjectFilename = Utf8ToWide(src.smart_object_filename);
            ii.smartObjectFiletype = src.smart_object_filetype;
            ii.smartObjectSourceWidth = src.smart_object_source_width;
            ii.smartObjectSourceHeight = src.smart_object_source_height;
            ii.stackIndex = src.stack_index;
            ii.visible = src.visible;
            ii.adjustmentOrFill = src.adjustment_or_fill;
            ii.shapeLayer = src.shape_layer;
            ii.curvesAdjustment = src.curves_adjustment;
            ii.curves = src.curves;
            ii.hasAlpha = src.has_alpha;
            ii.hasPixelMask = src.has_pixel_mask;
            ii.hasVectorMask = src.has_vector_mask;
            ii.hasLayerEffects = src.has_layer_effects;
            for (const auto& fx : src.layer_effect_names) ii.layerEffectNames.push_back(Utf8ToWide(fx));
            ii.blendMode = src.blend_mode;
            ii.opacity = src.opacity;
            ii.clipping = src.clipping;
            ii.protectionFlags = src.protection_flags;
            ii.top = src.top; ii.left = src.left; ii.bottom = src.bottom; ii.right = src.right;
            ii.originalContainer = LayerContainerState{
                static_cast<double>(src.left), static_cast<double>(src.top),
                static_cast<double>(std::max<int32_t>(0, src.right - src.left)),
                static_cast<double>(std::max<int32_t>(0, src.bottom - src.top)), 0.0};
            ii.currentContainer = ii.originalContainer;
            ii.unsupportedReason = Utf8ToWide(src.unsupported_reason);
            image_entries_.push_back(std::move(ii));
        }
    }

    size_t layerCount() const override { return entries_.size(); }
    LayerInfo& info(size_t i) override { return entries_.at(i); }
    const LayerInfo& info(size_t i) const override { return entries_.at(i); }
    size_t imageLayerCount() const override { return image_entries_.size(); }
    ImageLayerUiInfo& imageInfo(size_t i) override { return image_entries_.at(i); }
    const ImageLayerUiInfo& imageInfo(size_t i) const override { return image_entries_.at(i); }
    size_t rawLayerCount() const override { return doc_->layerRecordCount(); }
    psdtext::LayerRecordInfo rawLayerInfo(size_t i) const override { return doc_->layerRecordInfo(i); }
    uint16_t depth() const override { return doc_->depth(); }
    uint16_t colorMode() const override { return doc_->colorMode(); }
    bool supportsCompositeRefresh() const override { return doc_->supportsCompositeRefresh(); }
    uint32_t documentWidth() const override { return doc_->width(); }
    uint32_t documentHeight() const override { return doc_->height(); }
    std::optional<psdtext::ImageRaster> originalImageRaster(size_t i) const override {
        return doc_->imageLayerRaster(i);
    }
    std::optional<psdtext::AlphaMaskRaster> originalImageMask(size_t i) const override {
        return doc_->imageLayerMask(i);
    }
    std::optional<psdtext::PositionedImageRaster> currentTextRaster(size_t i) const override {
        auto raster = doc_->textLayerRaster(i);
        if (raster) {
            const auto& e = entries_.at(i);
            raster->left += e.translationX; raster->right += e.translationX;
            raster->top += e.translationY; raster->bottom += e.translationY;
        }
        return raster;
    }
    std::optional<psdtext::TextTranslationProxy> prepareTextTranslationProxy(size_t i) const override {
        if (!textContainerTransformCapability(i)) return std::nullopt;
        std::string note;
        return doc_->prepareTextTranslationProxy(i, 1024u, note);
    }
    std::optional<psdtext::RgbRaster> mergedPreview(uint32_t maxEdge, std::string& note) const override {
        return doc_->mergedCompositePreview(maxEdge, note);
    }

    std::optional<psdtext::RgbRaster> editedTextPreview(uint32_t maxEdge, std::string& note,
        TextOverflowWarnings* overflow = nullptr) const override {
        try {
            bool hasVisualTextEdit = false;
            if (overflow) overflow->assign(entries_.size(), std::nullopt);
            psdtext::Document previewDoc = *doc_;
            for (size_t i = 0; i < entries_.size(); ++i) {
                const auto& e = entries_[i];
                if (HasTextTranslation(e)) {
                    const auto capability = textContainerTransformCapability(i);
                    if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
                    previewDoc.setTextTranslation(i, e.translationX, e.translationY);
                    hasVisualTextEdit = true;
                }
                const bool visualChanged = HasTextRasterChange(e);
                if (!visualChanged) continue;
                const auto capability = TextVisualEditCapability(*this, i);
                if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
                hasVisualTextEdit = true;

                if (e.editedText != e.originalText) {
                    previewDoc.setText(i, WideToUtf8(e.editedText));
                }
                if (e.fontChanged && e.chosenFontPs.has_value()) {
                    previewDoc.setFont(i, WideToUtf8(*e.chosenFontPs));
                }
                if (e.fontSizeChanged) {
                    previewDoc.setFontSize(i, e.editedFontSize);
                }
                if (e.colorChanged) previewDoc.setTextColor(i, e.editedFillR, e.editedFillG, e.editedFillB);
                if (e.alignmentChanged) previewDoc.setTextJustification(i, e.editedJustification);
                auto renderSpec = previewDoc.renderSpec(i);
                auto raster = RasterizePsdTextLayer(renderSpec);
                if (overflow) {
                    // Decode original bounds only on the worker, never in WM_PAINT.
                    const auto original = doc_->textLayerRaster(i);
                    constexpr int kWarnTolerance = 1;
                    if (original &&
                        (static_cast<int64_t>(raster.left) < static_cast<int64_t>(original->left) - kWarnTolerance ||
                         static_cast<int64_t>(raster.top) < static_cast<int64_t>(original->top) - kWarnTolerance ||
                         static_cast<int64_t>(raster.right) > static_cast<int64_t>(original->right) + kWarnTolerance ||
                         static_cast<int64_t>(raster.bottom) > static_cast<int64_t>(original->bottom) + kWarnTolerance)) {
                        (*overflow)[i] = RECT{original->left, original->top, original->right, original->bottom};
                    }
                }
                previewDoc.setRasterizedText(i, std::move(raster));
            }
            if (!hasVisualTextEdit) return doc_->mergedCompositePreview(maxEdge, note);
            return previewDoc.editedTextCompositePreview(maxEdge, note);
        } catch (const std::exception& e) {
            note = std::string("text preview rasterization failed: ") + e.what();
            return std::nullopt;
        }
    }

    psdtext::SaveReport saveAs(const std::wstring& path) const override {
        std::wstring context;
        try {
            context = L"width=" + std::to_wstring(doc_->width()) +
                L" height=" + std::to_wstring(doc_->height()) +
                L" layers=" + std::to_wstring(entries_.size() + image_entries_.size());
        } catch (...) {}
        std::optional<fasticc::ScopedPerformanceStage> copyApplyTiming;
        copyApplyTiming.emplace(fasticc::PerformanceStage::PsdSaveCopyApply, std::move(context));
        psdtext::Document working = *doc_;
        for (size_t i = 0; i < entries_.size(); ++i) {
            const auto& e = entries_[i];
            if (!e.dirty) continue;

            if (e.nameChanged && e.editedName != e.originalName) {
                working.setLayerName(i, WideToUtf8(e.editedName));
            }

            if (HasTextTranslation(e)) {
                const auto capability = textContainerTransformCapability(i);
                if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
                working.setTextTranslation(i, e.translationX, e.translationY);
            }
            const bool visualChanged = HasTextRasterChange(e);
            if (visualChanged) {
                const auto capability = TextVisualEditCapability(*this, i);
                if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
            }
            if (e.editedText != e.originalText) {
                working.setText(i, WideToUtf8(e.editedText));
            }
            if (e.fontChanged && e.chosenFontPs.has_value()) {
                working.setFont(i, WideToUtf8(*e.chosenFontPs));
            }
            if (e.fontSizeChanged) {
                working.setFontSize(i, e.editedFontSize);
            }
            if (e.colorChanged) working.setTextColor(i, e.editedFillR, e.editedFillG, e.editedFillB);
            if (e.alignmentChanged) working.setTextJustification(i, e.editedJustification);

            if (visualChanged) {
                auto renderSpec = working.renderSpec(i);
                working.setRasterizedText(i, RasterizePsdTextLayer(renderSpec));
            }
        }

        bool hasImageVisualEdit = false;
        for (const auto& image : image_entries_) {
            if (image.sourceImage || ImageContainerChanged(image) || ImageContentTransformChanged(image)) {
                hasImageVisualEdit = true;
                break;
            }
        }
        std::optional<psdtext::RgbRaster> refreshedComposite;
        std::optional<psdtext::RgbRaster> prevalidatedTextComposite;
        if (hasVisualTextEdit() || hasImageVisualEdit) {
            if (!supportsCompositeRefresh())
                throw std::runtime_error("PSD merged composite cannot be safely refreshed.");
            std::string note;
            // Use the same prepared text raster that will be serialized, before
            // replacing image layer pixels. Compose images against the immutable
            // original document, just as the exact preview worker does.
            refreshedComposite = working.editedTextCompositePreview(0, note);
            if (!refreshedComposite) throw std::runtime_error("PSD save composite: " + note);
            if (hasVisualTextEdit()) {
                // Verify the complete text-edited composite before the image
                // owner composes its own edits over it. This is the text
                // domain's save proof; mixed saves must not compare the final
                // image+text raster with a single translated text layer.
                std::string textNote;
                working.validateTextCompositeForSave(*refreshedComposite, textNote);
                prevalidatedTextComposite = *refreshedComposite;
            }
            if (hasImageVisualEdit) {
                std::wstring imageNote;
                if (!ComposeImageEditsForSave(*this, *refreshedComposite, imageNote))
                    throw std::runtime_error("PSD save composite: " + WideToUtf8(imageNote));
            }
        }

        std::unordered_set<std::wstring> embeddedSmartSourcesWritten;
        for (size_t i = 0; i < image_entries_.size(); ++i) {
            const auto& e = image_entries_[i];
            if (!e.dirty) continue;
            if (e.nameChanged && e.editedName != e.originalName) {
                working.setImageLayerName(i, WideToUtf8(e.editedName));
            }
            const bool containerChanged = ImageContainerChanged(e);
            const bool contentTransformChanged = ImageContentTransformChanged(e);
            auto requireImageCapability = [](const LayerCapability& capability, const char* action) {
                if (!capability.supported) {
                    const std::string reason = capability.reason.empty()
                        ? std::string("unsupported PSD image operation") : WideToUtf8(capability.reason);
                    throw std::runtime_error(std::string("Cannot save ") + action + ": " + reason);
                }
            };
            if (e.sourceImage)
                requireImageCapability(imageSourceReplacementCapability(i), "image replacement");
            if (contentTransformChanged)
                requireImageCapability(imageContentTransformCapability(i), "image content transform");
            if (containerChanged)
                requireImageCapability(imageContainerTransformCapability(i), "image container transform");
            if (containerChanged) {
                working.setImageLayerBounds(i, e.top, e.left, e.bottom, e.right);
            }
            if (e.sourceImage || containerChanged || contentTransformChanged) {
                ImageTransform transform;
                transform.fit_mode = e.fitMode;
                transform.scale = e.userScale;
                transform.offset_x = e.offsetX;
                transform.offset_y = e.offsetY;
                transform.rotation_degrees = e.imageRotation + e.currentContainer.rotation;
                const uint32_t tw = static_cast<uint32_t>(e.right - e.left);
                const uint32_t th = static_cast<uint32_t>(e.bottom - e.top);
                std::shared_ptr<DecodedReplacementImage> effectiveSource = e.sourceImage;
                if (!effectiveSource) {
                    auto original = doc_->imageLayerRaster(i);
                    if (!original) throw std::runtime_error("Cannot decode original layer pixels for container transform.");
                    auto decoded = std::make_shared<DecodedReplacementImage>();
                    decoded->width = original->width;
                    decoded->height = original->height;
                    decoded->rgba = original->rgba;
                    effectiveSource = std::move(decoded);
                    transform.fit_mode = ImageFitMode::Stretch;
                }
                const auto pendingRaster = TransformReplacementImage(*effectiveSource, tw, th, transform);
                if (!e.hasAlpha) {
                    bool transparent = false;
                    for (size_t px = 3; px < pendingRaster.rgba.size(); px += 4) {
                        if (pendingRaster.rgba[px] != 255) { transparent = true; break; }
                    }
                    if (transparent) {
                        throw std::runtime_error("Image replacement exposes transparency but the target PSD layer has no alpha channel.");
                    }
                }

                if (e.smartObject && e.sourceImage) {
                    if (!e.smartObjectEmbedded || e.smartObjectSourceWidth == 0 ||
                        e.smartObjectSourceHeight == 0) {
                        throw std::runtime_error(
                            "Smart Object is not a supported embedded source with known dimensions.");
                    }

                    // One embedded payload can be referenced by multiple placed
                    // layers. Write the shared source once per Idnt, but refresh
                    // every instance's visible layer cache below.
                    const bool writeSharedSource =
                        e.smartObjectId.empty() ||
                        embeddedSmartSourcesWritten.insert(e.smartObjectId).second;
                    if (writeSharedSource) {
                        ImageTransform sourceTransform = transform;
                        if (tw > 0 && th > 0) {
                            sourceTransform.offset_x =
                                e.offsetX * static_cast<double>(e.smartObjectSourceWidth) / tw;
                            sourceTransform.offset_y =
                                e.offsetY * static_cast<double>(e.smartObjectSourceHeight) / th;
                        }
                        auto sourceCanvas = TransformReplacementImage(
                            *e.sourceImage,
                            e.smartObjectSourceWidth,
                            e.smartObjectSourceHeight,
                            sourceTransform);
                        auto pngBytes = EncodePngRgbaWic(sourceCanvas);

                        std::filesystem::path replacementPath(e.replacementPath);
                        std::wstring embeddedNameW = replacementPath.stem().wstring();
                        if (embeddedNameW.empty()) embeddedNameW = L"replacement";
                        embeddedNameW += L".png";
                        working.replaceEmbeddedSmartObject(
                            i, pngBytes, WideToUtf8(embeddedNameW), "PNG ",
                            e.smartObjectSourceWidth, e.smartObjectSourceHeight);
                    }
                }

                // Keep the visible layer cache synchronized so applications that
                // trust cached pixels before re-rendering the Smart Object still
                // show the new content immediately.
                working.setImageRaster(i, pendingRaster);
            }
        }

        copyApplyTiming.reset();
        return working.saveAs(std::filesystem::path(path), EncodeJpegRgbWic, true,
            refreshedComposite ? &*refreshedComposite : nullptr,
            prevalidatedTextComposite ? &*prevalidatedTextComposite : nullptr);
    }

    std::shared_ptr<ITextDocument> snapshot() const override {
        auto copy = std::make_shared<TextDocument>(*this);
        // Presentation-only source proxies stay on the live document. History
        // and worker snapshots must not retain old overlap regions indefinitely.
        for (auto& image : copy->image_entries_) image.interactionSourcePreview.reset();
        return copy;
    }

    bool hasVisualTextEdit() const override {
        for (const auto& e : entries_) {
            if (HasVisualTextChange(e)) return true;
        }
        return false;
    }

    LayerCapability imageSourceReplacementCapability(size_t i) const override {
        if (i >= image_entries_.size()) return { false, L"图层索引无效" };
        if (!supportsCompositeRefresh()) return { false, L"当前 PSD 合并预览格式无法安全同步，图片仅查看" };
        const auto& ii = image_entries_[i];
        if (ii.protectionFlags & 0x80000000u) return { false, L"图层已完全锁定" };
        if (ii.protectionFlags & 0x02u) return { false, L"图层复合内容已锁定" };
        if (ii.shapeLayer) return { false, L"形状层需要保留矢量的原生能力，当前不支持像素替换" };
        if (ii.adjustmentOrFill) return { false, L"调整或填充图层不支持图片替换" };
        if (ii.smartObjectExternal) return { false, L"外部链接智能对象暂不支持替换" };
        if (ii.right <= ii.left || ii.bottom <= ii.top) return { false, L"图层尺寸无效" };
        if (doc_->depth() != 8 && doc_->depth() != 16)
            return { false, L"当前 PSD 位深暂不支持安全图片替换" };
        if (doc_->colorMode() != 3)
            return { false, L"当前 PSD 颜色模式暂不支持安全图片替换" };
        if (ii.smartObject) return { true, L"" };
        if (!ii.replaceSupported) {
            return { false, ii.unsupportedReason.empty() ? L"当前图层格式不支持直接替换" : ii.unsupportedReason };
        }
        return { true, L"" };
    }

    LayerCapability imageContainerTransformCapability(size_t i) const override {
        if (i >= image_entries_.size()) return { false, L"图层索引无效" };
        if (!supportsCompositeRefresh()) return { false, L"当前 PSD 合并预览格式无法安全同步，图片仅查看" };
        const auto& ii = image_entries_[i];
        if (ii.protectionFlags & 0x80000000u) return { false, L"图层已完全锁定" };
        if (ii.protectionFlags & 0x04u) return { false, L"图层位置已锁定" };
        if (ii.shapeLayer) return { false, L"形状层需要保留矢量的原生能力，当前不支持容器变换" };
        if (ii.adjustmentOrFill) return { false, L"调整或填充图层不支持容器变换" };
        if (ii.smartObject && !ii.smartObjectEmbedded) return { false, L"外部链接智能对象暂不支持容器变换" };
        if (!ii.replaceSupported) return { false, ii.unsupportedReason.empty() ? L"当前图层不能安全写入容器变换" : ii.unsupportedReason };
        if (ii.right <= ii.left || ii.bottom <= ii.top) return { false, L"图层尺寸无效" };
        if (doc_->depth() != 8 && doc_->depth() != 16)
            return { false, L"当前 PSD 位深暂不支持安全容器变换" };
        if (doc_->colorMode() != 3)
            return { false, L"当前 PSD 颜色模式暂不支持安全容器变换" };
        return { true, L"" };
    }

    LayerCapability imageContentTransformCapability(size_t i) const override {
        if (i >= image_entries_.size()) return { false, L"图层索引无效" };
        if (!supportsCompositeRefresh()) return { false, L"当前 PSD 合并预览格式无法安全同步，图片仅查看" };
        const auto& ii = image_entries_[i];
        if (ii.protectionFlags & 0x80000000u) return { false, L"图层已完全锁定" };
        if (ii.protectionFlags & 0x02u) return { false, L"图层复合内容已锁定" };
        if (ii.shapeLayer) return { false, L"形状层需要保留矢量的原生能力，当前不支持内容变换" };
        if (ii.adjustmentOrFill) return { false, L"调整或填充图层不支持内容变换" };
        if (ii.sourceImage != nullptr || ii.pendingRaster.has_value()) {
            if (doc_->depth() != 8 && doc_->depth() != 16)
                return { false, L"当前 PSD 位深暂不支持安全内容变换" };
            if (doc_->colorMode() != 3)
                return { false, L"当前 PSD 颜色模式暂不支持安全内容变换" };
            return { true, L"" };
        }
        if (ii.smartObject) return { false, L"智能对象原内容暂不支持直接变换，请先替换源内容" };
        if (!ii.replaceSupported) return { false, ii.unsupportedReason.empty() ? L"当前图层不支持内容变换" : ii.unsupportedReason };
        if (doc_->depth() != 8 && doc_->depth() != 16)
            return { false, L"当前 PSD 位深暂不支持安全内容变换" };
        if (doc_->colorMode() != 3)
            return { false, L"当前 PSD 颜色模式暂不支持安全内容变换" };
        return { true, L"" };
    }

    LayerCapability textContainerTransformCapability(size_t i) const override {
        if (i >= entries_.size() || !doc_->supportsTextTranslation(i))
            return {false, L"当前文字图层已锁定、隐藏或无有效边界，暂不支持移动"};
        return {true, L""};
    }

private:
    std::shared_ptr<const psdtext::Document> doc_;
    std::vector<LayerInfo> entries_;
    std::vector<ImageLayerUiInfo> image_entries_;
};

enum class PreviewOperationKind : uint8_t {
    None,
    Text,
    ImageReplacement,
    ImageContentTransform,
    ImageContainerTransform,
    Mixed,
    Unsupported,
};

struct PreviewOperation {
    PreviewOperationKind kind = PreviewOperationKind::None;
    bool hasTextEdit = false;
    bool hasImageReplacement = false;
    bool hasImageContentTransform = false;
    bool hasImageContainerTransform = false;
    bool supported = true;
    std::wstring unsupportedReason;

    bool hasImageEdits() const noexcept {
        return hasImageReplacement || hasImageContentTransform || hasImageContainerTransform;
    }
    bool hasVisualEdits() const noexcept { return hasTextEdit || hasImageEdits(); }
};

PreviewOperation DescribePreviewOperation(const ITextDocument& doc) {
    PreviewOperation operation;
    operation.hasTextEdit = doc.hasVisualTextEdit();
    if (operation.hasTextEdit) {
        for (size_t i = 0; i < doc.layerCount(); ++i) {
            if (!HasVisualTextChange(doc.info(i))) continue;
            const auto capability = HasTextTranslation(doc.info(i))
                ? doc.textContainerTransformCapability(i) : TextVisualEditCapability(doc, i);
            if (!capability) {
                operation.supported = false;
                operation.unsupportedReason = capability.reason;
                break;
            }
        }
    }
    size_t imageEditCount = 0;
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& image = doc.imageInfo(i);
        const bool replacement = image.sourceImage != nullptr;
        const bool contentTransform = ImageContentTransformChanged(image);
        const bool containerTransform = ImageContainerChanged(image);
        if (!replacement && !contentTransform && !containerTransform) continue;
        ++imageEditCount;
        operation.hasImageReplacement = operation.hasImageReplacement || replacement;
        operation.hasImageContentTransform = operation.hasImageContentTransform || contentTransform;
        operation.hasImageContainerTransform = operation.hasImageContainerTransform || containerTransform;
        auto recordCapability = [&](const LayerCapability& capability) {
            if (!capability) {
                operation.supported = false;
                if (operation.unsupportedReason.empty()) operation.unsupportedReason = capability.reason;
            }
        };
        if (replacement) recordCapability(doc.imageSourceReplacementCapability(i));
        if (contentTransform) recordCapability(doc.imageContentTransformCapability(i));
        if (containerTransform) recordCapability(doc.imageContainerTransformCapability(i));
    }
    if (!operation.hasVisualEdits()) {
        operation.kind = PreviewOperationKind::None;
    } else if (!operation.supported) {
        operation.kind = PreviewOperationKind::Unsupported;
    } else if (operation.hasTextEdit && operation.hasImageEdits()) {
        operation.kind = PreviewOperationKind::Mixed;
    } else if ((operation.hasImageReplacement ? 1 : 0) +
               (operation.hasImageContentTransform ? 1 : 0) +
               (operation.hasImageContainerTransform ? 1 : 0) > 1) {
        operation.kind = PreviewOperationKind::Mixed;
    } else if (operation.hasTextEdit) {
        operation.kind = PreviewOperationKind::Text;
    } else if (operation.hasImageContainerTransform && !operation.hasImageReplacement &&
               !operation.hasImageContentTransform) {
        operation.kind = PreviewOperationKind::ImageContainerTransform;
    } else if (operation.hasImageContentTransform && !operation.hasImageReplacement) {
        operation.kind = PreviewOperationKind::ImageContentTransform;
    } else {
        operation.kind = PreviewOperationKind::ImageReplacement;
    }
    return operation;
}

std::shared_ptr<ITextDocument> g_doc;

struct LinkedLayerTargets {
    std::vector<size_t> imageIndices;
    std::vector<size_t> textIndices;
};

// The worker-verified text-move proxy represents the original unedited image.
// It may only drive live presentation while this text layer's integer
// translation is the document's sole visual edit (relative to its baseline).
bool TextMoveProxyPresentationEligible(const ITextDocument& doc, size_t textIndex) {
    if (textIndex >= doc.layerCount()) return false;
    const auto& target = doc.info(textIndex);
    if (HasTextRasterChange(target)) return false;
    for (size_t i = 0; i < doc.layerCount(); ++i) {
        if (i == textIndex) continue;
        if (HasVisualTextChange(doc.info(i))) return false;
    }
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& image = doc.imageInfo(i);
        if (image.sourceImage || image.pendingRaster.has_value() ||
            ImageContainerChanged(image) || ImageContentTransformChanged(image)) return false;
    }
    return true;
}

bool HasDeclaredAttachedChildren(const ITextDocument& doc, size_t baseStackIndex) {
    for (size_t s = baseStackIndex + 1; s < doc.rawLayerCount(); ++s) {
        const auto raw = doc.rawLayerInfo(s);
        if (raw.section_type != psdtext::LayerSectionType::Content) break;
        if (raw.image_index && *raw.image_index < doc.imageLayerCount()) {
            if (doc.imageInfo(*raw.image_index).clipping == 0) break;
            return true;
        }
        if (raw.text_index && *raw.text_index < doc.layerCount()) {
            if (doc.info(*raw.text_index).clipping == 0) break;
            return true;
        }
        break;
    }
    return false;
}

LinkedLayerTargets CollectAttachedChildrenForBase(const ITextDocument& doc, size_t baseStackIndex) {
    LinkedLayerTargets linked;
    for (size_t s = baseStackIndex + 1; s < doc.rawLayerCount(); ++s) {
        const auto raw = doc.rawLayerInfo(s);
        if (raw.section_type != psdtext::LayerSectionType::Content) break;
        if (raw.image_index && *raw.image_index < doc.imageLayerCount()) {
            const auto& ii = doc.imageInfo(*raw.image_index);
            if (ii.clipping == 0) break;
            // Linked movement must never silently change a child whose own
            // capabilities reject container movement (locked, unsupported
            // structure, or non-transformable layer).
            if (!ii.adjustmentOrFill && doc.imageContainerTransformCapability(*raw.image_index))
                linked.imageIndices.push_back(*raw.image_index);
        } else if (raw.text_index && *raw.text_index < doc.layerCount()) {
            const auto& ti = doc.info(*raw.text_index);
            if (ti.clipping == 0) break;
            if (doc.textContainerTransformCapability(*raw.text_index))
                linked.textIndices.push_back(*raw.text_index);
        } else {
            break;
        }
    }
    return linked;
}

bool AttachedChildrenCanTransform(
    const ITextDocument& doc, size_t baseStackIndex, std::wstring* reason = nullptr) {
    for (size_t s = baseStackIndex + 1; s < doc.rawLayerCount(); ++s) {
        const auto raw = doc.rawLayerInfo(s);
        if (raw.section_type != psdtext::LayerSectionType::Content) break;
        if (raw.image_index && *raw.image_index < doc.imageLayerCount()) {
            const auto& ii = doc.imageInfo(*raw.image_index);
            if (ii.clipping == 0) break;
            const auto capability = doc.imageContainerTransformCapability(*raw.image_index);
            if (!capability) {
                if (reason) {
                    *reason = capability.reason.empty()
                        ? L"关联移动被拒绝：剪贴子图层当前不可变换。"
                        : (L"关联移动被拒绝：" + capability.reason);
                }
                return false;
            }
        } else if (raw.text_index && *raw.text_index < doc.layerCount()) {
            const auto& ti = doc.info(*raw.text_index);
            if (ti.clipping == 0) break;
            const auto capability = doc.textContainerTransformCapability(*raw.text_index);
            if (!capability) {
                if (reason) {
                    *reason = capability.reason.empty()
                        ? L"关联移动被拒绝：剪贴文字子图层当前不可移动。"
                        : (L"关联移动被拒绝：" + capability.reason);
                }
                return false;
            }
        } else {
            break;
        }
    }
    return true;
}

std::optional<size_t> FindClippingBaseStackIndex(const ITextDocument& doc, size_t stackIndex) {
    for (size_t s = stackIndex; s-- > 0;) {
        const auto raw = doc.rawLayerInfo(s);
        if (raw.section_type != psdtext::LayerSectionType::Content) break;
        if (raw.image_index && *raw.image_index < doc.imageLayerCount()) {
            const auto& ii = doc.imageInfo(*raw.image_index);
            if (ii.clipping == 0) return s;
        } else if (raw.text_index && *raw.text_index < doc.layerCount()) {
            const auto& ti = doc.info(*raw.text_index);
            if (ti.clipping == 0) return s;
        }
    }
    return std::nullopt;
}

std::wstring FindClippingBaseName(const ITextDocument& doc, size_t stackIndex) {
    if (const auto base = FindClippingBaseStackIndex(doc, stackIndex)) {
        const auto raw = doc.rawLayerInfo(*base);
        if (raw.image_index && *raw.image_index < doc.imageLayerCount())
            return doc.imageInfo(*raw.image_index).editedName;
        if (raw.text_index && *raw.text_index < doc.layerCount())
            return doc.info(*raw.text_index).editedName;
    }
    return L"";
}

void TranslateAttachedChildren(ITextDocument& doc, size_t baseStackIndex, double dx, double dy) {
    if (std::fabs(dx) < 1e-9 && std::fabs(dy) < 1e-9) return;
    const auto linked = CollectAttachedChildrenForBase(doc, baseStackIndex);
    for (size_t imgIdx : linked.imageIndices) {
        auto& child = doc.imageInfo(imgIdx);
        child.currentContainer.x += dx;
        child.currentContainer.y += dy;
        SyncImageBoundsFromContainer(child);
        if (child.containerMode != ContainerMode::Removed) child.containerMode = ContainerMode::Adjusted;
        child.pendingRaster.reset();
        child.dirty = true;
    }
    const int32_t idx = static_cast<int32_t>(std::lround(dx));
    const int32_t idy = static_cast<int32_t>(std::lround(dy));
    for (size_t txtIdx : linked.textIndices) {
        auto& child = doc.info(txtIdx);
        child.translationX = std::clamp<int32_t>(child.translationX + idx, -1000000, 1000000);
        child.translationY = std::clamp<int32_t>(child.translationY + idy, -1000000, 1000000);
        child.dirty = child.nameChanged || HasVisualTextChange(child);
    }
}

// Linked drags compute every child from the gesture baseline and the total
// floating displacement. Rounding each frame's delta accumulated one pixel of
// text drift per frame at fractional zooms; rounding only the baseline + total
// displacement makes the result independent of event cadence.
void TranslateAttachedChildrenFromBaseline(
    ITextDocument& doc, const ITextDocument& baseline, size_t baseStackIndex,
    double totalDx, double totalDy) {
    const auto linked = CollectAttachedChildrenForBase(baseline, baseStackIndex);
    for (size_t imgIdx : linked.imageIndices) {
        if (imgIdx >= doc.imageLayerCount() || imgIdx >= baseline.imageLayerCount()) continue;
        auto& child = doc.imageInfo(imgIdx);
        const auto& original = baseline.imageInfo(imgIdx);
        child.currentContainer = original.currentContainer;
        child.currentContainer.x = original.currentContainer.x + totalDx;
        child.currentContainer.y = original.currentContainer.y + totalDy;
        SyncImageBoundsFromContainer(child);
        if (child.containerMode != ContainerMode::Removed) child.containerMode = ContainerMode::Adjusted;
        child.pendingRaster.reset();
        child.dirty = true;
    }
    for (size_t txtIdx : linked.textIndices) {
        if (txtIdx >= doc.layerCount() || txtIdx >= baseline.layerCount()) continue;
        auto& child = doc.info(txtIdx);
        const auto& original = baseline.info(txtIdx);
        child.translationX = std::clamp<int32_t>(
            static_cast<int32_t>(std::lround(original.translationX + totalDx)), -1000000, 1000000);
        child.translationY = std::clamp<int32_t>(
            static_cast<int32_t>(std::lround(original.translationY + totalDy)), -1000000, 1000000);
        child.dirty = child.nameChanged || HasVisualTextChange(child);
    }
}

std::vector<UnifiedLayerRef> CollectGroupDescendantLayers(const UnifiedLayerRef& group) {
    std::vector<UnifiedLayerRef> descendants;
    if (!group.group) return descendants;
    bool found = false;
    for (const auto& ref : g_allUnifiedLayers) {
        if (!found) {
            if (ref.group && ref.stackIndex == group.stackIndex) found = true;
            continue;
        }
        if (ref.depth <= group.depth) break;
        if (ref.group) continue;
        descendants.push_back(ref);
    }
    return descendants;
}

bool GroupMoveCapability(const UnifiedLayerRef& group, std::wstring* reason) {
    if (!g_doc || !group.group) return false;
    const auto descendants = CollectGroupDescendantLayers(group);
    if (descendants.empty()) {
        if (reason) *reason = L"该组没有可通过统一事务移动的可编辑子图层。";
        return false;
    }
    for (const auto& child : descendants) {
        if (child.kind == UnifiedLayerKind::Text) {
            const auto cap = g_doc->textContainerTransformCapability(child.sourceIndex);
            if (!cap) {
                if (reason) *reason = L"分组整体移动被拒绝：" + cap.reason;
                return false;
            }
        } else if (child.kind == UnifiedLayerKind::Image) {
            const auto cap = g_doc->imageContainerTransformCapability(child.sourceIndex);
            if (!cap) {
                if (reason) *reason = L"分组整体移动被拒绝：" + cap.reason;
                return false;
            }
        } else {
            if (reason) *reason = L"分组内存在受保护或 Part 2 才能整体变换的只读结构，当前拒绝部分移动。";
            return false;
        }
    }
    return true;
}

void ShiftGroupDescendants(const UnifiedLayerRef& group, double dx, double dy) {
    if (!g_doc) return;
    for (const auto& child : CollectGroupDescendantLayers(group)) {
        if (child.kind == UnifiedLayerKind::Text) {
            auto& li = g_doc->info(child.sourceIndex);
            li.translationX = std::clamp<int32_t>(
                static_cast<int32_t>(static_cast<int64_t>(li.translationX) + std::llround(dx)),
                -1000000, 1000000);
            li.translationY = std::clamp<int32_t>(
                static_cast<int32_t>(static_cast<int64_t>(li.translationY) + std::llround(dy)),
                -1000000, 1000000);
            li.dirty = li.nameChanged || HasVisualTextChange(li);
        } else if (child.kind == UnifiedLayerKind::Image) {
            auto& ii = g_doc->imageInfo(child.sourceIndex);
            ii.currentContainer.x += dx;
            ii.currentContainer.y += dy;
            SyncImageBoundsFromContainer(ii);
            if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
            ii.pendingRaster.reset();
            ii.dirty = true;
        }
    }
}

void RelinkAttachedChildrenAfterContainerChange(
    ITextDocument& doc, size_t baseStackIndex,
    const LayerContainerState& oldC, const LayerContainerState& newC) {
    if (oldC.width <= 0.0 || oldC.height <= 0.0 || newC.width <= 0.0 || newC.height <= 0.0) return;
    const double sx = newC.width / oldC.width;
    const double sy = newC.height / oldC.height;
    const double dx = newC.x - oldC.x;
    const double dy = newC.y - oldC.y;
    const double drot = newC.rotation - oldC.rotation;
    if (std::fabs(sx - 1.0) < 1e-6 && std::fabs(sy - 1.0) < 1e-6 &&
        std::fabs(drot) < 1e-6) {
        TranslateAttachedChildren(doc, baseStackIndex, dx, dy);
        return;
    }
    const double oldCx = oldC.x + oldC.width * 0.5;
    const double oldCy = oldC.y + oldC.height * 0.5;
    const double newCx = newC.x + newC.width * 0.5;
    const double newCy = newC.y + newC.height * 0.5;
    const double rad = drot * 3.14159265358979323846 / 180.0;
    const double cs = std::cos(rad), sn = std::sin(rad);
    const auto linked = CollectAttachedChildrenForBase(doc, baseStackIndex);
    for (size_t imgIdx : linked.imageIndices) {
        auto& child = doc.imageInfo(imgIdx);
        const double childCx = child.currentContainer.x + child.currentContainer.width * 0.5;
        const double childCy = child.currentContainer.y + child.currentContainer.height * 0.5;
        const double lx = (childCx - oldCx) * sx;
        const double ly = (childCy - oldCy) * sy;
        const double rx = lx * cs - ly * sn;
        const double ry = lx * sn + ly * cs;
        const double newW = std::max(1.0, child.currentContainer.width * sx);
        const double newH = std::max(1.0, child.currentContainer.height * sy);
        child.currentContainer.x = newCx + rx - newW * 0.5;
        child.currentContainer.y = newCy + ry - newH * 0.5;
        child.currentContainer.width = newW;
        child.currentContainer.height = newH;
        child.currentContainer.rotation += drot;
        SyncImageBoundsFromContainer(child);
        if (child.containerMode != ContainerMode::Removed) child.containerMode = ContainerMode::Adjusted;
        child.pendingRaster.reset();
        child.dirty = true;
    }
    for (size_t txtIdx : linked.textIndices) {
        auto& child = doc.info(txtIdx);
        if (!child.originalBounds) continue;
        const auto& b = *child.originalBounds;
        const double tcx = (b[1] + b[3]) * 0.5 + child.translationX;
        const double tcy = (b[0] + b[2]) * 0.5 + child.translationY;
        const double lx = (tcx - oldCx) * sx;
        const double ly = (tcy - oldCy) * sy;
        const double rx = lx * cs - ly * sn;
        const double ry = lx * sn + ly * cs;
        child.translationX = std::clamp<int32_t>(
            std::lround(newCx + rx - (b[1] + b[3]) * 0.5), -1000000, 1000000);
        child.translationY = std::clamp<int32_t>(
            std::lround(newCy + ry - (b[0] + b[2]) * 0.5), -1000000, 1000000);
        child.dirty = child.nameChanged || HasVisualTextChange(child);
    }
}

bool PsdCanBrowse() noexcept {
    if (!g_doc) return false;
    switch (g_psdReadiness) {
        case PsdWorkspaceReadiness::ModelReady:
        case PsdWorkspaceReadiness::PreviewPending:
        case PsdWorkspaceReadiness::PreviewReady:
        case PsdWorkspaceReadiness::PreviewDegraded:
            return true;
        case PsdWorkspaceReadiness::Parsing:
        case PsdWorkspaceReadiness::Failed:
        case PsdWorkspaceReadiness::Closing:
            return false;
    }
    return false;
}

bool PsdCanMutate() noexcept {
    return g_doc && g_psdReadiness == PsdWorkspaceReadiness::PreviewReady &&
        g_psdDocumentViewportReady;
}

bool PsdPreviewPending() noexcept {
    return g_psdReadiness == PsdWorkspaceReadiness::PreviewPending;
}

// Read-only operation-level projection for Inspector/row action presentation
// and the Part 2 handoff. The existing per-operation capability methods and
// save gates remain the authority; this structure never grants an edit.
bool GroupMoveCapability(const UnifiedLayerRef& group, std::wstring* reason = nullptr);

struct PsdOperationCapabilities {
    bool canPreview = false;
    bool canCommitEdit = false;
    bool canSavePSD = false;
    bool canExportFlattened = false;
    std::wstring reason;
};

PsdOperationCapabilities DescribePsdLayerCapabilities(
    const ITextDocument& doc, const UnifiedLayerRef& ref) {
    PsdOperationCapabilities out{};
    const bool ready = PsdCanMutate();
    out.canPreview = ready;
    if (!ready) out.reason = L"当前没有已接纳的精确预览；浏览与画布缩放仍可用，编辑已暂停";
    bool editable = false;
    if (ref.kind == UnifiedLayerKind::Text && ref.sourceIndex < doc.layerCount()) {
        const auto visual = TextVisualEditCapability(doc, ref.sourceIndex);
        const auto move = doc.textContainerTransformCapability(ref.sourceIndex);
        editable = visual.supported || move.supported;
        if (!editable) out.reason = !visual.reason.empty() ? visual.reason : move.reason;
    } else if (ref.kind == UnifiedLayerKind::Image && ref.sourceIndex < doc.imageLayerCount()) {
        const auto source = doc.imageSourceReplacementCapability(ref.sourceIndex);
        const auto content = doc.imageContentTransformCapability(ref.sourceIndex);
        const auto container = doc.imageContainerTransformCapability(ref.sourceIndex);
        editable = source.supported || content.supported || container.supported;
        if (!editable) {
            out.reason = !source.reason.empty() ? source.reason :
                (!content.reason.empty() ? content.reason : container.reason);
        }
    } else if (ref.group) {
        std::wstring groupReason;
        editable = GroupMoveCapability(ref, &groupReason);
        if (!editable) out.reason = groupReason;
    } else if (out.reason.empty()) {
        out.reason = L"该图层是只读诊断/受限结构，当前不允许快速编辑";
    }
    out.canCommitEdit = ready && editable;
    out.canSavePSD = out.canCommitEdit && doc.supportsCompositeRefresh();
    out.canExportFlattened = ready && doc.supportsCompositeRefresh();
    if (!out.canCommitEdit && out.reason.empty()) out.reason = L"当前图层缺少安全可写能力";
    return out;
}

struct PsdOpenAsyncResult {
    fasticc::FileIdentityRecord openedIdentity{};
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    std::wstring path;
    PsdFileVersion sourceVersion{};
    std::shared_ptr<ITextDocument> document;
    std::vector<UnifiedLayerRef> unifiedLayers;
    psdtext::RgbRaster preview;
    std::wstring previewNote;
    std::uint16_t version = 0;
    std::uint16_t depth = 0;
    std::uint16_t colorMode = 0;
    std::wstring error;
};

struct PsdInitialPreviewAsyncResult {
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    std::wstring path;
    psdtext::RgbRaster preview;
    std::wstring previewNote;
};

std::atomic<std::uint64_t> g_psdOpenGeneration{1};
bool g_psdOpenBusy = false;
qiewer::psdedit::CompositePreviewDecoder g_compositePreviewDecoder;

struct PsdOpenAsyncJob {
    std::wstring path;
    HWND notify = nullptr;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    std::uint32_t previewEdge = IMAGE_PREVIEW_MAX_EDGE;
    qiewer::psdedit::CompositePreviewDecoder compositeDecoder;
};
enum class PsdOpenDeliveryFailureKind { OpenResult, InitialPreview };
struct PsdOpenDeliveryFailure {
    PsdOpenDeliveryFailureKind kind = PsdOpenDeliveryFailureKind::OpenResult;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    std::wstring path;
    std::wstring reason;
};
enum class PsdAsyncPostStatus { Posted, Stale, DeliveryFailed };

std::mutex g_psdOpenWorkerMutex;
std::condition_variable g_psdOpenWorkerCv;
std::optional<PsdOpenAsyncJob> g_psdOpenPendingJob;
std::optional<PsdOpenDeliveryFailure> g_psdOpenDeliveryFailure;
bool g_psdOpenWorkerStop = false;
std::thread g_psdOpenWorker;

struct PreviewAsyncJob {
    uint64_t generation = 0;
    PreviewOperation operation;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    HWND notifyWindow = nullptr;
    std::shared_ptr<ITextDocument> document;
    std::shared_ptr<const psdtext::RgbRaster> nativeBase;
    uint32_t previewMaxEdge = IMAGE_PREVIEW_MAX_EDGE;
    std::wstring path;
    qiewer::psdedit::CompositePreviewDecoder compositeDecoder;
};

struct PreviewAsyncFailure {
    uint64_t generation = 0;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    std::wstring reason;
};

struct PreviewAsyncResult {
    uint64_t generation = 0;
    PreviewOperationKind operationKind = PreviewOperationKind::None;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    bool exactReady = false;
    psdtext::RgbRaster exactPreview;
    std::vector<uint8_t> exactBgra;
    std::wstring exactNote;
    TextOverflowWarnings overflowWarnings;
    // When the interactive editor started from a bounded preview, the exact
    // worker hydrates the native merged composite off the UI thread and hands
    // it back for reuse by later edits.
    std::shared_ptr<const psdtext::RgbRaster> nativeBase;
};

std::atomic<uint64_t> g_previewGeneration{1};
// UI-owned projection of the last admitted exact preview. All identity checks
// must match; a draft change retires the generation before its debounce timer.
TextOverflowWarnings g_textOverflowWarnings;
uint64_t g_textOverflowGeneration = 0;
uint64_t g_textOverflowSession = 0;
uint64_t g_textOverflowDocument = 0;
uint64_t g_textOverflowRevision = 0;
std::mutex g_previewWorkerMutex;
std::condition_variable g_previewWorkerCv;
std::optional<PreviewAsyncJob> g_previewPendingJob;
std::optional<PreviewAsyncFailure> g_previewDeliveryFailure;
bool g_previewAsyncPending = false;
bool g_previewWorkerStop = false;
std::thread g_previewWorker;
// Controlled GUI self-test hooks. The pause is deliberately outside
// g_previewWorkerMutex so the close path can invalidate the generation while
// a producer is stopped immediately before the final stale check/post.
std::atomic_bool g_controlledPreviewPostPause{false};
std::atomic_bool g_controlledPreviewPostPaused{false};
std::atomic_bool g_controlledPreviewPostAccepted{false};

void StorePsdOpenDeliveryFailureLocked(
    const PsdOpenAsyncJob& job,
    PsdOpenDeliveryFailureKind kind,
    const wchar_t* reason) {
    PsdOpenDeliveryFailure failure;
    failure.kind = kind;
    failure.sessionGeneration = job.sessionGeneration;
    failure.documentGeneration = job.documentGeneration;
    failure.requestGeneration = job.requestGeneration;
    failure.revision = job.revision;
    failure.layer = job.layer;
    failure.path = job.path;
    failure.reason = reason ? reason : L"PSD 异步结果无法送达工作区。";
    g_psdOpenDeliveryFailure = std::move(failure);
}

void RecordPsdOpenDeliveryFailure(
    const PsdOpenAsyncJob& job,
    PsdOpenDeliveryFailureKind kind,
    const wchar_t* reason) {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration) return;
    StorePsdOpenDeliveryFailureLocked(job, kind, reason);
}

void StorePreviewDeliveryFailureLocked(const PreviewAsyncJob& job, const wchar_t* reason) {
    PreviewAsyncFailure failure;
    failure.generation = job.generation;
    failure.sessionGeneration = job.sessionGeneration;
    failure.documentGeneration = job.documentGeneration;
    failure.requestGeneration = job.requestGeneration;
    failure.revision = job.revision;
    failure.layer = job.layer;
    failure.reason = reason ? reason : L"PSD 精确预览任务失败。";
    g_previewDeliveryFailure = std::move(failure);
}

void RecordPreviewDeliveryFailure(const PreviewAsyncJob& job, const wchar_t* reason) {
    std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
    if (g_previewGeneration.load(std::memory_order_relaxed) != job.generation) return;
    StorePreviewDeliveryFailureLocked(job, reason);
}

std::wstring PsdMetricsContext(
    std::uint64_t sessionGeneration,
    std::uint64_t documentGeneration,
    std::uint64_t requestGeneration,
    int layer,
    std::uint64_t revision,
    const wchar_t* phase = nullptr) noexcept {
    if (!fasticc::PerformanceMetrics::Global().EventSinkEnabled()) return {};
    try {
        std::wstring context = L"session=" + std::to_wstring(sessionGeneration) +
            L" document=" + std::to_wstring(documentGeneration) +
            L" request=" + std::to_wstring(requestGeneration) +
            L" layer=" + std::to_wstring(layer) +
            L" revision=" + std::to_wstring(revision);
        if (phase && *phase) {
            context += L" phase=";
            context += phase;
        }
        return context;
    } catch (...) {
        // Diagnostic context must never change an editor operation's behavior.
        return {};
    }
}

std::wstring CurrentPsdMetricsContext(
    std::uint64_t requestGeneration, int layer = g_selectedLayer) noexcept {
    return PsdMetricsContext(
        g_sessionGeneration,
        g_documentGeneration,
        requestGeneration,
        layer,
        g_currentRevision);
}

std::wstring CurrentPsdMetricsContextWithBytes(
    std::uint64_t requestGeneration,
    int layer,
    std::uint64_t bytes) noexcept {
    if (!fasticc::PerformanceMetrics::Global().EventSinkEnabled()) return {};
    auto context = CurrentPsdMetricsContext(requestGeneration, layer);
    try {
        if (!context.empty()) context += L" ";
        if (g_doc) {
            context += L"dims=" + std::to_wstring(g_doc->documentWidth()) +
                L"x" + std::to_wstring(g_doc->documentHeight()) +
                L" layers=" + std::to_wstring(g_doc->rawLayerCount()) + L" ";
        }
        context += L"bytes=" + std::to_wstring(bytes);
        return context;
    } catch (...) {
        return {};
    }
}

void EmitPsdMetricsOutcome(
    fasticc::PerformanceStage stage,
    const std::wstring& context,
    const wchar_t* event) noexcept {
    fasticc::PerformanceMetrics::Global().EmitEvent(stage, context, event);
}

std::shared_ptr<ITextDocument> SnapshotPsdDocument(int layer = g_selectedLayer) {
    const auto context = CurrentPsdMetricsContext(
        g_previewGeneration.load(std::memory_order_relaxed), layer);
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdSnapshot, context);
    try {
        return g_doc ? g_doc->snapshot() : nullptr;
    } catch (const std::exception& error) {
        fasticc::AppendDiagnosticLog(L"PSD_SNAPSHOT", Utf8ToWide(error.what()));
    } catch (...) {
        fasticc::AppendDiagnosticLog(L"PSD_SNAPSHOT", L"Unknown snapshot failure");
    }
    return nullptr;
}

std::optional<RECT> CachedTextOverflowBounds(size_t layer) {
    if (!g_doc || layer >= g_doc->layerCount() ||
        !HasVisualTextChange(g_doc->info(layer)) ||
        g_textOverflowGeneration != g_previewGeneration.load(std::memory_order_relaxed) ||
        g_textOverflowSession != g_sessionGeneration ||
        g_textOverflowDocument != g_documentGeneration ||
        g_textOverflowRevision != g_currentRevision || layer >= g_textOverflowWarnings.size())
        return std::nullopt;
    return g_textOverflowWarnings[layer];
}

bool DocumentHasPendingImageReplacement(const ITextDocument& doc);
bool HasPendingImageReplacement();
bool DocumentHasPendingImagePreviewEdit(const ITextDocument& doc);
bool HasPendingImagePreviewEdit();
void CancelExactPreviewWork();
void QueueExactPreviewAsync();
void ScheduleExactPreviewAsync();
void StopPreviewWorker();

uint32_t CurrentPreviewBudgetEdge() {
    if (!g_imagePreview) return 1024;
    if (g_textEditPending) return IMAGE_INTERACTION_SOURCE_MAX_EDGE;
    RECT rc{};
    if (!GetClientRect(g_imagePreview, &rc)) return 1024;
    const uint32_t w = static_cast<uint32_t>(std::max<LONG>(1, rc.right - rc.left));
    const uint32_t h = static_cast<uint32_t>(std::max<LONG>(1, rc.bottom - rc.top));
    // Render only modestly above the physical preview control size. The old
    // fixed 1600-edge cache wasted 2-5x pixels in the normal editor layout.
    const uint32_t displayEdge = std::max(w, h);
    const uint64_t oversampled = (static_cast<uint64_t>(displayEdge) * 5u + 3u) / 4u;
    return static_cast<uint32_t>(std::clamp<uint64_t>(
        oversampled, IMAGE_PREVIEW_MIN_EDGE, IMAGE_PREVIEW_MAX_EDGE));
}

std::vector<size_t> SharedEmbeddedSmartObjectInstances(size_t index) {
    std::vector<size_t> out;
    if (!g_doc || index >= g_doc->imageLayerCount()) return out;
    const auto& src = g_doc->imageInfo(index);
    if (!src.smartObjectEmbedded || src.smartObjectId.empty()) {
        out.push_back(index);
        return out;
    }
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        const auto& ii = g_doc->imageInfo(i);
        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty() &&
            ii.smartObjectId == src.smartObjectId) {
            out.push_back(i);
        }
    }
    if (out.empty()) out.push_back(index);
    return out;
}

void PropagateSharedSmartObjectEditState(size_t sourceIndex, bool copySourceImage) {
    if (!copySourceImage || !g_doc || sourceIndex >= g_doc->imageLayerCount()) return;
    auto& src = g_doc->imageInfo(sourceIndex);
    if (!src.smartObjectEmbedded || src.smartObjectId.empty()) return;
    // Embedded Smart Objects share source contents, not placed-instance transforms.
    // Replace Contents therefore propagates only the decoded source/path metadata;
    // each instance keeps its own Cover/Contain, scale, offset, rotation and container.
    for (size_t i : SharedEmbeddedSmartObjectInstances(sourceIndex)) {
        if (i == sourceIndex) continue;
        auto& dst = g_doc->imageInfo(i);
        dst.sourceImage = src.sourceImage;
        dst.replacementPath = src.replacementPath;
        dst.sourceWidth = src.sourceWidth;
        dst.sourceHeight = src.sourceHeight;
        dst.pendingRaster.reset();
        dst.dirty = true;
    }
}

void PropagateSharedSmartObjectTransformFast(size_t sourceIndex) {
    // Placed-instance transforms are intentionally local. The source image may
    // be shared, but dragging/scaling/rotating one placed instance must not move
    // every other instance that points at the same embedded Smart Object.
    (void)sourceIndex;
}

size_t SharedEmbeddedSmartObjectInstanceCount(const ImageLayerUiInfo& ii) {
    if (!g_doc || !ii.smartObjectEmbedded || ii.smartObjectId.empty()) return 1;
    size_t count = 0;
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        const auto& other = g_doc->imageInfo(i);
        if (other.smartObjectEmbedded && !other.smartObjectId.empty() &&
            other.smartObjectId == ii.smartObjectId) ++count;
    }
    return std::max<size_t>(1, count);
}

uint16_t ReadBE16(const unsigned char* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

struct PsdHeader {
    uint16_t version = 0;
    uint16_t depth = 0;
    uint16_t colorMode = 0;
};

PsdHeader ReadPsdHeader(const std::wstring& path) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) {
        throw std::runtime_error("Cannot open PSD.");
    }
    unsigned char h[26]{};
    size_t n = fread(h, 1, sizeof(h), f);
    fclose(f);
    if (n != sizeof(h) || memcmp(h, "8BPS", 4) != 0) {
        throw std::runtime_error("Not a valid PSD/PSB header.");
    }
    PsdHeader out;
    out.version = ReadBE16(h + 4);
    out.depth = ReadBE16(h + 22);
    out.colorMode = ReadBE16(h + 24);
    if (out.version != 1 && out.version != 2) {
        throw std::runtime_error("Unsupported PSD/PSB version.");
    }
    return out;
}

void ClearDocumentUi() {
    CancelExactPreviewWork();
    g_canvasZoom = 1.0;
    g_clippingMoveMode = PsdClippingMoveMode::Independent;
    g_loadingUi = true;
    SendMessageW(g_layerList, LB_RESETCONTENT, 0, 0);
    g_unifiedLayers.clear();
    g_allUnifiedLayers.clear();
    ResetLayerViewState();
    SetWindowTextW(g_layerNameEdit, L"");
    SetWindowTextW(g_textEdit, L"");
    SendMessageW(g_fontCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    SetWindowTextW(g_fontCombo, L"");
    SetPsdDynamicLabelText(g_fontStatus, L"字体：—");
    if (g_fontSizeEdit) SetWindowTextW(g_fontSizeEdit, L"");
    SetPsdDynamicLabelText(g_layerFeatureStatus, L"图层特性：—");
    SetWindowTextW(g_imageNameEdit, L"");
    SetWindowTextW(g_imagePathEdit, L"");
    SetPsdDynamicLabelText(g_imageStatus, L"图像图层：—");
    SetWindowTextW(g_imageTransformStatus, L"缩放/位置：—");
    SendMessageW(g_imageFitCombo, CB_SETCURSEL, 0, 0);
    if (g_imageScaleTrack) SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
    g_imageNativeBasePreview = {};
    g_imageBasePreview = {};
    g_imageCompositedPreview = {};
    g_imagePreviewBgra.clear();
    g_imagePreviewSourceNote.clear();
    g_imageStackApproxNote.clear();
    g_previewFastInteraction = false;
    g_previewGpuLive = false;
    g_previewDragging = false;
    KillImagePreviewSettleTimer(g_hwnd);
    InvalidateFastInteractionBackdrop();
    ReleasePreviewD2DTarget();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, TRUE);
    g_fontSearchName.clear();
    SetFontSearchButtonsEnabled(false);
    SetPsdDynamicLabelText(g_infoLabel, L"把 PSD / PSB 拖进窗口");
    EnableWindow(g_layerNameEdit, FALSE);
    EnableWindow(g_textEdit, FALSE);
    EnableWindow(g_fontCombo, FALSE);
    if (g_fontSizeEdit) EnableWindow(g_fontSizeEdit, FALSE);
    if (g_fontSizeMinusButton) EnableWindow(g_fontSizeMinusButton, FALSE);
    if (g_fontSizePlusButton) EnableWindow(g_fontSizePlusButton, FALSE);
    EnableWindow(g_imageNameEdit, FALSE);
    EnableWindow(g_imageChooseButton, FALSE);
    EnableWindow(g_imageFitCombo, FALSE);
    EnableWindow(g_imageScaleTrack, FALSE);
    EnableWindow(g_imageResetButton, FALSE);
    EnableWindow(g_imageExportButton, FALSE);
    EnableWindow(g_saveButton, FALSE);
    if (g_saveOriginalButton) EnableWindow(g_saveOriginalButton, FALSE);
    if (g_dirtyStatus) SetWindowTextW(g_dirtyStatus, L"未修改");
    g_selectedLayer = -1;
    g_selectedImageLayer = -1;
    g_loadingUi = false;
}

void PopulateFontCombo() {
    SendMessageW(g_fontCombo, CB_RESETCONTENT, 0, 0);
    for (const auto& f : g_fonts) {
        std::wstring row = f.display;
        if (_wcsicmp(f.display.c_str(), f.postscript.c_str()) != 0) {
            row += L"  [" + f.postscript + L"]";
        }
        LRESULT idx = SendMessageW(g_fontCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (idx >= 0) SendMessageW(g_fontCombo, CB_SETITEMDATA, idx, static_cast<LPARAM>(&f - g_fonts.data()));
    }
}

void PopulateFontComboFiltered(const std::wstring& query) {
    if (!g_fontCatalogReady) return;
    std::wstring selectedPs;
    if (g_doc && g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        if (li.fontChanged && li.chosenFontPs) selectedPs = *li.chosenFontPs;
        else if (li.originalFonts.size() == 1) selectedPs = li.originalFonts.front();
    }

    std::unordered_set<size_t> psdFontIndices;
    if (g_doc) {
        for (size_t layer = 0; layer < g_doc->layerCount(); ++layer) {
            const auto& li = g_doc->info(layer);
            for (const auto& ps : li.originalFonts) {
                if (auto idx = FindInstalledFontIndex(ps)) psdFontIndices.insert(*idx);
            }
            if (li.chosenFontPs) {
                if (auto idx = FindInstalledFontIndex(*li.chosenFontPs)) psdFontIndices.insert(*idx);
            }
        }
    }
    std::unordered_map<size_t, size_t> recentRank;
    for (size_t rank = 0; rank < g_recentFontPs.size(); ++rank) {
        if (auto idx = FindInstalledFontIndex(g_recentFontPs[rank]); !idx) continue;
        else if (!recentRank.count(*idx)) recentRank.emplace(*idx, rank);
    }

    const std::wstring q = Lower(query);
    std::vector<size_t> indices;
    indices.reserve(g_fonts.size());
    for (size_t i = 0; i < g_fonts.size(); ++i) {
        const auto& f = g_fonts[i];
        if (!q.empty()) {
            std::wstring hay = Lower(f.display + L" " + f.postscript + L" " + f.family);
            if (hay.find(q) == std::wstring::npos) continue;
        }
        indices.push_back(i);
    }
    std::stable_sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
        const bool aPsd = psdFontIndices.count(a) != 0;
        const bool bPsd = psdFontIndices.count(b) != 0;
        if (aPsd != bPsd) return aPsd > bPsd;
        const auto ar = recentRank.find(a);
        const auto br = recentRank.find(b);
        const bool aRecent = ar != recentRank.end();
        const bool bRecent = br != recentRank.end();
        if (aRecent != bRecent) return aRecent > bRecent;
        if (aRecent && bRecent && ar->second != br->second) return ar->second < br->second;
        return _wcsicmp(g_fonts[a].display.c_str(), g_fonts[b].display.c_str()) < 0;
    });

    g_loadingUi = true;
    SendMessageW(g_fontCombo, CB_RESETCONTENT, 0, 0);
    for (size_t i : indices) {
        const auto& f = g_fonts[i];
        std::wstring row;
        if (psdFontIndices.count(i)) row += L"[PSD] ";
        else if (recentRank.count(i)) row += L"[最近] ";
        row += f.display;
        if (_wcsicmp(f.display.c_str(), f.postscript.c_str()) != 0) row += L"  [" + f.postscript + L"]";
        LRESULT idx = SendMessageW(g_fontCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (idx >= 0) SendMessageW(g_fontCombo, CB_SETITEMDATA, idx, static_cast<LPARAM>(i));
    }
    g_loadingUi = false;
    if (!selectedPs.empty()) SelectFontInCombo(selectedPs);
}

std::wstring FormatFontSize(double value) {
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.2f", value);
    std::wstring out = buffer;
    while (out.size() > 1 && out.back() == L'0') out.pop_back();
    if (!out.empty() && out.back() == L'.') out.pop_back();
    return out;
}

bool ParseFontSizeText(const std::wstring& text, double& out) {
    if (text.empty()) return false;
    wchar_t* tail = nullptr;
    const double value = std::wcstod(text.c_str(), &tail);
    if (tail == text.c_str() || (tail && *tail != L'\0') || !std::isfinite(value) ||
        value <= 0.0 || value > 10000.0) return false;
    out = value;
    return true;
}

void RecomputeTextLayerDirty(LayerInfo& li) {
    li.fontSizeChanged = std::fabs(li.editedFontSize - li.originalFontSize) > 1e-6;
    li.colorChanged =
        std::fabs(li.editedFillR - li.originalFillR) > 1e-6 ||
        std::fabs(li.editedFillG - li.originalFillG) > 1e-6 ||
        std::fabs(li.editedFillB - li.originalFillB) > 1e-6;
    li.alignmentChanged = li.editedJustification != li.originalJustification;
    li.dirty = li.nameChanged || HasVisualTextChange(li);
}

void ApplySelectedFontSize(double value, bool updateControl) {
    if (!g_doc || g_selectedLayer < 0 || !std::isfinite(value)) return;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdTextInput,
        CurrentPsdMetricsContext(
            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
    value = std::clamp(value, 0.1, 10000.0);
    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    if (std::fabs(li.editedFontSize - value) <= 1e-6) return;
    if (!BeginPendingTextEdit()) return;
    li.editedFontSize = value;
    RecomputeTextLayerDirty(li);
    if (updateControl && g_fontSizeEdit) {
        g_loadingUi = true;
        const auto text = FormatFontSize(value);
        SetWindowTextW(g_fontSizeEdit, text.c_str());
        g_loadingUi = false;
    }
    RefreshUnifiedLayerRow(UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
    UpdateDirtyStatus();
    RefreshTextOverflowWarningUi();
    ScheduleExactPreviewAsync();
}

void StoreCurrentLayerEdits() {
    if (!PsdCanMutate() || g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return;

    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));

    std::wstring nowName = GetWindowTextString(g_layerNameEdit);
    if (nowName != li.editedName) {
        li.editedName = nowName;
        li.nameChanged = li.editedName != li.originalName;
        li.dirty = li.dirty || li.nameChanged;
    }

    std::wstring now = EditControlToPsdText(GetWindowTextString(g_textEdit));
    const bool canStoreVisual = g_fontCatalogReady &&
        TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer));
    if (canStoreVisual && now != li.editedText) {
        li.editedText = now;
        li.dirty = true;
    }

    if (canStoreVisual && g_fontSizeEdit) {
        const std::wstring fontSizeText = GetWindowTextString(g_fontSizeEdit);
        // The inspector intentionally formats the native PSD value for
        // display. Preserve the full value when the control still contains
        // that display representation; otherwise a layer-name-only edit on a
        // document such as 257.60999pt would become a synthetic 257.61pt
        // visual edit during the save preflight. A genuinely changed control
        // is still parsed below and remains subject to the normal dirty/guard
        // checks.
        const bool representsCurrentValue =
            fontSizeText == FormatFontSize(li.editedFontSize) ||
            (!li.fontSizeChanged && fontSizeText == FormatFontSize(li.originalFontSize));
        if (!representsCurrentValue) {
            double fontSize = 0.0;
            if (ParseFontSizeText(fontSizeText, fontSize)) {
                li.editedFontSize = fontSize;
            }
        }
    }

    // IMPORTANT: Never infer a font edit from the combo's current selection here.
    // Loading a PSD may resolve its original font alias to a different Windows
    // PostScript spelling for preview/rasterization. That is display state, not
    // user intent. Only CBN_SELCHANGE is allowed to set fontChanged.
    RecomputeTextLayerDirty(li);
}

void SetFontSearchButtonsEnabled(bool enabled) {
    EnableWindow(g_fontAdobeButton, enabled ? TRUE : FALSE);
    EnableWindow(g_fontGoogleButton, enabled ? TRUE : FALSE);
    EnableWindow(g_fontWebButton, enabled ? TRUE : FALSE);
}

std::wstring BuildLayerFeatureSummary(const LayerInfo& li) {
    std::vector<std::wstring> parts;
    if (li.protectionFlags & 0x80000000u) parts.push_back(L"完全锁定");
    else {
        if (li.protectionFlags & 0x01u) parts.push_back(L"透明度锁定");
        if (li.protectionFlags & 0x02u) parts.push_back(L"复合内容锁定");
        if (li.protectionFlags & 0x04u) parts.push_back(L"位置锁定");
    }
    parts.push_back(li.paragraphText ? L"段落文字/自动换行" : L"点文字");
    if (li.hasLayerEffects) {
        std::wstring fx = L"图层效果已保留";
        if (!li.layerEffectNames.empty()) {
            fx += L":";
            for (size_t i = 0; i < li.layerEffectNames.size(); ++i) {
                if (i) fx += L"/";
                fx += li.layerEffectNames[i];
            }
        }
        parts.push_back(std::move(fx));
    }
    if (li.hasPixelMask) parts.push_back(L"像素蒙版已保留");
    if (li.hasVectorMask) parts.push_back(L"矢量蒙版已保留");
    if (li.opacity != 255) parts.push_back(L"图层不透明度");
    if (li.blendMode != "norm") parts.push_back(L"混合模式:" + Utf8ToWide(li.blendMode));
    if (li.clipping != 0) parts.push_back(L"剪贴层");
    if (li.multipleFonts) parts.push_back(L"多字体");
    if (li.multipleStyleRuns) parts.push_back(L"多字符样式段(可改文字，按首段样式重排)");
    if (li.multipleParagraphRuns) parts.push_back(L"多段落样式(可改文字/移动)");
    if (li.advancedTextStyle) parts.push_back(L"高级文字几何样式(安全保留/暂不重画)");
    if (li.pathText) parts.push_back(L"路径文字(暂不栅格化)");
    if (li.verticalText) parts.push_back(L"竖排(暂不栅格化)");
    if (li.warpedText) parts.push_back(L"文字变形(暂不栅格化)");
    if (li.rotatedOrSkewed) parts.push_back(L"旋转/斜切/翻转(暂不栅格化)");
    else if (li.nontrivialTransform) parts.push_back(L"轴向缩放(支持)");

    std::wstring out = L"图层特性：";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += L" · ";
        out += parts[i];
    }
    return out;
}

void UpdateFontStatusForLayer(const LayerInfo& li) {
    g_fontSearchName.clear();
    SetFontSearchButtonsEnabled(false);

    if (li.originalFonts.size() > 1 && !li.fontChanged) {
        size_t missing = 0;
        for (const auto& f : li.originalFonts) if (!IsFontInstalled(f)) ++missing;
        std::wstring status = L"字体：多个实际字体";
        if (missing == 0) status += L"，均已安装";
        else status += L"，Windows 未确认 " + std::to_wstring(missing) + L" 个";
        status += L"；改文字/字体时按当前首选字体重排";
        SetPsdDynamicLabelText(g_fontStatus, status);
        return;
    }

    std::wstring effectivePs;
    if (li.fontChanged && li.chosenFontPs.has_value()) effectivePs = *li.chosenFontPs;
    else if (li.originalFonts.size() == 1) effectivePs = li.originalFonts.front();

    if (effectivePs.empty()) {
        SetPsdDynamicLabelText(g_fontStatus, L"字体：PSD 未返回可识别字体");
        return;
    }

    auto index = FindInstalledFontIndex(effectivePs);
    if (!index) {
        g_fontSearchName = HumanizePostScriptName(effectivePs);
        SetFontSearchButtonsEnabled(true);
        const std::wstring status =
            L"⚠ 字体未在 Windows 确认：" + g_fontSearchName +
            L"  [PSD PostScript: " + effectivePs + L"]";
        SetPsdDynamicLabelText(g_fontStatus, status);
        return;
    }

    const auto& installed = g_fonts[*index];
    g_fontSearchName = installed.display.empty() ? HumanizePostScriptName(effectivePs) : installed.display;
    const GlyphCoverage coverage = AnalyzeGlyphCoverage(*index, li.editedText);

    std::wstring status = L"字体：" + g_fontSearchName;
    if (_wcsicmp(installed.postscript.c_str(), effectivePs.c_str()) != 0) {
        status += L"  [PSD: " + effectivePs + L"]";
    }
    if (!coverage.faceAvailable) {
        status += L" · ⚠ 无法创建字体 face";
        SetFontSearchButtonsEnabled(true);
    } else if (!coverage.missingCodepoints.empty()) {
        status += L" · ⚠ 当前文字缺 " + std::to_wstring(coverage.missingCodepoints.size()) +
                  L" 个字形：" + MissingGlyphPreview(coverage.missingCodepoints);
        SetFontSearchButtonsEnabled(true);
    } else {
        status += L" · ✓ 当前文字全部有字形";
    }
    if (coverage.cjkUnifiedIdeographCount == 0) {
        status += L" · ⚠ 中文：不支持";
    } else {
        status += L" · 中文：支持（基础汉字 cmap " +
                  std::to_wstring(coverage.cjkUnifiedIdeographCount) + L"）";
    }
    SetPsdDynamicLabelText(g_fontStatus, status);
}

void SelectFontInCombo(const std::wstring& ps) {
    SendMessageW(g_fontCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    auto resolved = FindInstalledPostScript(ps);
    auto it = resolved ? g_fontIndexLower.find(Lower(*resolved)) : g_fontIndexLower.end();
    if (it == g_fontIndexLower.end()) {
        SetWindowTextW(g_fontCombo, ps.c_str());
        return;
    }
    size_t wantedIndex = it->second;
    int count = static_cast<int>(SendMessageW(g_fontCombo, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        LRESULT data = SendMessageW(g_fontCombo, CB_GETITEMDATA, i, 0);
        if (data >= 0 && static_cast<size_t>(data) == wantedIndex) {
            SendMessageW(g_fontCombo, CB_SETCURSEL, i, 0);
            return;
        }
    }
}

void LoadLayerIntoUi(int idx) {
    if (!g_doc || idx < 0 || static_cast<size_t>(idx) >= g_doc->layerCount()) return;

    // A selection never waits for DirectWrite's system collection enumeration.
    if (!g_fontCatalogReady) {
        if (PollFontCatalog()) PopulateFontCombo();
        else StartFontCatalogLoad(g_hwnd);
    }
    if (g_fontCatalogReady && g_hwnd) KillTimer(g_hwnd, IDT_PSD_FONT_CATALOG);

    g_loadingUi = true;
    g_selectedLayer = idx;
    g_selectedImageLayer = -1;
    auto& li = g_doc->info(static_cast<size_t>(idx));
    SetWindowTextW(g_layerNameEdit, li.editedName.c_str());
    {
        const std::wstring editText = PsdTextToEditControl(li.editedText);
        SetWindowTextW(g_textEdit, editText.c_str());
    }
    if (g_fontSizeEdit) {
        const auto sizeText = FormatFontSize(li.editedFontSize);
        SetWindowTextW(g_fontSizeEdit, sizeText.c_str());
    }
    if (li.originalBounds) {
        const auto& b = *li.originalBounds;
        SetDoubleControl(g_containerXEdit, static_cast<double>(b[1] + li.translationX));
        SetDoubleControl(g_containerYEdit, static_cast<double>(b[0] + li.translationY));
        SetDoubleControl(g_containerWEdit, static_cast<double>(b[3] - b[1]));
        SetDoubleControl(g_containerHEdit, static_cast<double>(b[2] - b[0]));
        SetDoubleControl(g_containerRotationEdit, 0.0);
    }
    // Text vector geometry scaling is intentionally gated off until native
    // write-back exists. These shared transform fields remain read-only.
    for (HWND field : {g_containerXEdit, g_containerYEdit, g_containerWEdit,
                       g_containerHEdit, g_containerRotationEdit}) {
        if (field) SendMessageW(field, EM_SETREADONLY, TRUE, 0);
    }
    if (g_textAlignCombo) {
        int align = li.editedJustification == 1 ? 2 : (li.editedJustification == 2 ? 1 : 0);
        SendMessageW(g_textAlignCombo, CB_SETCURSEL, align, 0);
    }

    if (li.fontChanged && li.chosenFontPs.has_value()) {
        SelectFontInCombo(*li.chosenFontPs);
    } else if (li.originalFonts.size() == 1) {
        SelectFontInCombo(li.originalFonts[0]);
    } else {
        SendMessageW(g_fontCombo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
        SetWindowTextW(g_fontCombo, li.originalFonts.size() > 1 ? L"(多个字体)" : L"");
    }

    if (!g_fontCatalogReady) {
        SetPsdDynamicLabelText(g_fontStatus, g_fontCatalogFailed
            ? L"字体目录不可用：文字像素修改暂不可用，请重新打开编辑器重试。"
            : L"正在后台加载系统字体；可以浏览图层。" );
        g_fontSearchName.clear();
        SetFontSearchButtonsEnabled(false);
    } else {
        UpdateFontStatusForLayer(li);
    }
    const auto capability = TextVisualEditCapability(*g_doc, static_cast<size_t>(idx));
    std::wstring featureSummary = BuildLayerFeatureSummary(li);
    if (!capability) featureSummary += L" · 内容：" + capability.reason;
    const auto moveCapability = g_doc->textContainerTransformCapability(static_cast<size_t>(idx));
    if (!moveCapability) featureSummary += L" · 移动：" + moveCapability.reason;
    else {
        const size_t moveIndex = static_cast<size_t>(idx);
        RequestTextMoveProxy(moveIndex);
        if (!TextMoveProxyCurrent(moveIndex))
            featureSummary += L" · 正在后台验证文字移动预览";
        else if (!g_textMoveProxy)
            featureSummary += L" · 移动：原始合成验证失败，需使用 Photoshop";
        else
            featureSummary += L" · 可移动文字（拖动像素预览；松开后精确合成）";
    }
    if (!PsdTextGeometryScaleEnabled()) {
        featureSummary += L" · 缩放/W/H：textGeometryScale 未开放，当前只读（缺少经验证的原生矢量几何写回）";
    }
    {
        UnifiedLayerRef capabilityRef;
        capabilityRef.kind = UnifiedLayerKind::Text;
        capabilityRef.sourceIndex = static_cast<size_t>(idx);
        capabilityRef.stackIndex = li.stackIndex;
        const auto projected = DescribePsdLayerCapabilities(*g_doc, capabilityRef);
        featureSummary += std::wstring(L" · 能力：预览") + (projected.canPreview ? L"✓" : L"—") +
            L" / 提交" + (projected.canCommitEdit ? L"✓" : L"—") +
            L" / 保存" + (projected.canSavePSD ? L"✓" : L"—") +
            L" / 导出" + (projected.canExportFlattened ? L"✓" : L"—");
        if (!projected.reason.empty() && !projected.canCommitEdit) featureSummary += L"（" + projected.reason + L"）";
    }
    SetPsdDynamicLabelText(g_layerFeatureStatus, featureSummary);
    const BOOL canEdit = PsdCanMutate() ? TRUE : FALSE;
    const BOOL visualEdit = canEdit && g_fontCatalogReady && capability;
    EnableWindow(g_layerNameEdit, canEdit);
    EnableWindow(g_textEdit, visualEdit);
    EnableWindow(g_fontSearchEdit, visualEdit);
    EnableWindow(g_fontCombo, visualEdit);
    if (g_fontSizeEdit) EnableWindow(g_fontSizeEdit, visualEdit);
    if (g_fontSizeMinusButton) EnableWindow(g_fontSizeMinusButton, visualEdit);
    if (g_fontSizePlusButton) EnableWindow(g_fontSizePlusButton, visualEdit);
    if (g_textColorButton) EnableWindow(g_textColorButton, visualEdit);
    if (g_textAlignCombo) EnableWindow(g_textAlignCombo, visualEdit);
    if (g_replaceEdit) EnableWindow(g_replaceEdit, visualEdit);
    if (g_replaceCurrentButton) EnableWindow(g_replaceCurrentButton, visualEdit);
    if (g_replaceAllButton) EnableWindow(g_replaceAllButton, visualEdit);
    if (g_renderToImageButton) EnableWindow(g_renderToImageButton, canEdit);
    if (!canEdit) SetFontSearchButtonsEnabled(false);
    EnableWindow(g_saveButton, canEdit);
    g_loadingUi = false;
    RefreshTextOverflowWarningUi();
    UpdateDirtyStatus();
}


void RefreshTextOverflowWarningUi() {
    if (!g_doc || g_selectedLayer < 0 || static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return;
    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    std::wstring originalPreview = li.originalText;
    std::replace(originalPreview.begin(), originalPreview.end(), L'\r', L' ');
    std::replace(originalPreview.begin(), originalPreview.end(), L'\n', L' ');
    if (originalPreview.size() > 28) originalPreview = originalPreview.substr(0, 28) + L"…";
    std::wstring label = L"原文字：" + originalPreview;
    if (CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) label += L"  ·  超出原框";
    SetPsdDynamicLabelText(g_textContentLabel, label);
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

std::wstring BuildUnifiedLayerRow(const UnifiedLayerRef& ref) {
    if (!g_doc) return {};
    std::wstring row(ref.depth * 2u, L' ');
    bool visible = true;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        visible = li.visible;
        row += L"[文字] ";
        row += li.editedName.empty() ? L"(未命名文字层)" : li.editedName;
        std::wstring preview = li.editedText;
        std::replace(preview.begin(), preview.end(), L'\r', L' ');
        std::replace(preview.begin(), preview.end(), L'\n', L' ');
        if (preview.size() > 22) preview = preview.substr(0, 22) + L"…";
        if (!preview.empty()) row += L"    " + preview;
        if (li.protectionFlags) row += L" [受保护]";
        if (!TextVisualEditCapability(*g_doc, ref.sourceIndex))
            row += L" [文字只读]";
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        visible = ii.visible;
        if (ii.smartObjectEmbedded && g_doc->imageSourceReplacementCapability(ref.sourceIndex)) {
            const size_t sharedCount = SharedEmbeddedSmartObjectInstanceCount(ii);
            row += sharedCount > 1
                ? (L"[智能对象×" + std::to_wstring(sharedCount) + L"] ")
                : L"[智能对象] ";
        } else if (ii.smartObjectExternal) {
            row += L"[链接智能对象] ";
        } else if (ii.smartObject) {
            row += L"[智能对象] ";
        } else {
            row += L"[图像] ";
        }
        row += ii.editedName.empty() ? L"(未命名图层)" : ii.editedName;
        if (ii.sourceImage) row += L"  [已替换]";
        if (ii.protectionFlags) row += L" [受保护]";
    } else {
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        visible = raw.visible;
        if (ref.group) {
            row += L"[组] ";
        } else if (raw.adjustment_or_fill) {
            row += L"[调整] ";
        } else if (raw.smart_object) {
            row += L"[智能对象] ";
        } else {
            row += L"[图层] ";
        }
        row += raw.name_utf8.empty() ? L"(未命名图层)" : Utf8ToWide(raw.name_utf8);
        if (!ref.group) row += L"  [只读]";
    }
    const auto alias = g_layerAliases.find(ref.stackIndex);
    if (alias != g_layerAliases.end()) row = alias->second + L"  |  " + row;
    const auto target = g_quickTargetOverrides.find(ref.stackIndex);
    if (target != g_quickTargetOverrides.end()) row += target->second ? L" [常用]" : L" [已排除]";
    if (g_revealedLayerStack == ref.stackIndex) row += L" [定位]";
    if (ref.kind == UnifiedLayerKind::Text && ref.sourceIndex < g_doc->layerCount() &&
        g_doc->info(ref.sourceIndex).clipping != 0) {
        row += L"  [剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex) + L"]";
    } else if (ref.kind == UnifiedLayerKind::Image && ref.sourceIndex < g_doc->imageLayerCount() &&
               g_doc->imageInfo(ref.sourceIndex).clipping != 0) {
        row += L"  [剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex) + L"]";
    } else if (ref.kind == UnifiedLayerKind::Other && !ref.group &&
               ref.sourceIndex < g_doc->rawLayerCount() &&
               g_doc->rawLayerInfo(ref.sourceIndex).clipping != 0) {
        row += L"  [剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex) + L"]";
    }
    return std::wstring(visible ? L"● " : L"○ ") + row;
}

std::wstring UnifiedLayerPrimaryName(const UnifiedLayerRef& ref) {
    if (!g_doc) return {};
    std::wstring name;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        name = li.editedName.empty() ? L"(未命名文字层)" : li.editedName;
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        name = ii.editedName.empty() ? L"(未命名图层)" : ii.editedName;
    } else {
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        name = raw.name_utf8.empty() ? L"(未命名图层)" : Utf8ToWide(raw.name_utf8);
    }
    const auto alias = g_layerAliases.find(ref.stackIndex);
    if (alias != g_layerAliases.end() && !alias->second.empty()) name = alias->second + L"  |  " + name;
    return name;
}

std::wstring UnifiedLayerDetailLine(const UnifiedLayerRef& ref) {
    if (!g_doc) return {};
    std::wstring detail;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        detail = L"文字";
        if (li.hasLayerEffects) detail += L" · fx";
        if (li.hasPixelMask) detail += L" · 像素蒙版";
        if (li.hasVectorMask) detail += L" · 矢量蒙版";
        if (li.protectionFlags) detail += L" · 受保护";
        if (li.clipping != 0) detail += L"  ↳ 剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex);
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        detail = ii.smartObject ? L"智能对象" : (ii.adjustmentOrFill ? L"调整/填充" : L"像素图层");
        if (ii.opacity != 255) detail += L" · " + std::to_wstring((ii.opacity * 100u + 127u) / 255u) + L"%";
        if (ii.blendMode != "norm") detail += L" · " + Utf8ToWide(ii.blendMode);
        if (ii.hasLayerEffects) detail += L" · fx";
        if (ii.hasPixelMask) detail += L" · 像素蒙版";
        if (ii.hasVectorMask) detail += L" · 矢量蒙版";
        if (ii.protectionFlags) detail += L" · 受保护";
        if (ii.clipping != 0) detail += L"  ↳ 剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex);
    } else {
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        if (ref.group) detail = L"图层组";
        else if (raw.image_index && *raw.image_index < g_doc->imageLayerCount() &&
                 g_doc->imageInfo(*raw.image_index).shapeLayer) detail = L"矢量形状";
        else if (raw.adjustment_or_fill) detail = L"调整/填充";
        else if (raw.smart_object) detail = L"智能对象";
        else detail = L"图层";
        if (raw.has_layer_effects) detail += L" · fx";
        if (raw.has_pixel_mask) detail += L" · 像素蒙版";
        if (raw.has_vector_mask) detail += L" · 矢量蒙版";
        if (raw.protection_flags) detail += L" · 受保护";
        if (!ref.group) detail += L" · 只读";
        if (raw.clipping != 0) detail += L"  ↳ 剪贴到：" + FindClippingBaseName(*g_doc, ref.stackIndex);
    }
    const auto target = g_quickTargetOverrides.find(ref.stackIndex);
    if (target != g_quickTargetOverrides.end()) detail += target->second ? L" · 常用" : L" · 已排除";
    if (g_revealedLayerStack == ref.stackIndex) detail += L" · 定位";
    return detail;
}

bool UnifiedLayerRowVisible(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).visible;
    if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).visible;
    return g_doc->rawLayerInfo(ref.sourceIndex).visible;
}

bool UnifiedLayerIsClippingChild(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).clipping != 0;
    if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).clipping != 0;
    return g_doc->rawLayerInfo(ref.sourceIndex).clipping != 0;
}

bool UnifiedLayerRowRelatedToSelection(const UnifiedLayerRef& ref) {
    if (!g_doc) return false;
    std::optional<UnifiedLayerRef> selected;
    if (g_layerList) {
        const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
        if (selectedRow >= 0 && static_cast<size_t>(selectedRow) < g_unifiedLayers.size())
            selected = g_unifiedLayers[static_cast<size_t>(selectedRow)];
    }
    if (!selected || (ref.kind == selected->kind && ref.sourceIndex == selected->sourceIndex))
        return false;
    if (UnifiedLayerIsClippingChild(*selected)) {
        const auto base = FindClippingBaseStackIndex(*g_doc, selected->stackIndex);
        return base && ref.stackIndex == *base;
    }
    if (HasDeclaredAttachedChildren(*g_doc, selected->stackIndex)) {
        for (size_t s = selected->stackIndex + 1; s < g_doc->rawLayerCount(); ++s) {
            const auto raw = g_doc->rawLayerInfo(s);
            if (raw.section_type != psdtext::LayerSectionType::Content) break;
            bool clipping = false;
            if (raw.image_index && *raw.image_index < g_doc->imageLayerCount())
                clipping = g_doc->imageInfo(*raw.image_index).clipping != 0;
            else if (raw.text_index && *raw.text_index < g_doc->layerCount())
                clipping = g_doc->info(*raw.text_index).clipping != 0;
            if (!clipping) break;
            if (ref.stackIndex == s) return true;
        }
    }
    return false;
}

enum class PsdLayerRowAction : uint8_t {
    None,
    EditContent,
    ReplaceContent,
    ReplaceSource,
    Move,
    Scale,
    Reset,
    Import,
};

std::wstring PsdLayerActionLabel(PsdLayerRowAction action) {
    switch (action) {
        case PsdLayerRowAction::EditContent: return L"改内容";
        case PsdLayerRowAction::ReplaceContent: return L"替换";
        case PsdLayerRowAction::ReplaceSource: return L"替换源";
        case PsdLayerRowAction::Move: return L"移动";
        case PsdLayerRowAction::Scale: return L"缩放";
        case PsdLayerRowAction::Reset: return L"复位";
        case PsdLayerRowAction::Import: return L"导入…";
        default: return {};
    }
}

std::wstring PsdLayerActionDisabledReason(const UnifiedLayerRef& ref, PsdLayerRowAction action) {
    if (!g_doc) return L"没有打开的 PSD 文档";
    if (!PsdCanMutate()) return L"当前没有可信的精确预览；浏览与画布缩放仍可用，编辑已暂停";
    if (action == PsdLayerRowAction::EditContent) {
        if (ref.kind != UnifiedLayerKind::Text) return L"只有文字图层支持内容编辑";
        const auto cap = TextVisualEditCapability(*g_doc, ref.sourceIndex);
        return cap ? (g_fontCatalogReady ? std::wstring{} : L"系统字体目录尚未就绪") : cap.reason;
    }
    if (action == PsdLayerRowAction::ReplaceContent || action == PsdLayerRowAction::ReplaceSource) {
        if (ref.kind != UnifiedLayerKind::Image) return L"只有图片图层支持替换";
        const auto cap = g_doc->imageSourceReplacementCapability(ref.sourceIndex);
        return cap ? std::wstring{} : cap.reason;
    }
    if (action == PsdLayerRowAction::Move) {
        if (ref.group) return {}; // validated by the group transaction before any mutation
        if (ref.kind == UnifiedLayerKind::Text) {
            const auto cap = g_doc->textContainerTransformCapability(ref.sourceIndex);
            return cap ? std::wstring{} : cap.reason;
        }
        if (ref.kind == UnifiedLayerKind::Image) {
            const auto cap = g_doc->imageContainerTransformCapability(ref.sourceIndex);
            return cap ? std::wstring{} : cap.reason;
        }
        return L"分组整体移动/缩放由 Part 2 扩展；当前请选择可编辑子图层";
    }
    if (action == PsdLayerRowAction::Scale) {
        if (ref.group) return L"分组整体缩放需同时保持蒙版/剪贴/效果语义，留交 Part 2；本阶段仅接通整体移动事务。";
        if (ref.kind == UnifiedLayerKind::Text) {
            if (!PsdTextGeometryScaleEnabled())
                return L"textGeometryScale 未开放：文字矢量几何缩放需原生非破坏性写回验证；当前缩放按钮与 W/H 只读，请使用改内容或移动。";
            return L"当前阶段未实现文字几何缩放";
        }
        if (ref.kind == UnifiedLayerKind::Image) {
            const auto cap = g_doc->imageContentTransformCapability(ref.sourceIndex);
            return cap ? std::wstring{} : cap.reason;
        }
        return L"当前类型不支持缩放";
    }
    if (action == PsdLayerRowAction::Reset) {
        if (ref.kind == UnifiedLayerKind::Text) {
            const auto& li = g_doc->info(ref.sourceIndex);
            return (HasTextTranslation(li) || HasTextRasterChange(li)) ? std::wstring{} : L"当前文字层没有可复位的位置或内容修改";
        }
        if (ref.kind == UnifiedLayerKind::Image) {
            const auto& ii = g_doc->imageInfo(ref.sourceIndex);
            return ii.dirty || ii.sourceImage || ImageContainerChanged(ii) || ImageContentTransformChanged(ii)
                ? std::wstring{} : L"当前图层没有可复位的变换";
        }
        return L"当前类型不支持复位";
    }
    if (action == PsdLayerRowAction::Import) {
        return L"空图层导入需要 Part 2 的图层创建/原生写回能力；当前不会伪造内容";
    }
    return {};
}

std::vector<PsdLayerRowAction> PsdLayerRowActionsFor(const UnifiedLayerRef& ref) {
    if (ref.group) return {PsdLayerRowAction::Move, PsdLayerRowAction::Scale};
    if (ref.kind == UnifiedLayerKind::Text)
        return {PsdLayerRowAction::EditContent, PsdLayerRowAction::Move,
                PsdLayerRowAction::Scale, PsdLayerRowAction::Reset};
    if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        const bool source = ii.smartObjectEmbedded && !ii.smartObjectId.empty();
        return {source ? PsdLayerRowAction::ReplaceSource : PsdLayerRowAction::ReplaceContent,
                PsdLayerRowAction::Move, PsdLayerRowAction::Scale, PsdLayerRowAction::Reset};
    }
    if (ref.group) return {};
    return {PsdLayerRowAction::Import};
}

struct PsdLayerRowActionHit {
    PsdLayerRowAction action = PsdLayerRowAction::None;
    RECT rect{};
    bool enabled = false;
    std::wstring label;
    std::wstring reason;
};

std::vector<PsdLayerRowActionHit> BuildPsdLayerRowActionHits(
    const UnifiedLayerRef& ref, const RECT& rowRect) {
    std::vector<PsdLayerRowActionHit> hits;
    if (!g_doc) return hits;
    const UINT dpi = PsdWorkspaceDpi(g_hwnd);
    const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
    int x = rowRect.left + px(8);
    const int y = rowRect.top + px(45);
    const int h = px(22);
    const int gap = px(4);
    for (const auto action : PsdLayerRowActionsFor(ref)) {
        const std::wstring label = PsdLayerActionLabel(action);
        const std::wstring reason = PsdLayerActionDisabledReason(ref, action);
        const int width = px(static_cast<int>(label.size()) * 13 + 14);
        if (x + width > rowRect.right - px(6)) break;
        hits.push_back({action, RECT{x, y, x + width, y + h}, reason.empty(), label, reason});
        x += width + gap;
    }
    return hits;
}

void RunPsdLayerRowAction(const UnifiedLayerRef& ref, PsdLayerRowAction action);

void RefreshUnifiedLayerRow(UnifiedLayerKind kind, size_t sourceIndex) {
    if (!g_layerList || !g_doc) return;
    const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    for (size_t rowIndex = 0; rowIndex < g_unifiedLayers.size(); ++rowIndex) {
        const auto& ref = g_unifiedLayers[rowIndex];
        if (ref.kind != kind || ref.sourceIndex != sourceIndex) continue;
        const std::wstring row = BuildUnifiedLayerRow(ref);
        SendMessageW(g_layerList, LB_DELETESTRING, rowIndex, 0);
        SendMessageW(g_layerList, LB_INSERTSTRING, rowIndex, reinterpret_cast<LPARAM>(row.c_str()));
        if (selectedRow >= 0) SendMessageW(g_layerList, LB_SETCURSEL, selectedRow, 0);
        return;
    }
}

bool CanRecoverFailedPreview() {
    // Only a workspace that previously admitted a document preview and has
    // an existing recovery snapshot may escape degraded mode through history.
    return g_doc && !g_closing && g_psdReadiness == PsdWorkspaceReadiness::PreviewDegraded &&
        g_imageBasePreview.width > 0 && g_imageBasePreview.height > 0 &&
        !g_imageBasePreview.rgb.empty() &&
        ((g_textEditPending && g_pendingTextBaseline) || !g_undoHistory.empty());
}

bool CanCancelFailedTextEdit() {
    return CanRecoverFailedPreview() && g_textEditPending && g_pendingTextBaseline;
}

void RestoreReadinessForPreviewRecovery() {
    // A recovery snapshot is installed before the normal history reload
    // re-requests its preview. Any new failure goes through the same gate.
    g_psdReadiness = PsdWorkspaceReadiness::PreviewReady;
    g_psdDocumentViewportReady = true;
    g_imagePreviewSourceNote.clear();
    g_imageStackApproxNote.clear();
    SetPsdOperationStatus(L"已恢复修改前的状态，正在刷新预览。");
}

bool SessionDirty() {
    if (!g_doc) return false;
    // Saved state is a revision marker, not a destructive reset. This keeps the
    // entire operation history alive after Save PSD while still making exit
    // decisions against the last saved node.
    return g_textEditPending || g_currentRevision != g_savedRevision;
}

void UpdateDirtyStatus() {
    std::wstring text = L"已保存";
    if (g_textEditPending) {
        text = L"文字修改待确定";
    } else if (g_doc && g_currentRevision != g_savedRevision) {
        text = L"有未保存修改";
    }
    const bool allowActions = PsdCanMutate();
    const bool allowRecovery = CanRecoverFailedPreview();
    if (g_dirtyStatus) SetWindowTextW(g_dirtyStatus, text.c_str());
    if (g_saveOriginalButton) EnableWindow(g_saveOriginalButton,
        (allowActions && !g_textEditPending && SessionDirty()) ? TRUE : FALSE);
    if (g_saveButton) EnableWindow(g_saveButton, (allowActions && !g_textEditPending) ? TRUE : FALSE);
    if (g_undoButton) EnableWindow(g_undoButton,
        ((allowActions && (g_textEditPending || !g_undoHistory.empty())) || allowRecovery) ? TRUE : FALSE);
    if (g_redoButton) EnableWindow(g_redoButton,
        (allowActions && !g_textEditPending && !g_redoHistory.empty()) ? TRUE : FALSE);
    if (g_textConfirmButton) EnableWindow(g_textConfirmButton, (allowActions && g_textEditPending) ? TRUE : FALSE);
    if (g_textCancelButton) EnableWindow(g_textCancelButton,
        ((allowActions && g_textEditPending) || CanCancelFailedTextEdit()) ? TRUE : FALSE);
    if (g_imagePreview) InvalidateRect(g_imagePreview,&g_rightPanelRect,FALSE);
}

// Keep ordinary operation feedback in the PSD workspace status surface. Save
// copy also notifies the host, whose existing toast is the canonical feedback
// for that cross-window operation; export has no host result message and uses
// this status directly instead of opening a blocking success dialog.
void UpdatePsdWorkspaceReadinessUiState() {
    const BOOL browseReady = PsdCanBrowse() ? TRUE : FALSE;
    const BOOL editReady = PsdCanMutate() ? TRUE : FALSE;
    for (HWND control : {g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton,
                         g_toolTransformButton, g_toolBatchButton, g_layerList,
                         g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit,
                         g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton}) {
        if (control) EnableWindow(control, browseReady);
    }
    if (g_moreCommandsButton) EnableWindow(g_moreCommandsButton, editReady);

    // Keep the document navigable while its first composite is being prepared,
    // but do not expose controls that could mutate the document before the
    // preview worker has switched to its own immutable document snapshot.
    if (!editReady) {
        for (HWND control : {
                 g_layerNameEdit, g_textEdit, g_fontSearchEdit, g_fontCombo,
                 g_fontSizeEdit, g_fontSizeMinusButton, g_fontSizePlusButton,
                 g_textColorButton, g_textAlignCombo,
                 g_imageNameEdit, g_imagePathEdit, g_imageChooseButton,
                 g_imageFitCombo, g_imageScaleTrack, g_imageResetButton,
                 g_imageExportButton,
                 g_containerAdjustButton, g_containerRemoveButton,
                 g_containerRestoreButton, g_containerXEdit, g_containerYEdit,
                 g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                 g_containerLockButton, g_imageOffsetXEdit, g_imageOffsetYEdit,
                 g_imageRotationEdit, g_renderToImageButton,
                 g_replaceEdit, g_replaceCurrentButton, g_replaceAllButton,
                 g_batchSearchEdit, g_batchFilterCombo, g_batchNewContentEdit,
                 g_batchChooseImageButton, g_batchStageButton,
                 g_batchCancelButton, g_batchConfirmButton, g_batchList}) {
            if (control) EnableWindow(control, FALSE);
        }
    }

    UpdateDirtyStatus();
    if (g_imagePreview) {
        InvalidateRect(g_imagePreview, &g_leftPanelRect, FALSE);
        InvalidateRect(g_imagePreview, &g_rightPanelRect, FALSE);
        InvalidateRect(g_imagePreview, &g_bottomPanelRect, FALSE);
    }
}

void SetPsdDynamicLabelText(HWND control, const std::wstring& text) {
    if (!control) return;
    if (GetWindowTextString(control) == text) return;
    SetWindowTextW(control, text.c_str());
    InvalidateRect(control, nullptr, FALSE);
    if (g_hwnd && IsWindow(g_hwnd) && !g_closing &&
        g_psdReadiness != PsdWorkspaceReadiness::Closing) {
        Layout(g_hwnd);
    }
}

void SetPsdOperationStatus(const std::wstring& text) {
    if (!g_infoLabel) return;
    SetPsdDynamicLabelText(g_infoLabel, text);
}

bool UnifiedLayerMatchesSearch(const UnifiedLayerRef& ref, const std::wstring& rawQuery) {
    if (!g_doc || rawQuery.empty()) return true;
    const std::wstring q = Lower(rawQuery);
    std::wstring hay;
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        hay = li.editedName + L"\n" + li.originalName + L"\n" + li.editedText;
    } else if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        hay = ii.editedName + L"\n" + ii.originalName + L"\n" + ii.smartObjectFilename + L"\n" + ii.replacementPath;
    } else {
        hay = Utf8ToWide(g_doc->rawLayerInfo(ref.sourceIndex).name_utf8);
    }
    const auto alias = g_layerAliases.find(ref.stackIndex);
    if (alias != g_layerAliases.end()) hay += L"\n" + alias->second;
    return Lower(std::move(hay)).find(q) != std::wstring::npos;
}

std::optional<UnifiedLayerRef> CurrentUnifiedSelectionRef() {
    if (!g_layerList) return std::nullopt;
    const int row = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    if (row < 0 || static_cast<size_t>(row) >= g_unifiedLayers.size()) return std::nullopt;
    return g_unifiedLayers[static_cast<size_t>(row)];
}

bool CurrentSelectionHasClippingChildren() {
    if (!g_doc) return false;
    const auto ref = CurrentUnifiedSelectionRef();
    if (!ref) return false;
    size_t stackIndex = 0;
    if (ref->kind == UnifiedLayerKind::Text) {
        if (ref->sourceIndex >= g_doc->layerCount()) return false;
        const auto& li = g_doc->info(ref->sourceIndex);
        if (li.clipping != 0) return false;
        stackIndex = li.stackIndex;
    } else if (ref->kind == UnifiedLayerKind::Image) {
        if (ref->sourceIndex >= g_doc->imageLayerCount()) return false;
        const auto& ii = g_doc->imageInfo(ref->sourceIndex);
        if (ii.clipping != 0) return false;
        stackIndex = ii.stackIndex;
    } else {
        return false;
    }
    return HasDeclaredAttachedChildren(*g_doc, stackIndex);
}

// Classification is conservative; this is a view predicate, never permission
// to edit. Actual mutation/save gates still consult the existing capabilities.
struct LayerViewTraits {
    bool visible = false;
    bool restricted = true;
};

LayerViewTraits DescribeLayerForView(const UnifiedLayerRef& ref) {
    if (ref.kind == UnifiedLayerKind::Text) {
        const auto& li = g_doc->info(ref.sourceIndex);
        return {li.visible, !TextVisualEditCapability(*g_doc, ref.sourceIndex)};
    }
    if (ref.kind == UnifiedLayerKind::Image) {
        const auto& ii = g_doc->imageInfo(ref.sourceIndex);
        const bool supported = g_doc->imageSourceReplacementCapability(ref.sourceIndex) ||
            g_doc->imageContainerTransformCapability(ref.sourceIndex) ||
            g_doc->imageContentTransformCapability(ref.sourceIndex);
        return {ii.visible, !supported};
    }
    const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
    return {raw.visible, true};
}

bool UnifiedLayerMatchesView(const UnifiedLayerRef& ref) {
    switch (g_layerView) {
        case LayerViewFilter::All: return true;
        case LayerViewFilter::Text: return ref.kind == UnifiedLayerKind::Text;
        case LayerViewFilter::Image: return ref.kind == UnifiedLayerKind::Image;
        case LayerViewFilter::Quick: {
            const auto override = g_quickTargetOverrides.find(ref.stackIndex);
            if (override != g_quickTargetOverrides.end()) return override->second;
            if (ref.kind == UnifiedLayerKind::Other) return false;
            const auto traits = DescribeLayerForView(ref);
            return traits.visible && !traits.restricted;
        }
        case LayerViewFilter::Smart:
            return ref.kind == UnifiedLayerKind::Image ? g_doc->imageInfo(ref.sourceIndex).smartObject :
                ref.kind == UnifiedLayerKind::Other && g_doc->rawLayerInfo(ref.sourceIndex).smart_object;
        case LayerViewFilter::Restricted: return DescribeLayerForView(ref).restricted;
        case LayerViewFilter::Protected:
            if (ref.kind == UnifiedLayerKind::Text) return g_doc->info(ref.sourceIndex).protectionFlags != 0;
            if (ref.kind == UnifiedLayerKind::Image) return g_doc->imageInfo(ref.sourceIndex).protectionFlags != 0;
            return g_doc->rawLayerInfo(ref.sourceIndex).protection_flags != 0;
    }
    return false;
}

bool SameUnifiedLayer(const UnifiedLayerRef& a, const UnifiedLayerRef& b) {
    return a.kind == b.kind && a.sourceIndex == b.sourceIndex;
}

void ApplyLayerFilterPreserveSelection(bool activateFallback = true) {
    if (!g_layerList || !g_doc) return;
    const auto previous = CurrentUnifiedSelectionRef();
    if (activateFallback && !g_textEditPending) FinishPsdImageInteraction();
    SendMessageW(g_layerList, WM_SETREDRAW, FALSE, 0);
    const std::wstring query = g_layerSearchEdit ? GetWindowTextString(g_layerSearchEdit) : std::wstring{};
    g_unifiedLayers.clear();
    SendMessageW(g_layerList, LB_RESETCONTENT, 0, 0);
    int collapsedDepth = -1;
    // Search and typed filters traverse the complete index even when an
    // ancestor is collapsed. Only the unsearched complete tree folds groups.
    const bool respectCollapse = g_layerView == LayerViewFilter::All && query.empty();
    int wanted = -1;
    for (const auto& ref : g_allUnifiedLayers) {
        const bool pending = g_textEditPending && ref.kind == UnifiedLayerKind::Text &&
            ref.sourceIndex == g_pendingTextLayerIndex;
        const bool revealed = g_revealedLayerStack == ref.stackIndex;
        if (collapsedDepth >= 0 && static_cast<int>(ref.depth) <= collapsedDepth) collapsedDepth = -1;
        const bool collapsed = respectCollapse && collapsedDepth >= 0;
        if (!pending && !revealed && (collapsed || !UnifiedLayerMatchesSearch(ref, query) ||
            !UnifiedLayerMatchesView(ref))) continue;
        if (pending || (!g_textEditPending && previous && SameUnifiedLayer(ref, *previous)))
            wanted = static_cast<int>(g_unifiedLayers.size());
        g_unifiedLayers.push_back(ref);
        const std::wstring row = BuildUnifiedLayerRow(ref);
        SendMessageW(g_layerList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
        if (respectCollapse && !collapsed && ref.group && g_collapsedGroupStackIndices.count(ref.stackIndex))
            collapsedDepth = static_cast<int>(ref.depth);
    }
    if (wanted < 0 && activateFallback && !g_textEditPending && !g_unifiedLayers.empty()) {
        wanted = 0;
        for (size_t i = 0; i < g_unifiedLayers.size(); ++i) {
            if (g_unifiedLayers[i].kind != UnifiedLayerKind::Other) { wanted = static_cast<int>(i); break; }
        }
    }
    SendMessageW(g_layerList, LB_SETCURSEL, wanted, 0);
    SendMessageW(g_layerList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_layerList, nullptr, FALSE);
    if (activateFallback && !g_textEditPending) {
        if (wanted >= 0) {
            const auto ref = g_unifiedLayers[static_cast<size_t>(wanted)];
            if (!previous || !SameUnifiedLayer(ref, *previous)) SelectUnifiedLayerByRef(ref);
        } else {
            SetEditorMode(2);
            SetPsdDynamicLabelText(g_layerFeatureStatus, L"没有匹配的图层；可切换完整图层或修改搜索条件。");
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
        }
    }
}

// Persist only presentation state and only for the exact source file version.
// An externally changed or replaced PSD never inherits a raw-index mapping.
std::string LayerViewPreferenceIdentity() {
    if (!g_openIdentity.valid || !g_openIdentity.hasStableFileId ||
        !g_openIdentity.hasChangeTime) return {};
    return fasticc::FileIdentityFingerprintString(g_openIdentity) + ":" +
        std::to_string(g_openIdentity.changeTime);
}

std::filesystem::path LayerViewPreferencePath(const std::string& identity) {
    if (identity.empty() || identity.size() > 256u) return {};
    std::wstring name(identity.begin(), identity.end());
    for (auto& c : name) {
        if (c == L':') c = L'_';
        else if ((c < L'0' || c > L'9') && c != L'-') return {};
    }
    wchar_t local[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, local)))
        return {};
    return std::filesystem::path(local) / L"Qiewer" / L"PsdQuickEditLayerViews" / (name + L".view");
}

void LoadLayerViewPreferences() {
    if (!g_doc || PsdControlledGuiValidationMode()) return;
    try {
        const auto identity = LayerViewPreferenceIdentity();
        const auto path = LayerViewPreferencePath(identity);
        if (path.empty()) return;
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) return;
        const auto size = static_cast<std::streamoff>(file.tellg());
        if (size < 0 || size > static_cast<std::streamoff>(qiewer::psdedit::kLayerPreferenceMaxBytes))
            return;
        std::string bytes(static_cast<size_t>(size), '\0');
        file.seekg(0);
        if (!bytes.empty() && !file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return;
        const auto prefs = qiewer::psdedit::DecodeLayerViewPreferences(bytes, identity, g_doc->rawLayerCount());
        if (!prefs) {
            fasticc::AppendDiagnosticLog(L"PSD_LAYER_VIEW", L"Stored layer view configuration rejected.");
            return;
        }
        std::unordered_map<size_t, bool> overrides;
        std::unordered_map<size_t, std::wstring> aliases;
        for (const auto& [index, pref] : *prefs) {
            if (pref.target != -1) overrides.emplace(index, pref.target == 1);
            if (!pref.alias.empty()) {
                auto alias = Utf8ToWide(pref.alias);
                if (alias.size() > 128u || WideToUtf8(alias) != pref.alias) return;
                aliases.emplace(index, std::move(alias));
            }
        }
        g_quickTargetOverrides = std::move(overrides);
        g_layerAliases = std::move(aliases);
        g_layerViewPreferencesDirty = false;
    } catch (...) {
        fasticc::AppendDiagnosticLog(L"PSD_LAYER_VIEW", L"Unable to restore layer view configuration.");
    }
}

// Use the existing file publication authority. A path is never sufficient
// permission to delete a stage or overwrite a concurrently replaced record.
bool PublishLayerViewPreferences(const std::filesystem::path& path, const std::string& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    const auto expected = fasticc::QueryFileIdentity(path.wstring(), false);
    const auto stage = path.wstring() + L".stage-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64());
    HANDLE file = CreateFileW(stage.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE,
        FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD count = static_cast<DWORD>(bytes.size());
    const bool complete = WriteFile(file, bytes.data(), count, &written, nullptr) &&
        written == count && FlushFileBuffers(file);
    const auto identity = complete ? fasticc::QueryFileHandleIdentity(file) : fasticc::FileIdentityRecord{};
    if (!complete || !identity.valid || !identity.hasStableFileId || identity.fileSize != bytes.size()) {
        FILE_DISPOSITION_INFO remove{};
        remove.DeleteFile = TRUE;
        SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
        CloseHandle(file);
        return false;
    }
    CloseHandle(file);
    const auto published = expected.valid
        ? fasticc::FileCommitTransaction::ReplaceSource(path.wstring(), stage, &expected, false, &identity)
        : fasticc::FileCommitTransaction::PublishNew(stage, path.wstring(), &identity);
    if (published.committed && !published.publicationUnknown) return true;
    if (!published.publicationUnknown && published.recoveryPath.empty()) {
        const auto& retained = published.retainedStagedIdentity.valid
            ? published.retainedStagedIdentity : identity;
        fasticc::FileCommitTransaction::DeleteOwnedFile(stage, retained);
    }
    return false;
}

void SaveLayerViewPreferences() {
    if (!g_layerViewPreferencesDirty || !g_doc) return;
    if (PsdControlledGuiValidationMode()) {
        // Controlled GUI tests must not write to the actual user's profile.
        g_layerViewPreferencesDirty = false;
        return;
    }
    try {
        const auto identity = LayerViewPreferenceIdentity();
        const auto path = LayerViewPreferencePath(identity);
        qiewer::psdedit::LayerViewPreferences prefs;
        for (const auto& [index, include] : g_quickTargetOverrides)
            prefs[index].target = include ? 1 : 0;
        for (const auto& [index, alias] : g_layerAliases)
            prefs[index].alias = WideToUtf8(alias);
        const auto encoded = qiewer::psdedit::EncodeLayerViewPreferences(
            identity, g_doc->rawLayerCount(), prefs);
        if (!path.empty() && encoded && PublishLayerViewPreferences(path, *encoded)) {
            g_layerViewPreferencesDirty = false;
            return;
        }
    } catch (...) {}
    fasticc::AppendDiagnosticLog(L"PSD_LAYER_VIEW", L"Layer view configuration could not be saved.");
    SetPsdOperationStatus(L"图层别名/分类未能保存到本地配置；当前会话仍保留，PSD 内容不受影响。");
}

void SetQuickLayerTarget(const UnifiedLayerRef& ref, std::optional<bool> include) {
    if (!PsdCanBrowse() || g_textEditPending) return;
    if (include) g_quickTargetOverrides[ref.stackIndex] = *include;
    else g_quickTargetOverrides.erase(ref.stackIndex);
    g_layerViewPreferencesDirty = true;
    g_revealedLayerStack.reset();
    ApplyLayerFilterPreserveSelection(true);
    SaveLayerViewPreferences();
}

size_t ReplaceLiteralAll(std::wstring& value, const std::wstring& needle, const std::wstring& replacement) {
    if (needle.empty()) return 0;
    size_t count = 0;
    size_t pos = 0;
    while ((pos = value.find(needle, pos)) != std::wstring::npos) {
        value.replace(pos, needle.size(), replacement);
        pos += replacement.size();
        ++count;
    }
    return count;
}

void ReplaceTextFromSearch(bool replaceAllLayers) {
    if (!PsdCanMutate() || !g_doc || !g_layerSearchEdit || !g_replaceEdit) return;
    if (!g_fontCatalogReady) { SetPsdOperationStatus(L"系统字体尚未就绪，暂不能替换文字。"); return; }
    const std::wstring needle = GetWindowTextString(g_layerSearchEdit);
    const std::wstring replacement = GetWindowTextString(g_replaceEdit);
    if (needle.empty()) return;
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        if (!replaceAllLayers && static_cast<int>(i) != g_selectedLayer) continue;
        const auto& li = g_doc->info(i);
        if (li.editedText.find(needle) == std::wstring::npos) continue;
        const auto capability = TextVisualEditCapability(*g_doc, i);
        if (!capability) {
            SetPsdOperationStatus(L"未执行查找替换：" + li.editedName + L" · " + capability.reason);
            return;
        }
    }
    if (g_textEditPending) ConfirmPendingTextEdit();
    auto baseline = SnapshotPsdDocument();
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建替换操作的撤销快照，本次替换未应用。");
        return;
    }
    StoreCurrentLayerEdits();

    size_t changedLayers = 0;
    if (replaceAllLayers) {
        for (size_t i = 0; i < g_doc->layerCount(); ++i) {
            auto& li = g_doc->info(i);
            std::wstring text = li.editedText;
            if (!ReplaceLiteralAll(text, needle, replacement)) continue;
            li.editedText = std::move(text);
            RecomputeTextLayerDirty(li);
            ++changedLayers;
        }
    } else if (g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        std::wstring text = li.editedText;
        if (ReplaceLiteralAll(text, needle, replacement)) {
            li.editedText = std::move(text);
            RecomputeTextLayerDirty(li);
            ++changedLayers;
        }
    }

    const bool committed = CommitOperationFromBaseline(
        std::move(baseline), changedLayers ? L"查找替换文字" : L"确认文字修改");
    if (!committed) return;
    g_loadingUi = true;
    if (g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const std::wstring restored = PsdTextToEditControl(
            g_doc->info(static_cast<size_t>(g_selectedLayer)).editedText);
        SetWindowTextW(g_textEdit, restored.c_str());
    }
    g_loadingUi = false;
    ApplyLayerFilterPreserveSelection(true);
    RefreshTextOverflowWarningUi();
    UpdateDirtyStatus();
    ScheduleExactPreviewAsync();
}

void RefreshUnifiedLayerRowsPreserveSelection() {
    if (!g_layerList || !g_doc) return;
    const int selectedRow = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
    for (size_t rowIndex = 0; rowIndex < g_unifiedLayers.size(); ++rowIndex) {
        const std::wstring row = BuildUnifiedLayerRow(g_unifiedLayers[rowIndex]);
        SendMessageW(g_layerList, LB_DELETESTRING, rowIndex, 0);
        SendMessageW(g_layerList, LB_INSERTSTRING, rowIndex, reinterpret_cast<LPARAM>(row.c_str()));
    }
    if (selectedRow >= 0 && static_cast<size_t>(selectedRow) < g_unifiedLayers.size()) {
        SendMessageW(g_layerList, LB_SETCURSEL, selectedRow, 0);
    }
}

std::vector<UnifiedLayerRef> BuildUnifiedLayerRefs(const ITextDocument& document) {
    std::vector<UnifiedLayerRef> refs;
    refs.reserve(document.rawLayerCount());
    unsigned depth = 0;
    for (size_t rawIndex = document.rawLayerCount(); rawIndex-- > 0;) {
        const auto raw = document.rawLayerInfo(rawIndex);
        if (raw.section_type == psdtext::LayerSectionType::GroupEnd) {
            if (depth > 0) --depth;
            continue;
        }
        UnifiedLayerRef ref;
        ref.stackIndex = raw.stack_index;
        ref.depth = depth;
        const bool isGroup = raw.section_type == psdtext::LayerSectionType::GroupOpen ||
                             raw.section_type == psdtext::LayerSectionType::GroupClosed;
        ref.group = isGroup;
        if (isGroup) {
            ref.kind = UnifiedLayerKind::Other;
            ref.sourceIndex = rawIndex;
        } else if (raw.text_index && *raw.text_index < document.layerCount()) {
            ref.kind = UnifiedLayerKind::Text;
            ref.sourceIndex = *raw.text_index;
        } else if (raw.image_index && *raw.image_index < document.imageLayerCount() &&
                   ImageLayerVisibleInUnifiedPanel(document.imageInfo(*raw.image_index))) {
            ref.kind = UnifiedLayerKind::Image;
            ref.sourceIndex = *raw.image_index;
        } else {
            ref.kind = UnifiedLayerKind::Other;
            ref.sourceIndex = rawIndex;
        }
        refs.push_back(ref);
        if (isGroup) ++depth;
    }
    return refs;
}

void SelectUnifiedLayerByRef(const UnifiedLayerRef& requested) {
    if (!g_doc || g_textEditPending) return;
    // Resolve synthetic history refs and batch refs back to the complete index
    // before any list rebuild invalidates a reference or loses its stack identity.
    const auto actual = std::find_if(g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
        [&](const UnifiedLayerRef& ref) { return SameUnifiedLayer(ref, requested); });
    if (actual == g_allUnifiedLayers.end()) return;
    const auto ref = *actual;
    FinishPsdImageInteraction();
    auto findRow = [&]() {
        return std::find_if(g_unifiedLayers.begin(), g_unifiedLayers.end(),
            [&](const UnifiedLayerRef& row) { return SameUnifiedLayer(row, ref); });
    };
    if (g_revealedLayerStack && *g_revealedLayerStack != ref.stackIndex) {
        g_revealedLayerStack.reset();
        ApplyLayerFilterPreserveSelection(false);
    }
    auto row = findRow();
    if (row == g_unifiedLayers.end()) {
        g_revealedLayerStack = ref.stackIndex;
        ApplyLayerFilterPreserveSelection(false);
        row = findRow();
    }
    if (row == g_unifiedLayers.end()) return;
    const auto rowIndex = static_cast<WPARAM>(row - g_unifiedLayers.begin());
    SendMessageW(g_layerList, LB_SETCURSEL, rowIndex, 0);
    const int top = static_cast<int>(SendMessageW(g_layerList, LB_GETTOPINDEX, 0, 0));
    RECT item{}, client{};
    if (static_cast<int>(rowIndex) < top ||
        (SendMessageW(g_layerList, LB_GETITEMRECT, rowIndex, reinterpret_cast<LPARAM>(&item)) != LB_ERR &&
         GetClientRect(g_layerList, &client) && item.bottom > client.bottom))
        SendMessageW(g_layerList, LB_SETTOPINDEX, rowIndex, 0);
    if (ref.kind == UnifiedLayerKind::Text) {
        SetEditorMode(0);
        LoadLayerIntoUi(static_cast<int>(ref.sourceIndex));
    } else if (ref.kind == UnifiedLayerKind::Image) {
        SetEditorMode(1);
        LoadImageLayerIntoUi(static_cast<int>(ref.sourceIndex));
    } else {
        SetEditorMode(2);
        const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
        const std::wstring reason = ref.group ? L"分组结构：双击展开/折叠；选择组内图像/文字/形状层编辑，剪贴层与效果会联动跟随。" :
            (raw.adjustment_or_fill ? L"调整/填充层：原样保留，请使用 Photoshop 修改。" :
             L"当前图层不支持安全快速编辑，原样保留；请使用 Photoshop 修改。");
        SetPsdDynamicLabelText(g_layerFeatureStatus, reason);
    }
    if (g_layerAliasEdit) {
        const bool wasLoading = g_loadingUi;
        g_loadingUi = true;
        const auto alias = g_layerAliases.find(ref.stackIndex);
        SetWindowTextW(g_layerAliasEdit, alias == g_layerAliases.end() ? L"" : alias->second.c_str());
        g_loadingUi = wasLoading;
    }
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

std::optional<UnifiedLayerRef> HitTestWorkspaceLayer(double canvasX, double canvasY) {
    if (!g_doc) return std::nullopt;
    for (const auto& ref : g_allUnifiedLayers) {
        if (ref.kind == UnifiedLayerKind::Image) {
            if (ref.sourceIndex >= g_doc->imageLayerCount()) continue;
            const auto& ii = g_doc->imageInfo(ref.sourceIndex);
            if (!ii.visible) continue;
            const RectD footprint = ExactLayerFootprint(ii);
            if (!footprint.contains(canvasX, canvasY)) continue;

            if (ii.hasPixelMask) {
                const auto mask = g_doc->originalImageMask(ref.sourceIndex);
                if (mask.has_value()) {
                    uint8_t mVal = mask->default_value;
                    const int ix = static_cast<int>(std::floor(canvasX));
                    const int iy = static_cast<int>(std::floor(canvasY));
                    if (ix >= mask->left && ix < mask->right && iy >= mask->top && iy < mask->bottom) {
                        const int mw = mask->right - mask->left;
                        if (mw > 0) {
                            const size_t midx = static_cast<size_t>((iy - mask->top) * mw + (ix - mask->left));
                            if (midx < mask->alpha.size()) {
                                mVal = mask->alpha[midx];
                            }
                        }
                    }
                    if (mVal < 10) continue;
                }
            }

            if (ii.pendingRaster.has_value()) {
                const auto& pr = *ii.pendingRaster;
                const int px = static_cast<int>(std::floor(canvasX)) - ii.left;
                const int py = static_cast<int>(std::floor(canvasY)) - ii.top;
                if (px >= 0 && px < static_cast<int>(pr.width) && py >= 0 && py < static_cast<int>(pr.height)) {
                    const size_t pidx = static_cast<size_t>(py * pr.width + px) * 4;
                    if (pidx + 3 < pr.rgba.size()) {
                        if (pr.rgba[pidx + 3] < 10) continue;
                        return ref;
                    }
                }
            } else if (ii.sourceImage != nullptr) {
                const auto cf = CurrentImageContentFrame(ii);
                if (canvasX >= cf.x && canvasX < cf.x + cf.width && canvasY >= cf.y && canvasY < cf.y + cf.height &&
                    cf.width > 0.0 && cf.height > 0.0 && ii.sourceImage->width > 0 && ii.sourceImage->height > 0) {
                    const double u = (canvasX - cf.x) / cf.width;
                    const double v = (canvasY - cf.y) / cf.height;
                    const int sx = std::clamp(static_cast<int>(u * ii.sourceImage->width), 0, static_cast<int>(ii.sourceImage->width - 1));
                    const int sy = std::clamp(static_cast<int>(v * ii.sourceImage->height), 0, static_cast<int>(ii.sourceImage->height - 1));
                    const size_t sidx = static_cast<size_t>(sy * ii.sourceImage->width + sx) * 4;
                    if (sidx + 3 < ii.sourceImage->rgba.size()) {
                        if (ii.sourceImage->rgba[sidx + 3] < 10) continue;
                        return ref;
                    }
                }
            } else {
                const auto raster = g_doc->originalImageRaster(ref.sourceIndex);
                if (raster.has_value()) {
                    const int px = static_cast<int>(std::floor(canvasX)) - ii.left;
                    const int py = static_cast<int>(std::floor(canvasY)) - ii.top;
                    if (px >= 0 && px < static_cast<int>(raster->width) && py >= 0 && py < static_cast<int>(raster->height)) {
                        const size_t pidx = static_cast<size_t>(py * raster->width + px) * 4;
                        if (pidx + 3 < raster->rgba.size()) {
                            if (raster->rgba[pidx + 3] < 10) continue;
                            return ref;
                        }
                    }
                } else {
                    return ref;
                }
            }
        } else if (ref.kind == UnifiedLayerKind::Text) {
            if (ref.sourceIndex >= g_doc->layerCount()) continue;
            const auto& li = g_doc->info(ref.sourceIndex);
            if (!li.visible) continue;
            // Use the verified bounded alpha projection for a movable text
            // layer; do not decode the full glyph channels on each canvas click.
            if (TextMoveProxyCurrent(ref.sourceIndex) && g_textMoveProxy &&
                TextMoveProxyPresentationEligible(*g_doc, ref.sourceIndex)) {
                const auto& proxy = *g_textMoveProxy;
                const double px = canvasX - proxy.left - li.translationX;
                const double py = canvasY - proxy.top - li.translationY;
                const double width = static_cast<double>(proxy.right) - proxy.left;
                const double height = static_cast<double>(proxy.bottom) - proxy.top;
                if (px >= 0 && py >= 0 && px < width && py < height && proxy.glyphWidth && proxy.glyphHeight) {
                    const auto x = std::min(proxy.glyphWidth-1u, static_cast<uint32_t>(px * proxy.glyphWidth / width));
                    const auto y = std::min(proxy.glyphHeight-1u, static_cast<uint32_t>(py * proxy.glyphHeight / height));
                    const size_t alpha = (static_cast<size_t>(y)*proxy.glyphWidth+x)*4u+3u;
                    if (alpha < proxy.glyphBgra.size() && proxy.glyphBgra[alpha] >= 10u) return ref;
                }
                continue;
            }
            if (li.originalBounds && !HasTextRasterChange(li)) {
                const auto& b = *li.originalBounds;
                if (canvasX < b[1]+li.translationX || canvasX >= b[3]+li.translationX ||
                    canvasY < b[0]+li.translationY || canvasY >= b[2]+li.translationY) continue;
            }
            const auto textRaster = g_doc->currentTextRaster(ref.sourceIndex);
            if (textRaster.has_value()) {
                const int ix = static_cast<int>(std::floor(canvasX));
                const int iy = static_cast<int>(std::floor(canvasY));
                if (ix >= textRaster->left && ix < textRaster->right &&
                    iy >= textRaster->top && iy < textRaster->bottom) {
                    const int px = ix - textRaster->left;
                    const int py = iy - textRaster->top;
                    if (px >= 0 && px < static_cast<int>(textRaster->raster.width) &&
                        py >= 0 && py < static_cast<int>(textRaster->raster.height)) {
                        const size_t pidx = static_cast<size_t>(py * textRaster->raster.width + px) * 4;
                        if (pidx + 3 < textRaster->raster.rgba.size()) {
                            if (textRaster->raster.rgba[pidx + 3] >= 10) return ref;
                        }
                    }
                }
            }
        }
    }
    return std::nullopt;
}

void PopulateLayerList(bool activateFallback = true) {
    g_allUnifiedLayers.clear();
    g_unifiedLayers.clear();
    SendMessageW(g_layerList, LB_RESETCONTENT, 0, 0);
    if (!g_doc) return;

    {
        const auto context = CurrentPsdMetricsContext(
            g_psdOpenGeneration.load(std::memory_order_relaxed));
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdLayerIndex, context);
        g_allUnifiedLayers = BuildUnifiedLayerRefs(*g_doc);
    }
    ApplyLayerFilterPreserveSelection(activateFallback);
    UpdateDirtyStatus();
}


void ReloadWorkspaceAfterSnapshot(int preferredMode, int preferredText, int preferredImage) {
    if (!g_doc) return;
    g_historyRestoreInProgress = true;
    CancelExactPreviewWork();
    PopulateLayerList();
    if (preferredMode == 0 && preferredText >= 0 &&
        static_cast<size_t>(preferredText) < g_doc->layerCount()) {
        SelectUnifiedLayerByRef(UnifiedLayerRef{
            UnifiedLayerKind::Text, static_cast<size_t>(preferredText)});
    } else if (preferredMode == 1 && preferredImage >= 0 &&
               static_cast<size_t>(preferredImage) < g_doc->imageLayerCount()) {
        SelectUnifiedLayerByRef(UnifiedLayerRef{
            UnifiedLayerKind::Image, static_cast<size_t>(preferredImage)});
    } else {
        SetEditorMode(2);
    }
    RefreshImageBasePreview(true);
    UpdateDirtyStatus();
    g_historyRestoreInProgress = false;
    // RefreshImageBasePreview/ScheduleExactPreviewAsync already invalidate the
    // preview surface and Load*IntoUi repaints the affected controls. Avoid a
    // redundant top-level workspace invalidation that can expose a gray frame.
}

bool SamePsdScalar(double a, double b) noexcept {
    return std::fabs(a - b) <= 1e-6;
}

bool SameContainerState(const LayerContainerState& a, const LayerContainerState& b) noexcept {
    return SamePsdScalar(a.x, b.x) && SamePsdScalar(a.y, b.y) &&
        SamePsdScalar(a.width, b.width) && SamePsdScalar(a.height, b.height) &&
        SamePsdScalar(a.rotation, b.rotation);
}

bool PsdDocumentEditableStateEqual(const ITextDocument& a, const ITextDocument& b) {
    if (a.layerCount() != b.layerCount() ||
        a.imageLayerCount() != b.imageLayerCount()) return false;

    for (size_t i = 0; i < a.layerCount(); ++i) {
        const auto& left = a.info(i);
        const auto& right = b.info(i);
        if (left.editedName != right.editedName ||
            left.editedText != right.editedText ||
            left.chosenFontPs != right.chosenFontPs ||
            !SamePsdScalar(left.editedFontSize, right.editedFontSize) ||
            !SamePsdScalar(left.editedFillR, right.editedFillR) ||
            !SamePsdScalar(left.editedFillG, right.editedFillG) ||
            !SamePsdScalar(left.editedFillB, right.editedFillB) ||
            left.editedJustification != right.editedJustification ||
            left.translationX != right.translationX || left.translationY != right.translationY ||
            left.fontChanged != right.fontChanged) return false;
    }

    for (size_t i = 0; i < a.imageLayerCount(); ++i) {
        const auto& left = a.imageInfo(i);
        const auto& right = b.imageInfo(i);
        if (left.editedName != right.editedName ||
            left.sourceImage.get() != right.sourceImage.get() ||
            left.replacementPath != right.replacementPath ||
            left.sourceWidth != right.sourceWidth ||
            left.sourceHeight != right.sourceHeight ||
            left.fitMode != right.fitMode ||
            !SamePsdScalar(left.userScale, right.userScale) ||
            !SamePsdScalar(left.offsetX, right.offsetX) ||
            !SamePsdScalar(left.offsetY, right.offsetY) ||
            !SamePsdScalar(left.imageRotation, right.imageRotation) ||
            left.containerMode != right.containerMode ||
            !SameContainerState(left.currentContainer, right.currentContainer) ||
            left.removedBaseValid != right.removedBaseValid ||
            !SameContainerState(left.removedBaseContainer, right.removedBaseContainer) ||
            !SamePsdScalar(left.removedScale, right.removedScale)) return false;
    }
    return true;
}

bool CommitOperationFromBaseline(std::shared_ptr<ITextDocument> baseline, const wchar_t* label) {
    if (!g_doc || !baseline || g_historyRestoreInProgress) return false;
    if (PsdDocumentEditableStateEqual(*baseline, *g_doc)) {
        // Some controls report a final value identical to the starting value.
        // Restore the snapshot so transient dirty flags cannot leak into a later save.
        // Also retire a worker snapshot captured during an intermediate control
        // value, then re-request the unchanged committed visual state if needed.
        g_doc = std::move(baseline);
        ScheduleExactPreviewAsync();
        UpdateDirtyStatus();
        return false;
    }
    if (g_undoHistory.size() >= 64) g_undoHistory.erase(g_undoHistory.begin());
    g_undoHistory.push_back(PsdHistoryNode{std::move(baseline), g_currentRevision,
        label ? std::wstring(label) : std::wstring(L"编辑")});
    g_redoHistory.clear();
    g_currentRevision = ++g_revisionSequence;
    UpdateDirtyStatus();
    return true;
}

void ConfirmPendingTextEdit();

void CancelPendingTextEdit();

void UndoPsdOperation() {
    const bool recoverPreview = CanRecoverFailedPreview();
    if (!PsdCanMutate() && !recoverPreview) return;
    if (CanCancelFailedTextEdit()) {
        // The failed draft has no history node yet. Undo means cancel this
        // draft, not confirm it or discard a preceding committed operation.
        CancelPendingTextEdit();
        return;
    }
    FinishPsdImageInteraction();
    if (g_textEditPending) ConfirmPendingTextEdit();
    if (g_undoHistory.empty()) return;
    const int mode = g_editorMode;
    const int text = g_selectedLayer;
    const int image = g_selectedImageLayer;
    auto current = SnapshotPsdDocument();
    if (!current) return;
    PsdHistoryNode prev = std::move(g_undoHistory.back());
    g_undoHistory.pop_back();
    g_redoHistory.push_back(PsdHistoryNode{std::move(current), g_currentRevision, L"重做"});
    g_doc = std::move(prev.document);
    g_currentRevision = prev.revision;
    if (recoverPreview) RestoreReadinessForPreviewRecovery();
    ReloadWorkspaceAfterSnapshot(mode, text, image);
    if (recoverPreview) {
        UpdateImagePreviewHint();
        UpdatePsdWorkspaceReadinessUiState();
    }
}

void RedoPsdOperation() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    if (g_textEditPending) ConfirmPendingTextEdit();
    if (g_redoHistory.empty()) return;
    const int mode = g_editorMode;
    const int text = g_selectedLayer;
    const int image = g_selectedImageLayer;
    auto current = SnapshotPsdDocument();
    if (!current) return;
    PsdHistoryNode next = std::move(g_redoHistory.back());
    g_redoHistory.pop_back();
    if (g_undoHistory.size() >= 64) g_undoHistory.erase(g_undoHistory.begin());
    g_undoHistory.push_back(PsdHistoryNode{std::move(current), g_currentRevision, L"撤回"});
    g_doc = std::move(next.document);
    g_currentRevision = next.revision;
    ReloadWorkspaceAfterSnapshot(mode, text, image);
}

bool BeginPendingTextEdit(bool visual) {
    if (!PsdCanMutate() || !g_doc || g_loadingUi || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return false;
    if (visual) {
        const auto capability = TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer));
        if (!g_fontCatalogReady || !capability) {
            // A programmatic EN_CHANGE can still arrive on a disabled control.
            // Reload the accepted model so StoreCurrentLayerEdits cannot later
            // adopt an operation that was explicitly rejected here.
            LoadLayerIntoUi(g_selectedLayer);
            SetPsdOperationStatus(!capability ? capability.reason : L"系统字体尚未就绪，暂不能修改文字像素。");
            return false;
        }
    }
    if (g_textEditPending) return static_cast<bool>(g_pendingTextBaseline);
    auto baseline = SnapshotPsdDocument(g_selectedLayer);
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建文字撤销快照，本次修改未应用。");
        return false;
    }
    g_pendingTextBaseline = std::move(baseline);
    g_pendingTextLayerIndex = static_cast<size_t>(g_selectedLayer);
    g_textEditPending = true;
    UpdateDirtyStatus();
    return true;
}

void CancelPendingTextEdit() {
    const bool recoverPreview = CanCancelFailedTextEdit();
    if ((!PsdCanMutate() && !recoverPreview) || !g_textEditPending || !g_pendingTextBaseline) return;
    const int idx = static_cast<int>(g_pendingTextLayerIndex);
    g_doc = std::move(g_pendingTextBaseline);
    g_textEditPending = false;
    if (recoverPreview) RestoreReadinessForPreviewRecovery();
    ReloadWorkspaceAfterSnapshot(0, idx, -1);
    if (recoverPreview) {
        UpdateImagePreviewHint();
        UpdatePsdWorkspaceReadinessUiState();
    }
}

void ConfirmPendingTextEdit() {
    if (!PsdCanMutate() || !g_textEditPending || !g_pendingTextBaseline) return;
    auto baseline = std::move(g_pendingTextBaseline);
    g_textEditPending = false;
    const bool changed = CommitOperationFromBaseline(std::move(baseline), L"修改文字");
    if (changed) ScheduleExactPreviewAsync();
    UpdateDirtyStatus();
}

uint64_t LayerThumbKey(const UnifiedLayerRef& ref, uint64_t revision,
                       uint64_t documentGeneration) {
    const uint64_t kind = ref.kind == UnifiedLayerKind::Text ? 1ull :
                          (ref.kind == UnifiedLayerKind::Image ? 2ull : 3ull);
    uint64_t h = 1469598103934665603ull;
    h ^= documentGeneration; h *= 1099511628211ull;
    h ^= revision; h *= 1099511628211ull;
    h ^= kind; h *= 1099511628211ull;
    h ^= static_cast<uint64_t>(ref.sourceIndex); h *= 1099511628211ull;
    return h;
}

uint64_t CurrentLayerThumbKey(const UnifiedLayerRef& ref) {
    return LayerThumbKey(ref, g_currentRevision, g_documentGeneration);
}

std::shared_ptr<LayerThumbBitmap> BuildLayerThumb(
    const ITextDocument& doc, const UnifiedLayerRef& ref,
    std::shared_ptr<DecodedReplacementImage>* interactionSource) {
    psdtext::ImageRaster raster;
    if (ref.kind == UnifiedLayerKind::Image) {
        auto src = doc.originalImageRaster(ref.sourceIndex);
        if (!src) return {};
        raster = std::move(*src);
    } else if (ref.kind == UnifiedLayerKind::Text) {
        auto src = doc.currentTextRaster(ref.sourceIndex);
        if (!src) return {};
        raster = std::move(src->raster);
    } else {
        return {};
    }
    if (!raster.width || !raster.height || raster.rgba.empty()) return {};
    if (interactionSource) {
        constexpr uint32_t kInteractionMaxEdge = 1024;
        const double sourceScale = std::min(
            1.0, static_cast<double>(kInteractionMaxEdge) / std::max(raster.width, raster.height));
        auto preview = std::make_shared<DecodedReplacementImage>();
        preview->width = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(raster.width * sourceScale)));
        preview->height = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(raster.height * sourceScale)));
        preview->rgba.resize(static_cast<size_t>(preview->width) * preview->height * 4u);
        for (uint32_t y = 0; y < preview->height; ++y) {
            const uint32_t sy = std::min(raster.height - 1u, static_cast<uint32_t>(y / sourceScale));
            for (uint32_t x = 0; x < preview->width; ++x) {
                const uint32_t sx = std::min(raster.width - 1u, static_cast<uint32_t>(x / sourceScale));
                const size_t sourceOffset = (static_cast<size_t>(sy) * raster.width + sx) * 4u;
                const size_t destOffset = (static_cast<size_t>(y) * preview->width + x) * 4u;
                std::memcpy(preview->rgba.data() + destOffset, raster.rgba.data() + sourceOffset, 4u);
            }
        }
        *interactionSource = std::move(preview);
    }
    constexpr uint32_t maxEdge = 64;
    const double scale = std::min(1.0, static_cast<double>(maxEdge) / std::max(raster.width, raster.height));
    const uint32_t dw = std::max(1u, static_cast<uint32_t>(std::lround(raster.width * scale)));
    const uint32_t dh = std::max(1u, static_cast<uint32_t>(std::lround(raster.height * scale)));
    auto out = std::make_shared<LayerThumbBitmap>();
    out->width = dw; out->height = dh; out->bgra.resize(static_cast<size_t>(dw) * dh * 4u);
    for (uint32_t y=0; y<dh; ++y) {
        const uint32_t sy = std::min(raster.height - 1u, static_cast<uint32_t>(y / scale));
        for (uint32_t x=0; x<dw; ++x) {
            const uint32_t sx = std::min(raster.width - 1u, static_cast<uint32_t>(x / scale));
            const size_t si = (static_cast<size_t>(sy) * raster.width + sx) * 4u;
            const size_t di = (static_cast<size_t>(y) * dw + x) * 4u;
            const uint8_t a = raster.rgba[si+3];
            const bool checker = ((x/8u)+(y/8u))%2u != 0;
            const uint8_t bg = checker ? 214 : 174;
            out->bgra[di+0] = static_cast<uint8_t>((raster.rgba[si+2]*a + bg*(255-a))/255);
            out->bgra[di+1] = static_cast<uint8_t>((raster.rgba[si+1]*a + bg*(255-a))/255);
            out->bgra[di+2] = static_cast<uint8_t>((raster.rgba[si+0]*a + bg*(255-a))/255);
            out->bgra[di+3] = 255;
        }
    }
    return out;
}

void LayerThumbWorkerMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        LayerThumbJob job;
        {
            std::unique_lock<std::mutex> lock(g_layerThumbQueueMutex);
            g_layerThumbQueueCv.wait(lock, [] {
                return g_layerThumbWorkersStop || !g_layerThumbQueue.empty();
            });
            if (g_layerThumbWorkersStop) return;
            job = std::move(g_layerThumbQueue.front());
            g_layerThumbQueue.pop_front();
        }
        const auto stale = [&]() noexcept {
            return job.epoch != g_layerThumbEpoch.load(std::memory_order_relaxed);
        };
        if (stale() || !job.document) {
            std::lock_guard lock(g_layerThumbMutex);
            g_layerThumbPending.erase(job.key);
            continue;
        }
        auto ready = std::make_unique<LayerThumbReady>();
        ready->key = job.key;
        ready->sessionGeneration = job.sessionGeneration;
        ready->documentGeneration = job.documentGeneration;
        ready->revision = job.revision;
        ready->sourceIndex = job.ref.sourceIndex;
        ready->interactionSourceOnly = job.includeInteractionSource;
        ready->textMoveProxyOnly = job.includeInteractionSource && job.ref.kind == UnifiedLayerKind::Text;
        try {
            if (ready->textMoveProxyOnly) {
                if (auto source = job.document->prepareTextTranslationProxy(job.ref.sourceIndex)) {
                    auto proxy = std::make_shared<TextMoveProxyBitmap>();
                    const auto& bg = source->background;
                    const auto& glyph = source->glyph;
                    proxy->width = bg.width; proxy->height = bg.height;
                    proxy->glyphWidth = glyph.raster.width; proxy->glyphHeight = glyph.raster.height;
                    proxy->left = glyph.left; proxy->top = glyph.top;
                    proxy->right = glyph.right; proxy->bottom = glyph.bottom;
                    proxy->backgroundBgra.resize(static_cast<size_t>(bg.width) * bg.height * 4u);
                    for (size_t i = 0, j = 0; i < bg.rgb.size(); i += 3u, j += 4u) {
                        proxy->backgroundBgra[j] = bg.rgb[i+2u];
                        proxy->backgroundBgra[j+1u] = bg.rgb[i+1u];
                        proxy->backgroundBgra[j+2u] = bg.rgb[i];
                        proxy->backgroundBgra[j+3u] = 255u;
                    }
                    const auto& rgba = glyph.raster.rgba;
                    proxy->glyphBgra.resize(rgba.size());
                    for (size_t i = 0; i < rgba.size(); i += 4u) {
                        const unsigned a = rgba[i+3u];
                        proxy->glyphBgra[i] = static_cast<uint8_t>((rgba[i+2u]*a+127u)/255u);
                        proxy->glyphBgra[i+1u] = static_cast<uint8_t>((rgba[i+1u]*a+127u)/255u);
                        proxy->glyphBgra[i+2u] = static_cast<uint8_t>((rgba[i]*a+127u)/255u);
                        proxy->glyphBgra[i+3u] = rgba[i+3u];
                    }
                    ready->textMoveProxy = std::move(proxy);
                }
            } else {
                ready->bitmap = BuildLayerThumb(
                    *job.document, job.ref,
                    job.includeInteractionSource ? &ready->interactionSource : nullptr);
            }
        } catch (...) {}
        bool posted = false;
        {
            // CancelLayerThumbWork()/ShutdownLayerThumbWorkers use this same
            // queue mutex while invalidating the epoch. Holding it across the
            // final stale check and PostMessage makes the HWND transport
            // linearizable with close/drain; no raw result can be queued after
            // WM_DESTROY has drained the window.
            std::lock_guard<std::mutex> postLock(g_layerThumbQueueMutex);
            if (!g_layerThumbWorkersStop && !stale() && IsWindow(job.notify)) {
                posted = PostMessageW(job.notify, WM_APP_LAYER_THUMB_READY, 0,
                                      reinterpret_cast<LPARAM>(ready.get())) != FALSE;
            }
        }
        if (posted) {
            ready.release();
        } else {
            std::lock_guard lock(g_layerThumbMutex);
            g_layerThumbPending.erase(job.key);
        }
    }
}

void EnsureLayerThumbWorkers() {
    std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
    if (!g_layerThumbWorkers.empty()) return;
    g_layerThumbWorkersStop = false;
    constexpr size_t kWorkerCount = 2;
    for (size_t i = 0; i < kWorkerCount; ++i) {
        g_layerThumbWorkers.emplace_back(LayerThumbWorkerMain);
    }
}

void CancelLayerThumbWork() {
    g_textMoveProxyLive = false;
    g_textMoveProxy.reset();
    g_textMoveProxyDocument = 0;
    g_textMoveProxyLayer = -1;
    g_textMoveBackgroundBitmap.Reset();
    g_textMoveGlyphBitmap.Reset();
    std::vector<uint64_t> cancelledKeys;
    {
        std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
        g_layerThumbEpoch.fetch_add(1, std::memory_order_relaxed);
        cancelledKeys.reserve(g_layerThumbQueue.size());
        for (const auto& job : g_layerThumbQueue) cancelledKeys.push_back(job.key);
        g_layerThumbQueue.clear();
    }
    if (!cancelledKeys.empty()) {
        std::lock_guard lock(g_layerThumbMutex);
        for (uint64_t key : cancelledKeys) g_layerThumbPending.erase(key);
    }
}

void ShutdownLayerThumbWorkers() {
    {
        std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
        g_layerThumbEpoch.fetch_add(1, std::memory_order_relaxed);
        g_layerThumbWorkersStop = true;
        g_layerThumbQueue.clear();
    }
    g_layerThumbQueueCv.notify_all();
    for (auto& worker : g_layerThumbWorkers) {
        if (worker.joinable()) worker.join();
    }
    g_layerThumbWorkers.clear();
}

void RequestLayerThumbAsync(const UnifiedLayerRef& ref, bool includeInteractionSource = false) {
    if (!g_doc || ref.kind == UnifiedLayerKind::Other || !g_hwnd) return;

    const uint64_t revision = g_currentRevision;
    const uint64_t documentGeneration = g_documentGeneration;
    const uint64_t sessionGeneration = g_sessionGeneration;
    const uint64_t baseKey = LayerThumbKey(ref, revision, documentGeneration);
    const uint64_t key = includeInteractionSource
        ? (baseKey ^ 0x9e3779b97f4a7c15ull) : baseKey;
    {
        std::lock_guard lock(g_layerThumbMutex);
        if ((!includeInteractionSource && g_layerThumbCache.count(key)) ||
            g_layerThumbPending.count(key)) return;
        g_layerThumbPending.insert(key);
    }
    const int snapshotLayer = ref.kind == UnifiedLayerKind::Text
        ? static_cast<int>(ref.sourceIndex) : -1;
    auto snapshot = SnapshotPsdDocument(snapshotLayer);
    if (!snapshot) {
        std::lock_guard lock(g_layerThumbMutex);
        g_layerThumbPending.erase(key);
        return;
    }
    EnsureLayerThumbWorkers();
    LayerThumbJob job;
    job.document = std::move(snapshot);
    job.ref = ref;
    job.key = key;
    job.notify = g_hwnd;
    job.sessionGeneration = sessionGeneration;
    job.documentGeneration = documentGeneration;
    job.revision = revision;
    job.epoch = g_layerThumbEpoch.load(std::memory_order_relaxed);
    job.includeInteractionSource = includeInteractionSource;
    {
        std::lock_guard<std::mutex> lock(g_layerThumbQueueMutex);
        // Prioritize newest visible requests. Scrolling rapidly should not make the
        // current viewport wait behind dozens of thumbnails that are no longer seen.
        g_layerThumbQueue.push_front(std::move(job));
        constexpr size_t kMaximumQueuedThumbs = 24;
        while (g_layerThumbQueue.size() > kMaximumQueuedThumbs) {
            const uint64_t dropped = g_layerThumbQueue.back().key;
            g_layerThumbQueue.pop_back();
            std::lock_guard cacheLock(g_layerThumbMutex);
            g_layerThumbPending.erase(dropped);
        }
    }
    g_layerThumbQueueCv.notify_one();
}

void RequestTextMoveProxy(size_t index) {
    if (!g_doc || index >= g_doc->layerCount() || TextMoveProxyCurrent(index)) return;
    const auto found = std::find_if(g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
        [index](const UnifiedLayerRef& ref) {
            return ref.kind == UnifiedLayerKind::Text && ref.sourceIndex == index;
        });
    if (found != g_allUnifiedLayers.end()) RequestLayerThumbAsync(*found, true);
}

void RequestImageInteractionSourcesForRegion(size_t selectedIndex) {
    if (!g_doc || selectedIndex >= g_doc->imageLayerCount()) return;
    const auto& selected = g_doc->imageInfo(selectedIndex);
    const double roiLeft = std::min(selected.originalContainer.x, static_cast<double>(selected.left));
    const double roiTop = std::min(selected.originalContainer.y, static_cast<double>(selected.top));
    const double roiRight = std::max(
        selected.originalContainer.x + selected.originalContainer.width, static_cast<double>(selected.right));
    const double roiBottom = std::max(
        selected.originalContainer.y + selected.originalContainer.height, static_cast<double>(selected.bottom));
    constexpr size_t kMaxOverlappingSourcePrefetch = 8;
    size_t requested = 0;
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        auto& image = g_doc->imageInfo(i);
        if (i == selectedIndex) continue;
        const bool overlaps = image.visible && image.right > roiLeft && image.left < roiRight &&
            image.bottom > roiTop && image.top < roiBottom;
        if (!overlaps) {
            image.interactionSourcePreview.reset();
            continue;
        }
        if (requested >= kMaxOverlappingSourcePrefetch || image.originalRaster || image.interactionSourcePreview) continue;
        UnifiedLayerRef sourceRef;
        sourceRef.kind = UnifiedLayerKind::Image;
        sourceRef.sourceIndex = i;
        sourceRef.stackIndex = image.stackIndex;
        RequestLayerThumbAsync(sourceRef, true);
        ++requested;
    }
}

std::shared_ptr<LayerThumbBitmap> CachedLayerThumb(const UnifiedLayerRef& ref) {
    const uint64_t key = CurrentLayerThumbKey(ref);
    std::lock_guard lock(g_layerThumbMutex);
    const auto it = g_layerThumbCache.find(key);
    return it == g_layerThumbCache.end() ? std::shared_ptr<LayerThumbBitmap>{} : it->second;
}

size_t BatchKey(UnifiedLayerKind kind, size_t index) {
    const size_t tag = kind == UnifiedLayerKind::Text ? 1u : 2u;
    return (tag << (sizeof(size_t) * 8u - 3u)) ^ index;
}

bool DecodeBatchKey(size_t key, UnifiedLayerKind& kind, size_t& index) {
    const size_t shift = sizeof(size_t) * 8u - 3u;
    const size_t tag = key >> shift;
    const size_t mask = (static_cast<size_t>(1) << shift) - 1u;
    index = key & mask;
    if (tag == 1u) { kind = UnifiedLayerKind::Text; return true; }
    if (tag == 2u) { kind = UnifiedLayerKind::Image; return true; }
    return false;
}

std::wstring BatchCurrentContent(UnifiedLayerKind kind, size_t index) {
    if (!g_doc) return {};
    if (kind == UnifiedLayerKind::Text && index < g_doc->layerCount()) return g_doc->info(index).editedText;
    if (kind == UnifiedLayerKind::Image && index < g_doc->imageLayerCount()) {
        const auto& ii = g_doc->imageInfo(index);
        return ii.replacementPath.empty() ? L"(原图片)" : ii.replacementPath;
    }
    return {};
}

void PopulateBatchList() {
    if (!g_batchList || !g_doc) return;
    ListView_DeleteAllItems(g_batchList);
    const std::wstring query = g_batchSearchEdit ? Lower(GetWindowTextString(g_batchSearchEdit)) : std::wstring{};
    const int filter = g_batchFilterCombo ? static_cast<int>(SendMessageW(g_batchFilterCombo, CB_GETCURSEL, 0, 0)) : 0;
    int row = 0;
    for (const auto& ref : g_allUnifiedLayers) {
        if (ref.kind != UnifiedLayerKind::Text && ref.kind != UnifiedLayerKind::Image) continue;
        if (filter == 1 && ref.kind != UnifiedLayerKind::Text) continue;
        if (filter == 2 && ref.kind != UnifiedLayerKind::Image) continue;
        std::wstring layerName;
        if (ref.kind == UnifiedLayerKind::Text) layerName = g_doc->info(ref.sourceIndex).editedName;
        else layerName = g_doc->imageInfo(ref.sourceIndex).editedName;
        const std::wstring current = BatchCurrentContent(ref.kind, ref.sourceIndex);
        if (!query.empty() && Lower(layerName + L" " + current).find(query) == std::wstring::npos) continue;
        const size_t key = BatchKey(ref.kind, ref.sourceIndex);
        LVITEMW item{}; item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE; item.iItem = row; item.iImage = 0;
        std::wstring number = std::to_wstring(row + 1);
        item.pszText = number.data(); item.lParam = static_cast<LPARAM>(key);
        ListView_InsertItem(g_batchList, &item);
        ListView_SetItemText(g_batchList, row, 1, const_cast<wchar_t*>(ref.kind == UnifiedLayerKind::Text ? L"T" : L"图"));
        ListView_SetItemText(g_batchList, row, 2, layerName.data());
        std::wstring compact = current; if (compact.size() > 120) compact = compact.substr(0,120) + L"…";
        ListView_SetItemText(g_batchList, row, 3, compact.data());
        const auto staged = g_batchPending.find(key);
        std::wstring next = staged == g_batchPending.end() ? L"" : staged->second.newContent;
        ListView_SetItemText(g_batchList, row, 4, next.data());
        ++row;
    }
}

std::optional<std::pair<UnifiedLayerKind,size_t>> SelectedBatchRef() {
    if (!g_batchList) return std::nullopt;
    const int row = ListView_GetNextItem(g_batchList, -1, LVNI_SELECTED);
    if (row < 0) return std::nullopt;
    LVITEMW item{}; item.mask = LVIF_PARAM; item.iItem = row;
    if (!ListView_GetItem(g_batchList, &item)) return std::nullopt;
    UnifiedLayerKind kind{}; size_t index=0;
    if (!DecodeBatchKey(static_cast<size_t>(item.lParam), kind, index)) return std::nullopt;
    return std::make_pair(kind,index);
}

void StageBatchCurrentRow() {
    const auto selected = SelectedBatchRef();
    if (!selected) return;
    const std::wstring value = GetWindowTextString(g_batchNewContentEdit);
    if (value.empty()) return;
    const size_t key = BatchKey(selected->first, selected->second);
    g_batchPending[key] = BatchPendingEdit{selected->first, selected->second, value};
    PopulateBatchList();
}

void ChooseBatchImage() {
    const auto selected = SelectedBatchRef();
    if (!selected || selected->first != UnifiedLayerKind::Image) return;
    wchar_t fileBuf[32768]{};
    const wchar_t* filter = L"图片 (*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0\0";
    OPENFILENAMEW ofn{}; ofn.lStructSize=sizeof(ofn); ofn.hwndOwner=g_hwnd; ofn.lpstrFilter=filter;
    ofn.lpstrFile=fileBuf; ofn.nMaxFile=static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) SetWindowTextW(g_batchNewContentEdit, fileBuf);
}

void ConfirmBatchEdits() {
    if (!g_doc || g_batchPending.empty()) return;
    if (!g_fontCatalogReady && std::any_of(g_batchPending.begin(), g_batchPending.end(), [](const auto& item) {
        return item.second.kind == UnifiedLayerKind::Text;
    })) { SetPsdOperationStatus(L"系统字体尚未就绪，暂不能批量修改文字。"); return; }
    for (const auto& [key, edit] : g_batchPending) {
        (void)key;
        if (edit.kind != UnifiedLayerKind::Text) continue;
        const auto capability = TextVisualEditCapability(*g_doc, edit.sourceIndex);
        if (!capability) {
            SetPsdOperationStatus(L"未执行批量修改：" + capability.reason);
            return;
        }
    }
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    auto working = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline || !working) {
        SetPsdOperationStatus(L"无法创建批量修改快照，本次批量修改未应用。");
        return;
    }

    // One embedded Smart Object source may have multiple placed instances.
    // Batch staging must not silently pick an arbitrary replacement when two
    // rows for the same shared source request different files.
    std::unordered_map<std::wstring, std::wstring> stagedSmartSources;
    for (const auto& [key, edit] : g_batchPending) {
        (void)key;
        if (edit.kind != UnifiedLayerKind::Image || edit.sourceIndex >= working->imageLayerCount()) continue;
        const auto& ii = working->imageInfo(edit.sourceIndex);
        if (!ii.smartObjectEmbedded || ii.smartObjectId.empty()) continue;
        const std::wstring normalized = std::filesystem::path(edit.newContent).lexically_normal().wstring();
        auto [it, inserted] = stagedSmartSources.emplace(ii.smartObjectId, normalized);
        if (!inserted && _wcsicmp(it->second.c_str(), normalized.c_str()) != 0) {
            MessageBoxW(g_hwnd,
                L"同一个嵌入智能对象的多个实例被指定了不同替换图。\n\n"
                L"这些实例共享源内容，请在本次批量修改中使用同一张替换图。",
                L"批量修改", MB_OK | MB_ICONWARNING);
            return;
        }
    }

    try {
        for (const auto& [key, edit] : g_batchPending) {
            if (edit.kind == UnifiedLayerKind::Text && edit.sourceIndex < working->layerCount()) {
                auto& li = working->info(edit.sourceIndex);
                li.editedText = edit.newContent;
                RecomputeTextLayerDirty(li);
            } else if (edit.kind == UnifiedLayerKind::Image && edit.sourceIndex < working->imageLayerCount()) {
                auto& ii = working->imageInfo(edit.sourceIndex);
                if (!working->imageSourceReplacementCapability(edit.sourceIndex)) continue;
                auto decoded = std::make_shared<DecodedReplacementImage>(LoadReplacementImageWic(std::filesystem::path(edit.newContent)));
                ii.sourceImage = std::move(decoded); ii.replacementPath = edit.newContent;
                ii.sourceWidth = ii.sourceImage->width; ii.sourceHeight = ii.sourceImage->height;
                ii.fitMode = ImageFitMode::Cover; ii.userScale = 1.0; ii.offsetX = ii.offsetY = 0.0; ii.imageRotation = 0.0;
                ii.pendingRaster.reset(); ii.dirty = true;
                if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
                    for (size_t j = 0; j < working->imageLayerCount(); ++j) {
                        if (j == edit.sourceIndex) continue;
                        auto& other = working->imageInfo(j);
                        if (!other.smartObjectEmbedded || other.smartObjectId != ii.smartObjectId) continue;
                        // Shared source only; placement/container transforms stay instance-local.
                        other.sourceImage = ii.sourceImage;
                        other.replacementPath = ii.replacementPath;
                        other.sourceWidth = ii.sourceWidth;
                        other.sourceHeight = ii.sourceHeight;
                        other.pendingRaster.reset();
                        other.dirty = true;
                    }
                }
            }
        }
    } catch (const std::exception& e) {
        MessageBoxW(g_hwnd, (L"批量修改失败，未提交：\n" + Utf8ToWide(e.what())).c_str(), L"批量修改", MB_OK|MB_ICONERROR);
        return;
    }
    g_doc = std::move(working);
    g_batchPending.clear();
    CommitOperationFromBaseline(std::move(baseline), L"批量修改");
    ReloadWorkspaceAfterSnapshot(g_editorMode, g_selectedLayer, g_selectedImageLayer);
    PopulateBatchList();
}

RECT ImagePreviewDrawRect(HWND hwnd) {
    if (g_exitAnimationActive && g_hostImageRectValid &&
        g_exitAnimationStartRect.right > g_exitAnimationStartRect.left &&
        g_exitAnimationStartRect.bottom > g_exitAnimationStartRect.top) {
        return qiewer::editorshell::EntryAnimatedRect(
            g_hostImageRect, g_exitAnimationStartRect, g_exitAnimationStartedAt);
    }
    RECT rc{};
    GetClientRect(hwnd, &rc);
    RECT canvas = g_canvasRect;
    if (canvas.right <= canvas.left || canvas.bottom <= canvas.top)
        canvas = rc;
    if (!g_psdDocumentViewportReady && g_hostImageRectValid &&
        g_hostImageRect.right > g_hostImageRect.left &&
        g_hostImageRect.bottom > g_hostImageRect.top) {
        const double sourceW = static_cast<double>(g_hostImageRect.right - g_hostImageRect.left);
        const double sourceH = static_cast<double>(g_hostImageRect.bottom - g_hostImageRect.top);
        const double scale = std::min(
            static_cast<double>(std::max(1L, canvas.right - canvas.left)) / sourceW,
            static_cast<double>(std::max(1L, canvas.bottom - canvas.top)) / sourceH);
        const int width = std::max(1, static_cast<int>(std::lround(sourceW * scale)));
        const int height = std::max(1, static_cast<int>(std::lround(sourceH * scale)));
        const int x = canvas.left + ((canvas.right - canvas.left) - width) / 2;
        const int y = canvas.top + ((canvas.bottom - canvas.top) - height) / 2;
        return qiewer::editorshell::EntryAnimatedRect(RECT{x,y,x+width,y+height},g_hostImageRect,g_entryAnimationStartedAt);
    }
    // RECT fields are Win32 LONG. Avoid STL template deduction entirely.
    int cw = static_cast<int>(canvas.right - canvas.left);
    int ch = static_cast<int>(canvas.bottom - canvas.top);
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    RECT out{canvas.left + 8, canvas.top + 8, canvas.right - 8, canvas.bottom - 8};
    if (g_imageCompositedPreview.width == 0 || g_imageCompositedPreview.height == 0) return qiewer::editorshell::EntryAnimatedRect(out,g_hostImageRect,g_entryAnimationStartedAt);
    const double s = std::min(
        static_cast<double>(std::max(1, cw - 16)) / g_imageCompositedPreview.width,
        static_cast<double>(std::max(1, ch - 16)) / g_imageCompositedPreview.height);
    const int dw = std::max(1, static_cast<int>(std::lround(g_imageCompositedPreview.width * s)));
    const int dh = std::max(1, static_cast<int>(std::lround(g_imageCompositedPreview.height * s)));
    out.left = canvas.left + (cw - dw) / 2;
    out.top = canvas.top + (ch - dh) / 2;
    out.right = out.left + dw;
    out.bottom = out.top + dh;
    if (std::isfinite(g_canvasZoom) && g_canvasZoom > 0.0 &&
        std::fabs(g_canvasZoom - 1.0) > 1e-9) {
        const double cx = (out.left + out.right) * 0.5;
        const double cy = (out.top + out.bottom) * 0.5;
        const double zoomedW = static_cast<double>(out.right - out.left) * g_canvasZoom;
        const double zoomedH = static_cast<double>(out.bottom - out.top) * g_canvasZoom;
        out.left = static_cast<LONG>(std::lround(cx - zoomedW * 0.5));
        out.top = static_cast<LONG>(std::lround(cy - zoomedH * 0.5));
        out.right = out.left + std::max<LONG>(1, static_cast<LONG>(std::lround(zoomedW)));
        out.bottom = out.top + std::max<LONG>(1, static_cast<LONG>(std::lround(zoomedH)));
    }
    return qiewer::editorshell::EntryAnimatedRect(out,g_hostImageRect,g_entryAnimationStartedAt);
}

constexpr double kPsdCanvasZoomMinimum = 0.25;
constexpr double kPsdCanvasZoomMaximum = 8.0;

bool ZoomPsdCanvasByWheel(HWND preview, WPARAM wParam, LPARAM lParam) {
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (!delta) return false;
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (!preview || !ScreenToClient(preview, &point)) return false;
    if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
        !PtInRect(&g_canvasRect, point)) return false;
    const double next = std::clamp(
        g_canvasZoom * std::pow(1.10, static_cast<double>(delta) / WHEEL_DELTA),
        kPsdCanvasZoomMinimum, kPsdCanvasZoomMaximum);
    if (std::fabs(next - g_canvasZoom) < 1e-9) return true;
    g_canvasZoom = next;
    if (preview) {
        RECT damage = g_canvasRect;
        InvalidateRect(preview, &damage, FALSE);
    }
    return true;
}

uint8_t CheckerboardSample(uint32_t x, uint32_t y) noexcept {
    constexpr uint32_t kTileSize = 10u;
    constexpr uint8_t kLight = 232u;
    constexpr uint8_t kDark = 196u;
    return ((((x / kTileSize) + (y / kTileSize)) & 1u) != 0u) ? kDark : kLight;
}

void ConvertRasterToBgra(const psdtext::RgbRaster& src, std::vector<uint8_t>& dst) {
    dst.resize(static_cast<size_t>(src.width) * src.height * 4u);
    const bool hasAlpha = src.alpha.size() == static_cast<size_t>(src.width) * src.height;
    const size_t pixels = static_cast<size_t>(src.width) * src.height;
    if (!hasAlpha) {
        // Photoshop merged previews are normally opaque. Keep the common path
        // to one tight RGB->BGRA swizzle with no checkerboard divisions.
        for (size_t px = 0; px < pixels; ++px) {
            const size_t i = px * 3u;
            const size_t j = px * 4u;
            dst[j + 0] = src.rgb[i + 2];
            dst[j + 1] = src.rgb[i + 1];
            dst[j + 2] = src.rgb[i + 0];
            dst[j + 3] = 255;
        }
        return;
    }

    // Transparent replacement margins are shown as a checkerboard instead of
    // silently reusing the old Smart Object pixels. Iterate by rows so x/y do
    // not require modulo/division for every pixel.
    for (uint32_t y = 0; y < src.height; ++y) {
        for (uint32_t x = 0; x < src.width; ++x) {
            const size_t px = static_cast<size_t>(y) * src.width + x;
            const size_t i = px * 3u;
            const size_t j = px * 4u;
            const uint32_t a = src.alpha[px];
            const uint8_t checker = CheckerboardSample(x, y);
            const uint32_t ia = 255u - a;
            dst[j + 0] = static_cast<uint8_t>((static_cast<uint32_t>(src.rgb[i + 2]) * a +
                                               static_cast<uint32_t>(checker) * ia + 127u) / 255u);
            dst[j + 1] = static_cast<uint8_t>((static_cast<uint32_t>(src.rgb[i + 1]) * a +
                                               static_cast<uint32_t>(checker) * ia + 127u) / 255u);
            dst[j + 2] = static_cast<uint8_t>((static_cast<uint32_t>(src.rgb[i + 0]) * a +
                                               static_cast<uint32_t>(checker) * ia + 127u) / 255u);
            dst[j + 3] = 255;
        }
    }
}

void ConvertPreviewToBgra() {
    ConvertRasterToBgra(g_imageCompositedPreview, g_imagePreviewBgra);
}

void CompositePremultipliedBgraOverCheckerboard(
    std::vector<uint8_t>& bgra,
    uint32_t width,
    uint32_t height) {
    if (width == 0 || height == 0) return;
    const size_t pixels = static_cast<size_t>(width) * height;
    if (bgra.size() < pixels * 4u) return;
    bool hasAlpha = false;
    for (size_t px = 0; px < pixels; ++px) {
        if (bgra[px * 4u + 3u] < 255u) {
            hasAlpha = true;
            break;
        }
    }
    if (!hasAlpha) return;

    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t j = (static_cast<size_t>(y) * width + x) * 4u;
            const uint32_t a = bgra[j + 3u];
            if (a == 255u) continue;
            const uint8_t checker = CheckerboardSample(x, y);
            const uint32_t bg = (static_cast<uint32_t>(checker) * (255u - a) + 127u) / 255u;
            bgra[j + 0u] = static_cast<uint8_t>((std::min)(255u, static_cast<uint32_t>(bgra[j + 0u]) + bg));
            bgra[j + 1u] = static_cast<uint8_t>((std::min)(255u, static_cast<uint32_t>(bgra[j + 1u]) + bg));
            bgra[j + 2u] = static_cast<uint8_t>((std::min)(255u, static_cast<uint32_t>(bgra[j + 2u]) + bg));
            bgra[j + 3u] = 255u;
        }
    }
}

// Preview parity rule: replacement deltas must be solved at the native merged
// composite resolution. Downscaling the old Photoshop composite first mixes
// transparent/antialiased old Smart Object pixels into neighbouring pixels;
// subtracting the layer afterwards can then leave a visible old-image outline.
// Downscale only the finished composited result, using premultiplied alpha.
psdtext::RgbRaster ResizeRasterForPreview(
    const psdtext::RgbRaster& src,
    uint32_t maxEdge) {
    if (src.width == 0 || src.height == 0 || src.rgb.empty()) return {};
    if (maxEdge == 0 || std::max(src.width, src.height) <= maxEdge) return src;

    const double scale =
        static_cast<double>(maxEdge) /
        static_cast<double>(std::max(src.width, src.height));
    const uint32_t outW = std::max<uint32_t>(
        1u, static_cast<uint32_t>(std::lround(src.width * scale)));
    const uint32_t outH = std::max<uint32_t>(
        1u, static_cast<uint32_t>(std::lround(src.height * scale)));
    const bool hasAlpha =
        src.alpha.size() == static_cast<size_t>(src.width) * src.height;

    psdtext::RgbRaster out;
    out.width = outW;
    out.height = outH;
    out.rgb.resize(static_cast<size_t>(outW) * outH * 3u);
    if (hasAlpha) out.alpha.resize(static_cast<size_t>(outW) * outH);

    struct AxisSample {
        uint32_t i0 = 0;
        uint32_t i1 = 0;
        float w = 0.0f;
    };
    std::vector<AxisSample> xmap(outW);
    for (uint32_t x = 0; x < outW; ++x) {
        const double fx = ((static_cast<double>(x) + 0.5) * src.width / outW) - 0.5;
        const int raw0 = static_cast<int>(std::floor(fx));
        const int raw1 = raw0 + 1;
        xmap[x].i0 = static_cast<uint32_t>(std::clamp(raw0, 0, static_cast<int>(src.width) - 1));
        xmap[x].i1 = static_cast<uint32_t>(std::clamp(raw1, 0, static_cast<int>(src.width) - 1));
        xmap[x].w = static_cast<float>(fx - raw0);
    }

    // Precomputing X taps removes millions of floor/clamp/lambda calls from
    // every exact-preview downscale. Opaque Photoshop merged composites take
    // the simpler RGB-only branch; the alpha branch keeps premultiplied math.
    for (uint32_t y = 0; y < outH; ++y) {
        const double fy = ((static_cast<double>(y) + 0.5) * src.height / outH) - 0.5;
        const int rawY0 = static_cast<int>(std::floor(fy));
        const int rawY1 = rawY0 + 1;
        const uint32_t y0 = static_cast<uint32_t>(std::clamp(rawY0, 0, static_cast<int>(src.height) - 1));
        const uint32_t y1 = static_cast<uint32_t>(std::clamp(rawY1, 0, static_cast<int>(src.height) - 1));
        const float wy = static_cast<float>(fy - rawY0);
        const float iy = 1.0f - wy;
        const uint8_t* row0 = src.rgb.data() + static_cast<size_t>(y0) * src.width * 3u;
        const uint8_t* row1 = src.rgb.data() + static_cast<size_t>(y1) * src.width * 3u;
        const uint8_t* arow0 = hasAlpha ? src.alpha.data() + static_cast<size_t>(y0) * src.width : nullptr;
        const uint8_t* arow1 = hasAlpha ? src.alpha.data() + static_cast<size_t>(y1) * src.width : nullptr;
        uint8_t* dst = out.rgb.data() + static_cast<size_t>(y) * outW * 3u;
        uint8_t* adst = hasAlpha ? out.alpha.data() + static_cast<size_t>(y) * outW : nullptr;

        for (uint32_t x = 0; x < outW; ++x) {
            const auto& xm = xmap[x];
            const float wx = xm.w;
            const float ix = 1.0f - wx;
            const float w00 = ix * iy;
            const float w10 = wx * iy;
            const float w01 = ix * wy;
            const float w11 = wx * wy;
            const uint8_t* p00 = row0 + static_cast<size_t>(xm.i0) * 3u;
            const uint8_t* p10 = row0 + static_cast<size_t>(xm.i1) * 3u;
            const uint8_t* p01 = row1 + static_cast<size_t>(xm.i0) * 3u;
            const uint8_t* p11 = row1 + static_cast<size_t>(xm.i1) * 3u;

            if (!hasAlpha) {
                for (int c = 0; c < 3; ++c) {
                    const float v = w00 * p00[c] + w10 * p10[c] +
                                    w01 * p01[c] + w11 * p11[c];
                    dst[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] =
                        static_cast<uint8_t>(std::clamp<int>(
                            static_cast<int>(v + 0.5f), 0, 255));
                }
                continue;
            }

            const float a00 = arow0[xm.i0] / 255.0f;
            const float a10 = arow0[xm.i1] / 255.0f;
            const float a01 = arow1[xm.i0] / 255.0f;
            const float a11 = arow1[xm.i1] / 255.0f;
            const float outA = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
            for (int c = 0; c < 3; ++c) {
                const float premul = w00 * p00[c] * a00 + w10 * p10[c] * a10 +
                                     w01 * p01[c] * a01 + w11 * p11[c] * a11;
                const float straight = outA > 1e-8f ? premul / outA : 0.0f;
                dst[static_cast<size_t>(x) * 3u + static_cast<size_t>(c)] =
                    static_cast<uint8_t>(std::clamp<int>(
                        static_cast<int>(straight + 0.5f), 0, 255));
            }
            adst[x] = static_cast<uint8_t>(std::clamp<int>(
                static_cast<int>(outA * 255.0f + 0.5f), 0, 255));
        }
    }
    return out;
}

struct CachedLowerBackdrop {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<uint8_t> rgb;
    std::vector<uint8_t> alpha;
    bool approximate = false;
};

struct CachedTransmittance {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::vector<uint8_t> values;
    bool usedApproximation = false;
    bool vectorMaskApprox = false;
    bool clippingHandled = false;
};

struct PreviewCompositorCache {
    std::unordered_map<uint64_t, std::shared_ptr<const CachedLowerBackdrop>> lowerBackdrops;
    std::unordered_map<uint64_t, std::shared_ptr<const CachedTransmittance>> transmittance;

    void trim() {
        // The cache is worker-local. Four entries cover the common selected
        // Smart Object/shared-instance cases without retaining many native-size
        // alpha/backdrop buffers after the user moves to unrelated layers.
        if (lowerBackdrops.size() > 4) lowerBackdrops.clear();
        if (transmittance.size() > 4) transmittance.clear();
    }
};

uint64_t PreviewHashMix(uint64_t h, uint64_t v) {
    return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}

uint64_t PreviewHashDouble(double v) {
    return static_cast<uint64_t>(std::hash<double>{}(v));
}

uint64_t PreviewHashImageLayer(uint64_t h, const ImageLayerUiInfo& ii) {
    h = PreviewHashMix(h, ii.stackIndex);
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.visible));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.adjustmentOrFill));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.curvesAdjustment));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.left));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.top));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.right));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.bottom));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.opacity));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.clipping));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.hasPixelMask));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.hasVectorMask));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.hasLayerEffects));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::string>{}(ii.blendMode)));
    h = PreviewHashMix(h, reinterpret_cast<uintptr_t>(ii.sourceImage.get()));
    h = PreviewHashMix(h, reinterpret_cast<uintptr_t>(ii.originalRaster.get()));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(ii.replacementPath)));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(ii.smartObjectId)));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.dirty));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.sourceWidth));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.sourceHeight));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.fitMode));
    h = PreviewHashMix(h, PreviewHashDouble(ii.userScale));
    h = PreviewHashMix(h, PreviewHashDouble(ii.offsetX));
    h = PreviewHashMix(h, PreviewHashDouble(ii.offsetY));
    h = PreviewHashMix(h, PreviewHashDouble(ii.imageRotation));
    h = PreviewHashMix(h, static_cast<uint64_t>(ii.containerMode));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.x));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.y));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.width));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.height));
    h = PreviewHashMix(h, PreviewHashDouble(ii.currentContainer.rotation));
    if (ii.curvesAdjustment && ii.curves.valid) {
        for (size_t c = 0; c < ii.curves.has_lut.size(); ++c) {
            h = PreviewHashMix(h, static_cast<uint64_t>(ii.curves.has_lut[c]));
            if (!ii.curves.has_lut[c]) continue;
            // Four 256-byte LUTs are tiny compared with even a single image row;
            // hash them so cache reuse never survives a Curves content change.
            for (uint8_t v : ii.curves.lut[c]) h = PreviewHashMix(h, v);
        }
    }
    return h;
}

uint64_t PreviewHashTextLayer(uint64_t h, const LayerInfo& li) {
    h = PreviewHashMix(h, li.stackIndex);
    h = PreviewHashMix(h, static_cast<uint64_t>(li.visible));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.opacity));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.clipping));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.hasVectorMask));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.hasLayerEffects));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::string>{}(li.blendMode)));
    h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(li.editedText)));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.fontChanged));
    h = PreviewHashMix(h, static_cast<uint64_t>(li.fontSizeChanged));
    h = PreviewHashMix(h, PreviewHashDouble(li.editedFontSize));
    if (li.chosenFontPs) {
        h = PreviewHashMix(h, static_cast<uint64_t>(std::hash<std::wstring>{}(*li.chosenFontPs)));
    }
    return h;
}

uint64_t LowerBackdropCacheKey(
    const ITextDocument& doc, size_t targetIndex, uint32_t canvasW, uint32_t canvasH,
    int roiX0, int roiY0, int roiX1, int roiY1) {
    const auto& target = doc.imageInfo(targetIndex);
    uint64_t h = 0xcbf29ce484222325ull;
    h = PreviewHashMix(h, 0x4c4f574552ull); // LOWER
    h = PreviewHashMix(h, targetIndex);
    h = PreviewHashMix(h, target.stackIndex);
    h = PreviewHashMix(h, canvasW);
    h = PreviewHashMix(h, canvasH);
    h = PreviewHashMix(h, doc.documentWidth());
    h = PreviewHashMix(h, doc.documentHeight());
    h = PreviewHashMix(h, static_cast<uint64_t>(roiX0));
    h = PreviewHashMix(h, static_cast<uint64_t>(roiY0));
    h = PreviewHashMix(h, static_cast<uint64_t>(roiX1));
    h = PreviewHashMix(h, static_cast<uint64_t>(roiY1));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.x));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.y));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.width));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.height));
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& ii = doc.imageInfo(i);
        if (ii.visible && ii.stackIndex < target.stackIndex) {
            h = PreviewHashMix(h, i);
            h = PreviewHashImageLayer(h, ii);
        }
    }
    for (size_t i = 0; i < doc.layerCount(); ++i) {
        const auto& li = doc.info(i);
        if (li.visible && li.stackIndex < target.stackIndex) {
            h = PreviewHashMix(h, i);
            h = PreviewHashTextLayer(h, li);
        }
    }
    return h;
}

uint64_t TransmittanceCacheKey(
    const ITextDocument& doc, size_t targetIndex, uint32_t canvasW, uint32_t canvasH) {
    const auto& target = doc.imageInfo(targetIndex);
    uint64_t h = 0xcbf29ce484222325ull;
    h = PreviewHashMix(h, 0x5550504552ull); // UPPER
    h = PreviewHashMix(h, targetIndex);
    h = PreviewHashMix(h, target.stackIndex);
    h = PreviewHashMix(h, static_cast<uint64_t>(target.left));
    h = PreviewHashMix(h, static_cast<uint64_t>(target.top));
    h = PreviewHashMix(h, static_cast<uint64_t>(target.right));
    h = PreviewHashMix(h, static_cast<uint64_t>(target.bottom));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.x));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.y));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.width));
    h = PreviewHashMix(h, PreviewHashDouble(target.originalContainer.height));
    h = PreviewHashMix(h, canvasW);
    h = PreviewHashMix(h, canvasH);
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        if (i == targetIndex) continue;
        const auto& ii = doc.imageInfo(i);
        if (ii.visible && ii.stackIndex > target.stackIndex && !ii.adjustmentOrFill) {
            h = PreviewHashMix(h, i);
            h = PreviewHashImageLayer(h, ii);
        }
    }
    for (size_t i = 0; i < doc.layerCount(); ++i) {
        const auto& li = doc.info(i);
        if (li.visible && li.stackIndex > target.stackIndex) {
            h = PreviewHashMix(h, i);
            h = PreviewHashTextLayer(h, li);
        }
    }
    return h;
}

bool CompositeImageEditsIntoDocument(
    const ITextDocument& doc,
    psdtext::RgbRaster& canvas,
    const std::unordered_set<size_t>* transparentReplacementLayers = nullptr,
    std::wstring* outNote = nullptr,
    const std::atomic<uint64_t>* generation = nullptr,
    uint64_t expectedGeneration = 0,
    const psdtext::RgbRaster* mergedTruthSource = nullptr,
    PreviewCompositorCache* compositorCache = nullptr,
    bool useInteractionSourcePreview = false) {
    auto cancelled = [&]() -> bool {
        return generation && generation->load(std::memory_order_relaxed) != expectedGeneration;
    };
    if (canvas.width == 0 || canvas.height == 0 || cancelled()) return false;
    const uint32_t docW = doc.documentWidth();
    const uint32_t docH = doc.documentHeight();
    if (docW == 0 || docH == 0) return false;
    std::wstring noteOut;

    std::vector<size_t> replacements;
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& image = doc.imageInfo(i);
        const bool suppressed = transparentReplacementLayers &&
            transparentReplacementLayers->contains(i);
        if (image.sourceImage || ImageContentTransformChanged(image) ||
            ImageContainerChanged(image) || suppressed) replacements.push_back(i);
    }
    if (replacements.empty()) {
        if (outNote) outNote->clear();
        return true;
    }

    // The Photoshop-saved merged composite is the visual source of truth.
    // Rebuilding the whole PSD stack ourselves loses adjustment layers, group
    // semantics, Smart Filters and vector masks. Instead, compute each edited
    // image layer's old-to-current contribution delta over the union of its
    // original/current bounds and attenuate it by the alpha coverage above it.
    // Preview callers already own an immutable Photoshop merged baseline. Use
    // that buffer directly instead of cloning the full RGB frame a second time.
    // Export/standalone callers can omit it and keep the old self-contained path.
    std::vector<uint8_t> mergedTruthOwned;
    const std::vector<uint8_t>* mergedTruthPtr = nullptr;
    if (mergedTruthSource &&
        mergedTruthSource->width == canvas.width &&
        mergedTruthSource->height == canvas.height &&
        mergedTruthSource->rgb.size() == canvas.rgb.size()) {
        mergedTruthPtr = &mergedTruthSource->rgb;
    } else {
        mergedTruthOwned = canvas.rgb;
        mergedTruthPtr = &mergedTruthOwned;
    }
    const auto& mergedTruth = *mergedTruthPtr;
    const double sxDoc = static_cast<double>(canvas.width) / docW;
    const double syDoc = static_cast<double>(canvas.height) / docH;
    const size_t canvasPixels = static_cast<size_t>(canvas.width) * canvas.height;

    bool usedApproximation = false;
    bool alphaChanged = false;
    bool unsupportedTargetBlend = false;
    bool vectorMaskApprox = false;
    bool clippingApprox = false;
    bool clippingHandled = false;
    bool curvesApplied = false;
    bool curvesSkipped = false;
    bool alphaDropBackdropSolved = false;
    bool lowerBackdropApprox = false;

    // Cache current image rasters. For edited layers this is the transformed
    // source at preview/export resolution; otherwise it is the original
    // Photoshop layer pixel cache (with ordinary pixel mask already applied by
    // psd_text_core).
    std::vector<std::optional<psdtext::ImageRaster>> currentImage(
        doc.imageLayerCount());
    std::vector<std::optional<psdtext::AlphaMaskRaster>> layerMasks(
        doc.imageLayerCount());
    std::vector<bool> layerMaskFetched(doc.imageLayerCount(), false);

    auto getLayerMask = [&](size_t index) -> const psdtext::AlphaMaskRaster* {
        if (index >= layerMasks.size()) return nullptr;
        if (!layerMaskFetched[index]) {
            layerMaskFetched[index] = true;
            layerMasks[index] = doc.originalImageMask(index);
        }
        return layerMasks[index] ? &*layerMasks[index] : nullptr;
    };

    auto getCurrentImage = [&](size_t index) -> const psdtext::ImageRaster* {
        if (index >= currentImage.size()) return nullptr;
        if (currentImage[index]) return &*currentImage[index];

        auto& ii = doc.imageInfo(index);
        const bool suppressed = transparentReplacementLayers && transparentReplacementLayers->contains(index);
        const bool needsTransform = ii.sourceImage || ImageContentTransformChanged(ii) || ImageContainerChanged(ii);
        if (suppressed) {
            const int64_t fullW = static_cast<int64_t>(ii.right) - ii.left;
            const int64_t fullH = static_cast<int64_t>(ii.bottom) - ii.top;
            if (fullW <= 0 || fullH <= 0) return nullptr;
            const uint32_t tw = std::max<uint32_t>(1u, static_cast<uint32_t>(std::max<long long>(1ll, std::llround(fullW * sxDoc))));
            const uint32_t th = std::max<uint32_t>(1u, static_cast<uint32_t>(std::max<long long>(1ll, std::llround(fullH * syDoc))));
            psdtext::ImageRaster transparent;
            transparent.width = tw;
            transparent.height = th;
            transparent.rgba.assign(static_cast<size_t>(tw) * th * 4u, 0u);
            currentImage[index] = std::move(transparent);
            return &*currentImage[index];
        }
        if (needsTransform) {
            const int64_t fullW = static_cast<int64_t>(ii.right) - ii.left;
            const int64_t fullH = static_cast<int64_t>(ii.bottom) - ii.top;
            if (fullW <= 0 || fullH <= 0) return nullptr;
            const uint32_t tw = std::max<uint32_t>(
                1u, static_cast<uint32_t>(std::max<long long>(
                    1ll, std::llround(fullW * sxDoc))));
            const uint32_t th = std::max<uint32_t>(
                1u, static_cast<uint32_t>(std::max<long long>(
                    1ll, std::llround(fullH * syDoc))));

            std::shared_ptr<DecodedReplacementImage> effectiveSource = ii.sourceImage;
            if (!effectiveSource && useInteractionSourcePreview) {
                effectiveSource = ii.interactionSourcePreview;
                if (!effectiveSource && ii.originalRaster) {
                    auto decoded = std::make_shared<DecodedReplacementImage>();
                    decoded->width = ii.originalRaster->width;
                    decoded->height = ii.originalRaster->height;
                    decoded->rgba = ii.originalRaster->rgba;
                    effectiveSource = std::move(decoded);
                }
            }
            if (!effectiveSource) {
                if (useInteractionSourcePreview) return nullptr;
                auto original = doc.originalImageRaster(index);
                if (!original) return nullptr;
                auto decoded = std::make_shared<DecodedReplacementImage>();
                decoded->width = original->width;
                decoded->height = original->height;
                decoded->rgba = std::move(original->rgba);
                effectiveSource = std::move(decoded);
            }
            ImageTransform transform;
            transform.fit_mode = ii.sourceImage ? ii.fitMode : ImageFitMode::Stretch;
            transform.scale = ii.userScale;
            transform.offset_x = ii.offsetX * sxDoc;
            transform.offset_y = ii.offsetY * syDoc;
            transform.rotation_degrees = ii.imageRotation + ii.currentContainer.rotation;
            try {
                currentImage[index] = TransformReplacementImage(
                    *effectiveSource, tw, th, transform, generation, expectedGeneration);
                if (cancelled()) return nullptr;
            } catch (...) {
                usedApproximation = true;
                return nullptr;
            }
        } else {
            if (useInteractionSourcePreview) {
                if (ii.interactionSourcePreview) {
                    currentImage[index] = psdtext::ImageRaster{
                        ii.interactionSourcePreview->width, ii.interactionSourcePreview->height,
                        ii.interactionSourcePreview->rgba};
                } else if (ii.originalRaster) {
                    currentImage[index] = *ii.originalRaster;
                } else {
                    return nullptr;
                }
            } else {
                auto original = doc.originalImageRaster(index);
                if (!original) return nullptr;
                currentImage[index] = std::move(*original);
            }
        }
        return &*currentImage[index];
    };

    auto sampleLayer = [&](const psdtext::ImageRaster& raster,
                           int32_t left, int32_t top,
                           int32_t right, int32_t bottom,
                           int x, int y,
                           uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) -> bool {
        if (right <= left || bottom <= top || raster.width == 0 || raster.height == 0) return false;
        const double docX = (static_cast<double>(x) + 0.5) / sxDoc;
        const double docY = (static_cast<double>(y) + 0.5) / syDoc;
        if (docX < left || docX >= right || docY < top || docY >= bottom) return false;
        const double fw = static_cast<double>(right - left);
        const double fh = static_cast<double>(bottom - top);
        int sx = static_cast<int>(std::floor((docX - left) * raster.width / fw));
        int sy = static_cast<int>(std::floor((docY - top) * raster.height / fh));
        sx = std::clamp(sx, 0, static_cast<int>(raster.width) - 1);
        sy = std::clamp(sy, 0, static_cast<int>(raster.height) - 1);
        const size_t sp =
            (static_cast<size_t>(sy) * raster.width + static_cast<size_t>(sx)) * 4u;
        r = raster.rgba[sp + 0];
        g = raster.rgba[sp + 1];
        b = raster.rgba[sp + 2];
        a = raster.rgba[sp + 3];
        return true;
    };

    auto multiplyCoverage = [&](std::vector<uint8_t>& transmittance,
                                int roiX0, int roiY0, int roiX1, int roiY1,
                                const psdtext::ImageRaster& raster,
                                int32_t left, int32_t top,
                                int32_t right, int32_t bottom,
                                uint8_t opacity) {
        if (right <= left || bottom <= top || raster.width == 0 || raster.height == 0) return;
        const int roiW = std::max(0, roiX1 - roiX0);
        if (roiW == 0 || roiY1 <= roiY0) return;
        const int x0 = std::max<int>(roiX0, static_cast<int>(std::floor(left * sxDoc)));
        const int y0 = std::max<int>(roiY0, static_cast<int>(std::floor(top * syDoc)));
        const int x1 = std::min<int>(roiX1, static_cast<int>(std::ceil(right * sxDoc)));
        const int y1 = std::min<int>(roiY1, static_cast<int>(std::ceil(bottom * syDoc)));
        for (int y = y0; y < y1; ++y) {
            if (cancelled()) return;
            const size_t row = static_cast<size_t>(y - roiY0) * static_cast<size_t>(roiW);
            for (int x = x0; x < x1; ++x) {
                uint8_t r = 0, g = 0, b = 0, a = 0;
                if (!sampleLayer(raster, left, top, right, bottom, x, y, r, g, b, a)) continue;
                const uint32_t effectiveA =
                    (static_cast<uint32_t>(a) * opacity + 127u) / 255u;
                const size_t k = row + static_cast<size_t>(x - roiX0);
                transmittance[k] = static_cast<uint8_t>(
                    (static_cast<uint32_t>(transmittance[k]) * (255u - effectiveA) + 127u) / 255u);
            }
        }
    };

    auto sampleMaskValue = [&](const psdtext::AlphaMaskRaster* mask, int x, int y) -> uint8_t {
        if (!mask) return 255;
        const int32_t docX = static_cast<int32_t>(std::floor((static_cast<double>(x) + 0.5) / sxDoc));
        const int32_t docY = static_cast<int32_t>(std::floor((static_cast<double>(y) + 0.5) / syDoc));
        if (docX < mask->left || docX >= mask->right || docY < mask->top || docY >= mask->bottom) {
            return mask->default_value;
        }
        const uint32_t mw = static_cast<uint32_t>(mask->right - mask->left);
        const uint32_t mx = static_cast<uint32_t>(docX - mask->left);
        const uint32_t my = static_cast<uint32_t>(docY - mask->top);
        const size_t k = static_cast<size_t>(my) * mw + mx;
        return k < mask->alpha.size() ? mask->alpha[k] : mask->default_value;
    };

    auto hasCompositedContentBetween = [&](size_t lowerStack, size_t upperStack) -> bool {
        for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
            const auto& layer = doc.imageInfo(i);
            if (!layer.visible || layer.stackIndex <= lowerStack || layer.stackIndex >= upperStack) continue;
            if (layer.adjustmentOrFill) continue;
            if (layer.right > layer.left && layer.bottom > layer.top) return true;
        }
        for (size_t i = 0; i < doc.layerCount(); ++i) {
            const auto& layer = doc.info(i);
            if (!layer.visible || layer.stackIndex <= lowerStack || layer.stackIndex >= upperStack) continue;
            return true;
        }
        return false;
    };

    auto applyCurveLuts = [&](const psdtext::CurvesAdjustmentInfo& curves,
                              uint8_t& r, uint8_t& g, uint8_t& b) {
        if (curves.has_lut[1]) r = curves.lut[1][r];
        if (curves.has_lut[2]) g = curves.lut[2][g];
        if (curves.has_lut[3]) b = curves.lut[3][b];
        if (curves.has_lut[0]) {
            r = curves.lut[0][r];
            g = curves.lut[0][g];
            b = curves.lut[0][b];
        }
    };

    using LowerBackdrop = CachedLowerBackdrop;

    // Alpha-drop replacement needs the colour *below* the edited layer.  The
    // Photoshop merged composite cannot provide that colour because it already
    // contains the old target.  Reconstruct only this local lower backdrop,
    // solely for the missing alpha term; the final renderer still starts from
    // Photoshop's merged composite and patches only the user's replacement.
    auto buildLowerBackdrop = [&](const ImageLayerUiInfo& target,
                                  int roiX0, int roiY0, int roiX1, int roiY1) -> LowerBackdrop {
        (void)target;
        LowerBackdrop bg;
        bg.x0 = std::max(0, roiX0);
        bg.y0 = std::max(0, roiY0);
        bg.x1 = std::min(static_cast<int>(canvas.width), roiX1);
        bg.y1 = std::min(static_cast<int>(canvas.height), roiY1);
        const int bw = std::max(0, bg.x1 - bg.x0);
        const int bh = std::max(0, bg.y1 - bg.y0);
        const size_t pixels = static_cast<size_t>(bw) * static_cast<size_t>(bh);
        bg.rgb.assign(pixels * 3u, 0u);
        bg.alpha.assign(pixels, 0u);
        if (bw == 0 || bh == 0) return bg;

        struct Event {
            size_t stack = 0;
            bool text = false;
            size_t index = 0;
        };
        std::vector<Event> events;
        for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
            const auto& layer = doc.imageInfo(i);
            if (layer.visible && layer.stackIndex < target.stackIndex)
                events.push_back(Event{layer.stackIndex, false, i});
        }
        for (size_t i = 0; i < doc.layerCount(); ++i) {
            const auto& layer = doc.info(i);
            if (layer.visible && layer.stackIndex < target.stackIndex)
                events.push_back(Event{layer.stackIndex, true, i});
        }
        std::sort(events.begin(), events.end(), [](const Event& a, const Event& b) {
            return a.stack < b.stack;
        });

        auto overRaster = [&](const psdtext::ImageRaster& raster,
                              int32_t left, int32_t top, int32_t right, int32_t bottom,
                              uint8_t opacity, uint8_t clipping,
                              const std::string& blendMode) {
            if (blendMode != "norm" && blendMode != "pass") bg.approximate = true;
            if (right <= left || bottom <= top) return;
            const int lx0 = std::max(bg.x0, static_cast<int>(std::floor(left * sxDoc)));
            const int ly0 = std::max(bg.y0, static_cast<int>(std::floor(top * syDoc)));
            const int lx1 = std::min(bg.x1, static_cast<int>(std::ceil(right * sxDoc)));
            const int ly1 = std::min(bg.y1, static_cast<int>(std::ceil(bottom * syDoc)));
            for (int y = ly0; y < ly1; ++y) {
                if (cancelled()) return;
                for (int x = lx0; x < lx1; ++x) {
                    uint8_t sr = 0, sg = 0, sb = 0, sa8 = 0;
                    if (!sampleLayer(raster, left, top, right, bottom, x, y, sr, sg, sb, sa8)) continue;
                    const size_t k = static_cast<size_t>(y - bg.y0) * static_cast<size_t>(bw) +
                                     static_cast<size_t>(x - bg.x0);
                    uint32_t sa = (static_cast<uint32_t>(sa8) * opacity + 127u) / 255u;
                    if (clipping != 0) {
                        // A clipped lower layer is shaped by the already-rendered
                        // base below it and does not create new backdrop coverage.
                        sa = (sa * static_cast<uint32_t>(bg.alpha[k]) + 127u) / 255u;
                        bg.approximate = true;
                    }
                    if (sa == 0) continue;
                    const uint32_t da = bg.alpha[k];
                    const uint32_t outA = sa + (da * (255u - sa) + 127u) / 255u;
                    const size_t p = k * 3u;
                    auto over = [&](uint8_t sc, uint8_t dc) -> uint8_t {
                        if (outA == 0) return 0;
                        const uint64_t premul =
                            static_cast<uint64_t>(sc) * sa * 255u +
                            static_cast<uint64_t>(dc) * da * (255u - sa);
                        return static_cast<uint8_t>(std::clamp<uint64_t>(
                            (premul + static_cast<uint64_t>(outA) * 127u) /
                                (static_cast<uint64_t>(outA) * 255u),
                            0u, 255u));
                    };
                    bg.rgb[p + 0] = over(sr, bg.rgb[p + 0]);
                    bg.rgb[p + 1] = over(sg, bg.rgb[p + 1]);
                    bg.rgb[p + 2] = over(sb, bg.rgb[p + 2]);
                    bg.alpha[k] = static_cast<uint8_t>(outA);
                }
            }
        };

        for (const auto& event : events) {
            if (cancelled()) return bg;
            if (event.text) {
                const auto& layer = doc.info(event.index);
                auto text = doc.currentTextRaster(event.index);
                if (!text) { bg.approximate = true; continue; }
                if (layer.hasVectorMask || layer.hasLayerEffects) bg.approximate = true;
                overRaster(text->raster, text->left, text->top, text->right, text->bottom,
                           layer.opacity, layer.clipping, layer.blendMode);
                if (cancelled()) return bg;
                continue;
            }

            const auto& layer = doc.imageInfo(event.index);
            if (layer.adjustmentOrFill) {
                if (!layer.curvesAdjustment || !layer.curves.valid ||
                    layer.blendMode != "norm" || layer.hasVectorMask) {
                    bg.approximate = true;
                    continue;
                }
                const psdtext::AlphaMaskRaster* mask = getLayerMask(event.index);
                for (int y = bg.y0; y < bg.y1; ++y) {
                    if (cancelled()) return bg;
                    for (int x = bg.x0; x < bg.x1; ++x) {
                        const size_t k = static_cast<size_t>(y - bg.y0) * static_cast<size_t>(bw) +
                                         static_cast<size_t>(x - bg.x0);
                        if (bg.alpha[k] == 0) continue;
                        const size_t p = k * 3u;
                        uint8_t cr = bg.rgb[p + 0], cg = bg.rgb[p + 1], cb = bg.rgb[p + 2];
                        applyCurveLuts(layer.curves, cr, cg, cb);
                        const uint32_t maskA = sampleMaskValue(mask, x, y);
                        const uint32_t adjA =
                            (maskA * static_cast<uint32_t>(layer.opacity) + 127u) / 255u;
                        auto mix = [&](uint8_t original, uint8_t curved) -> uint8_t {
                            return static_cast<uint8_t>(
                                (static_cast<uint32_t>(original) * (255u - adjA) +
                                 static_cast<uint32_t>(curved) * adjA + 127u) / 255u);
                        };
                        bg.rgb[p + 0] = mix(bg.rgb[p + 0], cr);
                        bg.rgb[p + 1] = mix(bg.rgb[p + 1], cg);
                        bg.rgb[p + 2] = mix(bg.rgb[p + 2], cb);
                    }
                }
                continue;
            }

            const auto& imageLayer = doc.imageInfo(event.index);
            const double roiDocLeft = static_cast<double>(bg.x0) / sxDoc;
            const double roiDocTop = static_cast<double>(bg.y0) / syDoc;
            const double roiDocRight = static_cast<double>(bg.x1) / sxDoc;
            const double roiDocBottom = static_cast<double>(bg.y1) / syDoc;
            if (imageLayer.right <= roiDocLeft || imageLayer.left >= roiDocRight ||
                imageLayer.bottom <= roiDocTop || imageLayer.top >= roiDocBottom) continue;
            const auto* raster = getCurrentImage(event.index);
            if (!raster) { bg.approximate = true; continue; }
            if (layer.hasVectorMask || layer.hasLayerEffects) bg.approximate = true;
            overRaster(*raster, layer.left, layer.top, layer.right, layer.bottom,
                       layer.opacity, layer.clipping, layer.blendMode);
            if (cancelled()) return bg;
        }
        return bg;
    };

    // Lower edited image layers first. When two edits overlap, the upper edited
    // layer participates in the lower one's transmittance mask.
    std::sort(replacements.begin(), replacements.end(), [&](size_t a, size_t b) {
        // Raw PSD layer records in this parser run background -> foreground.
        // Smaller stackIndex is lower; larger stackIndex is visually above it.
        return doc.imageInfo(a).stackIndex < doc.imageInfo(b).stackIndex;
    });

    for (size_t targetIndex : replacements) {
        if (cancelled()) return false;
        const auto& target = doc.imageInfo(targetIndex);
        const bool targetSuppressed = transparentReplacementLayers &&
            transparentReplacementLayers->contains(targetIndex);
        if (!target.visible || (!target.sourceImage &&
            !ImageContentTransformChanged(target) && !ImageContainerChanged(target) && !targetSuppressed)) continue;

        const psdtext::ImageRaster* newRaster = getCurrentImage(targetIndex);
        if (!newRaster) {
            usedApproximation = true;
            continue;
        }
        std::shared_ptr<psdtext::ImageRaster> fetchedOriginalRaster;
        const psdtext::ImageRaster* oldRasterPtr = target.originalRaster.get();
        if (!oldRasterPtr && useInteractionSourcePreview && target.interactionSourcePreview) {
            fetchedOriginalRaster = std::make_shared<psdtext::ImageRaster>();
            fetchedOriginalRaster->width = target.interactionSourcePreview->width;
            fetchedOriginalRaster->height = target.interactionSourcePreview->height;
            fetchedOriginalRaster->rgba = target.interactionSourcePreview->rgba;
            oldRasterPtr = fetchedOriginalRaster.get();
        }
        if (!oldRasterPtr && !useInteractionSourcePreview) {
            auto old = doc.originalImageRaster(targetIndex);
            if (old) {
                fetchedOriginalRaster =
                    std::make_shared<psdtext::ImageRaster>(std::move(*old));
                oldRasterPtr = fetchedOriginalRaster.get();
            }
        }
        if (!oldRasterPtr) {
            usedApproximation = true;
            continue;
        }
        const auto& oldRaster = *oldRasterPtr;
        std::shared_ptr<const LowerBackdrop> lowerBackdrop;

        if (target.blendMode != "norm" && target.blendMode != "pass") {
            unsupportedTargetBlend = true;
        }
        if (target.hasVectorMask) vectorMaskApprox = true;
        if (target.clipping != 0) clippingApprox = true;

        std::vector<size_t> directCurves;
        for (size_t ai = 0; ai < doc.imageLayerCount(); ++ai) {
            const auto& adj = doc.imageInfo(ai);
            if (!adj.visible || !adj.curvesAdjustment || !adj.curves.valid) continue;
            if (adj.stackIndex <= target.stackIndex) continue;
            if (adj.clipping != 0 || adj.blendMode != "norm" || adj.hasVectorMask) {
                curvesSkipped = true;
                continue;
            }
            // A pixel-wise Curves adjustment can be pushed into the old/new
            // target delta exactly only while no rendered layer has been
            // composited between the target and the adjustment.  This is the
            // common background + Curves case in the user's template.
            if (hasCompositedContentBetween(target.stackIndex, adj.stackIndex)) {
                curvesSkipped = true;
                continue;
            }
            directCurves.push_back(ai);
        }
        std::sort(directCurves.begin(), directCurves.end(), [&](size_t a, size_t b) {
            return doc.imageInfo(a).stackIndex < doc.imageInfo(b).stackIndex;
        });

        const double oldLeft = target.originalContainer.x;
        const double oldTop = target.originalContainer.y;
        const double oldRight = oldLeft + target.originalContainer.width;
        const double oldBottom = oldTop + target.originalContainer.height;
        const double newLeft = static_cast<double>(target.left);
        const double newTop = static_cast<double>(target.top);
        const double newRight = static_cast<double>(target.right);
        const double newBottom = static_cast<double>(target.bottom);
        const double roiLeft = std::min(oldLeft, newLeft);
        const double roiTop = std::min(oldTop, newTop);
        const double roiRight = std::max(oldRight, newRight);
        const double roiBottom = std::max(oldBottom, newBottom);
        const int x0 = std::max<int>(0, static_cast<int>(std::floor(roiLeft * sxDoc)));
        const int y0 = std::max<int>(0, static_cast<int>(std::floor(roiTop * syDoc)));
        const int x1 = std::min<int>(static_cast<int>(canvas.width),
            static_cast<int>(std::ceil(roiRight * sxDoc)));
        const int y1 = std::min<int>(static_cast<int>(canvas.height),
            static_cast<int>(std::ceil(roiBottom * syDoc)));
        const int roiW = std::max(0, x1 - x0);
        const int roiH = std::max(0, y1 - y0);
        if (roiW == 0 || roiH == 0 || oldRaster.width == 0 || oldRaster.height == 0 ||
            newRaster->width == 0 || newRaster->height == 0 ||
            oldRight <= oldLeft || oldBottom <= oldTop ||
            newRight <= newLeft || newBottom <= newTop) continue;

        // Old pixels live in the original PSD bounds; transformed pixels live
        // in the current bounds. Sampling both against one rectangle leaves a
        // ghost at the old position whenever the container moves or resizes.
        constexpr uint32_t kOutside = std::numeric_limits<uint32_t>::max();
        std::vector<uint32_t> oldX(static_cast<size_t>(roiW), kOutside);
        std::vector<uint32_t> newX(static_cast<size_t>(roiW), kOutside);
        std::vector<uint32_t> maskX(static_cast<size_t>(roiW), kOutside);
        std::vector<uint32_t> oldY(static_cast<size_t>(roiH), kOutside);
        std::vector<uint32_t> newY(static_cast<size_t>(roiH), kOutside);
        std::vector<uint32_t> maskY(static_cast<size_t>(roiH), kOutside);
        for (int x = x0; x < x1; ++x) {
            const double docX = (static_cast<double>(x) + 0.5) / sxDoc;
            const size_t kx = static_cast<size_t>(x - x0);
            if (docX >= oldLeft && docX < oldRight) {
                const double u = (docX - oldLeft) / (oldRight - oldLeft);
                oldX[kx] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(u * oldRaster.width)),
                    0, static_cast<int>(oldRaster.width) - 1));
            }
            if (docX >= newLeft && docX < newRight) {
                const double u = (docX - newLeft) / (newRight - newLeft);
                newX[kx] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(u * newRaster->width)),
                    0, static_cast<int>(newRaster->width) - 1));
                if (target.hasPixelMask && target.sourceImage) {
                    maskX[kx] = static_cast<uint32_t>(std::clamp(
                        static_cast<int>(std::floor(u * oldRaster.width)),
                        0, static_cast<int>(oldRaster.width) - 1));
                }
            }
        }
        for (int y = y0; y < y1; ++y) {
            const double docY = (static_cast<double>(y) + 0.5) / syDoc;
            const size_t ky = static_cast<size_t>(y - y0);
            if (docY >= oldTop && docY < oldBottom) {
                const double v = (docY - oldTop) / (oldBottom - oldTop);
                oldY[ky] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(v * oldRaster.height)),
                    0, static_cast<int>(oldRaster.height) - 1));
            }
            if (docY >= newTop && docY < newBottom) {
                const double v = (docY - newTop) / (newBottom - newTop);
                newY[ky] = static_cast<uint32_t>(std::clamp(
                    static_cast<int>(std::floor(v * newRaster->height)),
                    0, static_cast<int>(newRaster->height) - 1));
                if (target.hasPixelMask && target.sourceImage) {
                    maskY[ky] = static_cast<uint32_t>(std::clamp(
                        static_cast<int>(std::floor(v * oldRaster.height)),
                        0, static_cast<int>(oldRaster.height) - 1));
                }
            }
        }

        // T=1 where the target is directly visible; T=0 underneath fully
        // opaque content above it. Keep it target-local and cache it across
        // transform-only settles. Upper-layer coverage does not change when the
        // selected Smart Object moves/scales, so recomputing it every settle was
        // pure CPU work. The key includes all upper edit state; shared instances
        // above the target invalidate the cache automatically when they move.
        std::shared_ptr<const CachedTransmittance> cachedT;
        uint64_t transmittanceKey = 0;
        if (compositorCache) {
            transmittanceKey = TransmittanceCacheKey(
                doc, targetIndex, canvas.width, canvas.height);
            transmittanceKey = PreviewHashMix(
                transmittanceKey, reinterpret_cast<uintptr_t>(mergedTruthSource));
            const auto hit = compositorCache->transmittance.find(transmittanceKey);
            if (hit != compositorCache->transmittance.end()) cachedT = hit->second;
        }

        if (!cachedT) {
            auto built = std::make_shared<CachedTransmittance>();
            built->x0 = x0; built->y0 = y0; built->x1 = x1; built->y1 = y1;
            built->values.assign(
                static_cast<size_t>(roiW) * static_cast<size_t>(roiH), 255);

            for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
                if (i == targetIndex) continue;
                const auto& upper = doc.imageInfo(i);
                if (!upper.visible || upper.stackIndex <= target.stackIndex) continue;
                if (upper.adjustmentOrFill) continue; // adjustments do not add coverage themselves
                const double roiDocLeft = static_cast<double>(x0) / sxDoc;
                const double roiDocTop = static_cast<double>(y0) / syDoc;
                const double roiDocRight = static_cast<double>(x1) / sxDoc;
                const double roiDocBottom = static_cast<double>(y1) / syDoc;
                if (upper.right <= roiDocLeft || upper.left >= roiDocRight ||
                    upper.bottom <= roiDocTop || upper.top >= roiDocBottom) continue;
                const auto* r = getCurrentImage(i);
                if (!r) {
                    built->usedApproximation = true;
                    continue;
                }
                if (upper.hasVectorMask) built->vectorMaskApprox = true;
                if (upper.clipping != 0) {
                    // A clipped layer cannot increase the clipping group's shape.
                    // Its base layer is already included in T, so multiplying the
                    // clipped layer alpha again falsely protects the old backdrop.
                    built->clippingHandled = true;
                    continue;
                }
                multiplyCoverage(
                    built->values, x0, y0, x1, y1,
                    *r, upper.left, upper.top, upper.right, upper.bottom, upper.opacity);
            }

            for (size_t i = 0; i < doc.layerCount(); ++i) {
                const auto& upper = doc.info(i);
                if (!upper.visible || upper.stackIndex <= target.stackIndex) continue;
                auto text = doc.currentTextRaster(i);
                if (!text) continue;
                if (upper.hasVectorMask) built->vectorMaskApprox = true;
                if (upper.clipping != 0) {
                    built->clippingHandled = true;
                    continue;
                }
                multiplyCoverage(
                    built->values, x0, y0, x1, y1,
                    text->raster,
                    text->left, text->top, text->right, text->bottom,
                    upper.opacity);
            }

            if (compositorCache) {
                compositorCache->trim();
                compositorCache->transmittance[transmittanceKey] = built;
            }
            cachedT = std::move(built);
        }

        usedApproximation = usedApproximation || cachedT->usedApproximation;
        vectorMaskApprox = vectorMaskApprox || cachedT->vectorMaskApprox;
        clippingHandled = clippingHandled || cachedT->clippingHandled;
        const auto& T = cachedT->values;

        for (int y = y0; y < y1; ++y) {
            if (cancelled()) return false;
            for (int x = x0; x < x1; ++x) {
                const size_t localX = static_cast<size_t>(x - x0);
                const size_t localY = static_cast<size_t>(y - y0);
                const bool oldInside = oldX[localX] != kOutside && oldY[localY] != kOutside;
                const bool newInside = newX[localX] != kOutside && newY[localY] != kOutside;
                uint8_t or_ = 0, og = 0, ob = 0, oa8 = 0;
                uint8_t nr = 0, ng = 0, nb = 0, na8 = 0;
                if (oldInside) {
                    const size_t op =
                        (static_cast<size_t>(oldY[localY]) * oldRaster.width + oldX[localX]) * 4u;
                    or_ = oldRaster.rgba[op + 0];
                    og = oldRaster.rgba[op + 1];
                    ob = oldRaster.rgba[op + 2];
                    oa8 = oldRaster.rgba[op + 3];
                }
                if (newInside) {
                    const size_t np =
                        (static_cast<size_t>(newY[localY]) * newRaster->width + newX[localX]) * 4u;
                    nr = newRaster->rgba[np + 0];
                    ng = newRaster->rgba[np + 1];
                    nb = newRaster->rgba[np + 2];
                    na8 = newRaster->rgba[np + 3];
                }
                const uint8_t rawOr = or_, rawOg = og, rawOb = ob;
                const uint8_t rawNr = nr, rawNg = ng, rawNb = nb;

                for (size_t ai : directCurves) {
                    const auto& adj = doc.imageInfo(ai);
                    uint8_t cor = or_, cog = og, cob = ob;
                    uint8_t cnr = nr, cng = ng, cnb = nb;
                    applyCurveLuts(adj.curves, cor, cog, cob);
                    applyCurveLuts(adj.curves, cnr, cng, cnb);
                    const uint32_t maskA = sampleMaskValue(getLayerMask(ai), x, y);
                    const uint32_t adjA = (maskA * static_cast<uint32_t>(adj.opacity) + 127u) / 255u;
                    auto mix = [&](uint8_t original, uint8_t curved) -> uint8_t {
                        return static_cast<uint8_t>(
                            (static_cast<uint32_t>(original) * (255u - adjA) +
                             static_cast<uint32_t>(curved) * adjA + 127u) / 255u);
                    };
                    or_ = mix(or_, cor); og = mix(og, cog); ob = mix(ob, cob);
                    nr = mix(nr, cnr); ng = mix(ng, cng); nb = mix(nb, cnb);
                    curvesApplied = true;
                }

                uint32_t oa = (static_cast<uint32_t>(oa8) * target.opacity + 127u) / 255u;
                uint32_t na = (static_cast<uint32_t>(na8) * target.opacity + 127u) / 255u;

                // Existing layer masks belong to the PSD layer, not to the new
                // source image.  originalImageRaster already contains the pixel
                // mask; use its alpha as an additional guard for replacements on
                // masked layers so the new image cannot leak outside the template.
                if (target.hasPixelMask && target.sourceImage) {
                    uint8_t maskAlpha = 0;
                    if (maskX[localX] != kOutside && maskY[localY] != kOutside) {
                        const size_t maskOffset =
                            (static_cast<size_t>(maskY[localY]) * oldRaster.width + maskX[localX]) * 4u;
                        maskAlpha = oldRaster.rgba[maskOffset + 3u];
                    }
                    na = (na * maskAlpha + 127u) / 255u;
                }
                if (oa != na) alphaChanged = true;

                const size_t k = static_cast<size_t>(y) * canvas.width + static_cast<size_t>(x);
                const size_t p = k * 3u;
                const size_t tk =
                    static_cast<size_t>(y - y0) * static_cast<size_t>(roiW) +
                    static_cast<size_t>(x - x0);
                const int trans = T[tk];
                if (trans == 0) continue;

                if (oa != na) {
                    // Post-v36 alpha-drop path: solve against the reconstructed lower
                    // backdrop, not against mergedTruth (which already contains
                    // the old target and therefore causes old-image ghosts).
                    if (!lowerBackdrop) {
                        if (compositorCache) {
                            uint64_t key = LowerBackdropCacheKey(
                                doc, targetIndex, canvas.width, canvas.height, x0, y0, x1, y1);
                            key = PreviewHashMix(
                                key, reinterpret_cast<uintptr_t>(mergedTruthSource));
                            const auto hit = compositorCache->lowerBackdrops.find(key);
                            if (hit != compositorCache->lowerBackdrops.end()) {
                                lowerBackdrop = hit->second;
                            } else {
                                auto built = std::make_shared<LowerBackdrop>(
                                    buildLowerBackdrop(target, x0, y0, x1, y1));
                                compositorCache->trim();
                                compositorCache->lowerBackdrops[key] = built;
                                lowerBackdrop = std::move(built);
                            }
                        } else {
                            lowerBackdrop = std::make_shared<LowerBackdrop>(
                                buildLowerBackdrop(target, x0, y0, x1, y1));
                        }
                        if (lowerBackdrop->approximate) lowerBackdropApprox = true;
                    }
                    const auto& bg = *lowerBackdrop;
                    const int bw = std::max(0, bg.x1 - bg.x0);
                    if (x >= bg.x0 && x < bg.x1 && y >= bg.y0 && y < bg.y1 && bw > 0) {
                        const size_t bk =
                            static_cast<size_t>(y - bg.y0) * static_cast<size_t>(bw) +
                            static_cast<size_t>(x - bg.x0);
                        const size_t bp = bk * 3u;
                        const uint8_t br = bg.rgb[bp + 0];
                        const uint8_t bgc = bg.rgb[bp + 1];
                        const uint8_t bb = bg.rgb[bp + 2];
                        const uint32_t ba = bg.alpha[bk];

                        const double tf = trans / 255.0;
                        const double oaf = oa / 255.0;
                        const double naf = na / 255.0;
                        const double baf = ba / 255.0;
                        const double oldBelowA = oaf + (1.0 - oaf) * baf;
                        const double newBelowA = naf + (1.0 - naf) * baf;
                        const double oldFinalA = 1.0 - tf * (1.0 - oldBelowA);
                        const double newFinalA = 1.0 - tf * (1.0 - newBelowA);

                        auto belowStraight = [&](uint8_t targetC, uint8_t backdropC,
                                                 double targetA, double belowA) -> uint8_t {
                            if (belowA <= 1e-8) return 0;
                            const double premul =
                                targetA * (targetC / 255.0) +
                                (1.0 - targetA) * baf * (backdropC / 255.0);
                            return static_cast<uint8_t>(std::clamp<long>(
                                std::lround((premul / belowA) * 255.0), 0l, 255l));
                        };

                        uint8_t oldBelowR = belowStraight(rawOr, br, oaf, oldBelowA);
                        uint8_t oldBelowG = belowStraight(rawOg, bgc, oaf, oldBelowA);
                        uint8_t oldBelowB = belowStraight(rawOb, bb, oaf, oldBelowA);
                        uint8_t newBelowR = belowStraight(rawNr, br, naf, newBelowA);
                        uint8_t newBelowG = belowStraight(rawNg, bgc, naf, newBelowA);
                        uint8_t newBelowB = belowStraight(rawNb, bb, naf, newBelowA);

                        // Curves directly above the target act on the already
                        // composited target+backdrop colour.  Applying the LUT
                        // here avoids the old error of curving the target alone.
                        for (size_t ai : directCurves) {
                            const auto& adj = doc.imageInfo(ai);
                            uint8_t cor = oldBelowR, cog = oldBelowG, cob = oldBelowB;
                            uint8_t cnr = newBelowR, cng = newBelowG, cnb = newBelowB;
                            applyCurveLuts(adj.curves, cor, cog, cob);
                            applyCurveLuts(adj.curves, cnr, cng, cnb);
                            const uint32_t maskA = sampleMaskValue(getLayerMask(ai), x, y);
                            const uint32_t adjA =
                                (maskA * static_cast<uint32_t>(adj.opacity) + 127u) / 255u;
                            auto mixBelow = [&](uint8_t original, uint8_t curved) -> uint8_t {
                                return static_cast<uint8_t>(
                                    (static_cast<uint32_t>(original) * (255u - adjA) +
                                     static_cast<uint32_t>(curved) * adjA + 127u) / 255u);
                            };
                            oldBelowR = mixBelow(oldBelowR, cor);
                            oldBelowG = mixBelow(oldBelowG, cog);
                            oldBelowB = mixBelow(oldBelowB, cob);
                            newBelowR = mixBelow(newBelowR, cnr);
                            newBelowG = mixBelow(newBelowG, cng);
                            newBelowB = mixBelow(newBelowB, cnb);
                        }

                        auto solve = [&](int oldBelowC, int newBelowC, int mergedC) -> uint8_t {
                            const double oldBelowPremul = oldBelowA * (oldBelowC / 255.0);
                            const double newBelowPremul = newBelowA * (newBelowC / 255.0);
                            const double oldFinalPremul = (mergedC / 255.0) * oldFinalA;
                            const double upperPremul = oldFinalPremul - tf * oldBelowPremul;
                            const double newPremul = upperPremul + tf * newBelowPremul;
                            if (newFinalA <= 1e-8) return 0;
                            return static_cast<uint8_t>(std::clamp<long>(
                                std::lround((std::clamp(newPremul, 0.0, newFinalA) / newFinalA) * 255.0),
                                0l, 255l));
                        };
                        canvas.rgb[p + 0] = solve(oldBelowR, newBelowR, mergedTruth[p + 0]);
                        canvas.rgb[p + 1] = solve(oldBelowG, newBelowG, mergedTruth[p + 1]);
                        canvas.rgb[p + 2] = solve(oldBelowB, newBelowB, mergedTruth[p + 2]);
                        if (newFinalA < 1.0 - 1e-8 || !canvas.alpha.empty()) {
                            if (canvas.alpha.empty()) canvas.alpha.assign(canvasPixels, 255u);
                            canvas.alpha[k] = static_cast<uint8_t>(std::clamp<long>(
                                std::lround(newFinalA * 255.0), 0l, 255l));
                        }
                        alphaDropBackdropSolved = true;
                        continue;
                    }
                    lowerBackdropApprox = true;
                }

                auto apply = [&](int oldC, int newC, int bgC, int currentC) -> uint8_t {
                    // Same-alpha replacement does not need the hidden lower
                    // backdrop term.  Keep the small merged-truth delta path.
                    const int inner =
                        static_cast<int>(na) * newC -
                        static_cast<int>(oa) * oldC +
                        (static_cast<int>(oa) - static_cast<int>(na)) * bgC;
                    const int64_t scaled = static_cast<int64_t>(trans) * inner;
                    const int delta = static_cast<int>(
                        scaled >= 0
                            ? (scaled + 32512) / 65025
                            : -((-scaled + 32512) / 65025));
                    return static_cast<uint8_t>(std::clamp(currentC + delta, 0, 255));
                };
                canvas.rgb[p + 0] = apply(or_, nr, mergedTruth[p + 0], canvas.rgb[p + 0]);
                canvas.rgb[p + 1] = apply(og, ng, mergedTruth[p + 1], canvas.rgb[p + 1]);
                canvas.rgb[p + 2] = apply(ob, nb, mergedTruth[p + 2], canvas.rgb[p + 2]);
            }
        }
    }

    noteOut = L"合成：merged真值 + 图层贡献delta";
    bool hasTransparentResult = !canvas.alpha.empty() &&
        std::any_of(canvas.alpha.begin(), canvas.alpha.end(), [](uint8_t a) { return a < 255; });
    if (hasTransparentResult) {
        noteOut += L" · Smart Object透明留边已真正移除旧图";
    }
    if (alphaDropBackdropSolved && !hasTransparentResult) {
        noteOut += L" · 透明留边已按下方背景扣除旧图";
    }
    if (alphaChanged && lowerBackdropApprox) {
        noteOut += L" · 下方复杂图层使透明度变化为近似";
    }
    if (unsupportedTargetBlend) {
        noteOut += L" · 被替换层非Normal混合为近似";
    }
    if (vectorMaskApprox) {
        noteOut += L" · 矢量蒙版仅保留merged结果";
    }
    if (clippingHandled) {
        noteOut += L" · clipping组shape已保留";
    }
    if (clippingApprox) {
        noteOut += L" · 被替换层自身clipping为近似";
    }
    if (curvesApplied) {
        noteOut += L" · Curves+Mask已进入delta";
    }
    if (curvesSkipped) {
        noteOut += L" · 复杂Curves位置为近似";
    }
    if (usedApproximation) {
        noteOut += L" · 部分上层Alpha不可解";
    }
    const bool approximate = (alphaChanged && lowerBackdropApprox) ||
        unsupportedTargetBlend || vectorMaskApprox || clippingApprox ||
        curvesSkipped || usedApproximation;
    if (outNote) {
        if (useInteractionSourcePreview && !approximate) outNote->clear();
        else *outNote = std::move(noteOut);
    }
    return !cancelled();

}


bool ComposeImageEditsForSave(const ITextDocument& doc, psdtext::RgbRaster& canvas, std::wstring& note) {
    const auto operation = DescribePreviewOperation(doc);
    if (!operation.supported) {
        note = operation.unsupportedReason;
        return false;
    }
    if (!CompositeImageEditsIntoDocument(doc, canvas, nullptr, &note)) {
        if (note.empty()) note = L"PSD 精确合成失败";
        return false;
    }
    return true;
}

bool CompositeImageEditsInto(
    psdtext::RgbRaster& canvas,
    const std::unordered_set<size_t>* transparentReplacementLayers = nullptr,
    const psdtext::RgbRaster* mergedTruthSource = nullptr,
    bool useInteractionSourcePreview = false) {
    if (!g_doc) return false;
    const auto operation = DescribePreviewOperation(*g_doc);
    if (!operation.supported) {
        g_imageStackApproxNote = operation.unsupportedReason;
        return false;
    }
    std::wstring note;
    const bool composed = CompositeImageEditsIntoDocument(
        *g_doc, canvas, transparentReplacementLayers, &note,
        nullptr, 0, mergedTruthSource, nullptr, useInteractionSourcePreview);
    if (!composed && note.empty()) note = L"PSD 精确合成失败。";
    g_imageStackApproxNote = std::move(note);
    return composed;
}

bool PostPreviewAsyncResult(HWND hwnd, std::unique_ptr<PreviewAsyncResult> result) {
    if (!hwnd || !result) return false;
    const auto context = PsdMetricsContext(
        result->sessionGeneration,
        result->documentGeneration,
        result->requestGeneration,
        result->layer,
        result->revision);
    auto* raw = result.release();
    if (!PostMessageW(hwnd, WM_APP_IMAGE_PREVIEW_READY, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdExactPreview, context, L"post_failed");
        return false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdExactPreview, context, L"posted");
    return true;
}

std::vector<RECT> CollectImagePreviewNativeRois(
    const ITextDocument& doc, uint32_t canvasW, uint32_t canvasH) {
    std::vector<RECT> rois;
    const uint32_t docW = doc.documentWidth();
    const uint32_t docH = doc.documentHeight();
    if (docW == 0 || docH == 0 || canvasW == 0 || canvasH == 0) return rois;
    const double sx = static_cast<double>(canvasW) / docW;
    const double sy = static_cast<double>(canvasH) / docH;
    rois.reserve(doc.imageLayerCount());
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& ii = doc.imageInfo(i);
        if (!ii.sourceImage && !ImageContentTransformChanged(ii) && !ImageContainerChanged(ii)) continue;
        const double oldLeft = ii.originalContainer.x;
        const double oldTop = ii.originalContainer.y;
        const double oldRight = oldLeft + ii.originalContainer.width;
        const double oldBottom = oldTop + ii.originalContainer.height;
        const double left = std::min(oldLeft, static_cast<double>(ii.left));
        const double top = std::min(oldTop, static_cast<double>(ii.top));
        const double right = std::max(oldRight, static_cast<double>(ii.right));
        const double bottom = std::max(oldBottom, static_cast<double>(ii.bottom));
        RECT r{
            std::max<LONG>(0, static_cast<LONG>(std::floor(left * sx))),
            std::max<LONG>(0, static_cast<LONG>(std::floor(top * sy))),
            std::min<LONG>(static_cast<LONG>(canvasW), static_cast<LONG>(std::ceil(right * sx))),
            std::min<LONG>(static_cast<LONG>(canvasH), static_cast<LONG>(std::ceil(bottom * sy)))};
        if (r.right > r.left && r.bottom > r.top) rois.push_back(r);
    }
    return rois;
}

void RestorePreviewScratchRois(
    psdtext::RgbRaster& scratch, const psdtext::RgbRaster& base,
    const std::vector<RECT>& rois) {
    if (scratch.width != base.width || scratch.height != base.height ||
        scratch.rgb.size() != base.rgb.size()) {
        scratch = base;
        return;
    }
    const size_t pixels = static_cast<size_t>(base.width) * base.height;
    const bool baseHasAlpha = base.alpha.size() == pixels;
    const bool scratchHasAlpha = scratch.alpha.size() == pixels;
    for (const RECT& r : rois) {
        const int x0 = std::clamp<int>(r.left, 0, static_cast<int>(base.width));
        const int x1 = std::clamp<int>(r.right, 0, static_cast<int>(base.width));
        const int y0 = std::clamp<int>(r.top, 0, static_cast<int>(base.height));
        const int y1 = std::clamp<int>(r.bottom, 0, static_cast<int>(base.height));
        if (x1 <= x0 || y1 <= y0) continue;
        const size_t rgbBytes = static_cast<size_t>(x1 - x0) * 3u;
        for (int y = y0; y < y1; ++y) {
            const size_t pixel = static_cast<size_t>(y) * base.width + static_cast<size_t>(x0);
            std::memcpy(scratch.rgb.data() + pixel * 3u,
                        base.rgb.data() + pixel * 3u, rgbBytes);
            if (scratchHasAlpha) {
                if (baseHasAlpha) {
                    std::memcpy(scratch.alpha.data() + pixel,
                                base.alpha.data() + pixel,
                                static_cast<size_t>(x1 - x0));
                } else {
                    std::fill_n(scratch.alpha.data() + pixel,
                                static_cast<size_t>(x1 - x0), static_cast<uint8_t>(255));
                }
            }
        }
    }
}

void PreviewWorkerMain() {
    // Text rasterization creates a WIC factory on this executor. COM
    // apartments are thread-local; the UI apartment cannot initialize it.
    const HRESULT apartmentResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ApartmentScope {
        HRESULT result;
        ~ApartmentScope() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment{apartmentResult};
    // Exact preview is quality refinement, never more important than input.
    // Keep it at the lowest normal scheduling priority so a 13MP native pass
    // cannot steal responsiveness from Direct2D/UI input.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    psdtext::RgbRaster exactScratch;
    std::shared_ptr<const psdtext::RgbRaster> scratchBaseOwner;
    std::vector<RECT> scratchDirtyRois;
    PreviewCompositorCache compositorCache;
    for (;;) {
        PreviewAsyncJob job;
        {
            std::unique_lock<std::mutex> lock(g_previewWorkerMutex);
            g_previewWorkerCv.wait(lock, [] {
                return g_previewWorkerStop || g_previewPendingJob.has_value();
            });
            if (g_previewWorkerStop) return;
            job = std::move(*g_previewPendingJob);
            g_previewPendingJob.reset();
        }

        auto stale = [&]() {
            return g_previewGeneration.load(std::memory_order_relaxed) != job.generation;
        };
        const auto metricsContext = PsdMetricsContext(
            job.sessionGeneration,
            job.documentGeneration,
            job.requestGeneration,
            job.layer,
            job.revision);
        const bool staleBeforeStart = stale();
        if (staleBeforeStart) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
            continue;
        }
        if (!job.document) {
            RecordPreviewDeliveryFailure(job, L"PSD 精确预览任务缺少不可变文档快照。");
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
            continue;
        }
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdExactPreview, metricsContext);
        try {
        std::shared_ptr<const psdtext::RgbRaster> hydratedNativeBase = job.nativeBase;
        if (!hydratedNativeBase) {
            std::string baseNote;
            auto native = job.document->mergedPreview(0, baseNote);
            if (!native && job.compositeDecoder && !stale()) {
                psdtext::RgbRaster decoded;
                if (job.compositeDecoder(job.path, 0u, decoded, baseNote, stale))
                    native = std::move(decoded);
            }
            if (!native || stale()) {
                if (!native && !stale())
                    RecordPreviewDeliveryFailure(job,
                        (L"无法生成 PSD merged composite：" + Utf8ToWide(baseNote)).c_str());
                if (!native && fasticc::PerformanceMetrics::Global().EventSinkEnabled()) {
                    try {
                        EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdExactPreview,
                            metricsContext + L" phase=base reason=" + Utf8ToWide(baseNote), L"failed");
                    } catch (...) {}
                }
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    stale() ? L"stale" : L"failed");
                continue;
            }
            hydratedNativeBase = std::make_shared<const psdtext::RgbRaster>(std::move(*native));
        }

        std::shared_ptr<const psdtext::RgbRaster> effectiveBase = hydratedNativeBase;
        std::shared_ptr<psdtext::RgbRaster> textEditedBase;
        std::wstring exactNote;
        TextOverflowWarnings overflowWarnings;
        if (job.operation.hasTextEdit) {
            std::string textNote;
            auto textPreview = job.document->editedTextPreview(0, textNote, &overflowWarnings);
            if (!textPreview || stale()) {
                if (!textPreview && !stale())
                    RecordPreviewDeliveryFailure(job,
                        (L"PSD 文字精确预览失败：" + Utf8ToWide(textNote)).c_str());
                if (!textPreview && fasticc::PerformanceMetrics::Global().EventSinkEnabled()) {
                    try {
                        EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdExactPreview,
                            metricsContext + L" phase=text reason=" + Utf8ToWide(textNote), L"failed");
                    } catch (...) {}
                }
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    stale() ? L"stale" : L"failed");
                continue;
            }
            textEditedBase = std::make_shared<psdtext::RgbRaster>(std::move(*textPreview));
            effectiveBase = textEditedBase;
            if (!textNote.empty()) exactNote = Utf8ToWide(textNote);
        }

        // Keep one native scratch alive without memcpying the complete merged
        // frame after every transform-only settle. Text edits intentionally
        // produce a new immutable effective base, while image-only transforms
        // keep reusing the original merged truth and ROI restoration.
        if (scratchBaseOwner != effectiveBase ||
            exactScratch.width != effectiveBase->width ||
            exactScratch.height != effectiveBase->height ||
            exactScratch.rgb.size() != effectiveBase->rgb.size()) {
            exactScratch = *effectiveBase;
            scratchBaseOwner = effectiveBase;
            scratchDirtyRois.clear();
            compositorCache.lowerBackdrops.clear();
            compositorCache.transmittance.clear();
        } else {
            RestorePreviewScratchRois(exactScratch, *effectiveBase, scratchDirtyRois);
        }

        if (job.operation.hasImageEdits()) {
            // Restore the union of each edited layer's original/current footprint
            // before applying this revision. This is required for moves/resizes,
            // where the old contribution must be erased as well as the new one drawn.
            scratchDirtyRois = CollectImagePreviewNativeRois(
                *job.document, exactScratch.width, exactScratch.height);
            std::wstring imageNote;
            if (!CompositeImageEditsIntoDocument(
                    *job.document, exactScratch, nullptr, &imageNote,
                    &g_previewGeneration, job.generation,
                    effectiveBase.get(), &compositorCache) || stale()) {
                if (!stale()) RecordPreviewDeliveryFailure(job,
                    imageNote.empty() ? L"PSD 图片变换/替换精确合成失败。" : imageNote.c_str());
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    stale() ? L"stale" : L"failed");
                continue;
            }
            if (!imageNote.empty()) {
                if (!exactNote.empty()) exactNote += L" · ";
                exactNote += imageNote;
            }
        } else {
            scratchDirtyRois.clear();
        }

        auto exactResult = std::make_unique<PreviewAsyncResult>();
        exactResult->generation = job.generation;
        exactResult->operationKind = job.operation.kind;
        exactResult->sessionGeneration = job.sessionGeneration;
        exactResult->documentGeneration = job.documentGeneration;
        exactResult->requestGeneration = job.requestGeneration;
        exactResult->revision = job.revision;
        exactResult->layer = job.layer;
        exactResult->exactReady = true;
        exactResult->exactPreview = ResizeRasterForPreview(exactScratch, job.previewMaxEdge);
        ConvertRasterToBgra(exactResult->exactPreview, exactResult->exactBgra);
        exactResult->exactNote = std::move(exactNote);
        exactResult->overflowWarnings = std::move(overflowWarnings);
        if (!job.nativeBase) exactResult->nativeBase = std::move(hydratedNativeBase);
        if (!stale() &&
            g_controlledPreviewPostPause.load(std::memory_order_acquire) &&
            PsdControlledGuiValidationMode()) {
            g_controlledPreviewPostPaused.store(true, std::memory_order_release);
            while (g_controlledPreviewPostPause.load(std::memory_order_acquire) &&
                   PsdControlledGuiValidationMode()) {
                Sleep(1);
            }
            g_controlledPreviewPostPaused.store(false, std::memory_order_release);
        }

        // StopPreviewWorker() takes this same mutex while invalidating the
        // generation and clearing the pending job. Holding it across the
        // final check and PostMessage makes close/drain and producer posting a
        // single ordered event. PostPreviewAsyncResult does not take this
        // mutex, so this is intentionally not recursive locking.
        std::lock_guard<std::mutex> postLock(g_previewWorkerMutex);
        if (g_previewGeneration.load(std::memory_order_relaxed) == job.generation) {
            const bool posted = PostPreviewAsyncResult(job.notifyWindow, std::move(exactResult));
            g_controlledPreviewPostAccepted.store(posted, std::memory_order_release);
            if (!posted) StorePreviewDeliveryFailureLocked(
                job, L"PSD 精确预览结果未能投递到工作区；当前修改已保留，但预览不可用。");
        } else {
            g_controlledPreviewPostAccepted.store(false, std::memory_order_release);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
        }

        // Do not launch a second native-resolution neutral-backdrop pass here.
        // That pass doubled memory bandwidth/CPU after every settle and was the
        // main reason the UI still felt heavy while the worker was running.
        // Interactive backdrop generation stays bounded to preview resolution.
        } catch (const std::exception& error) {
            if (!stale()) {
                const std::wstring reason = L"PSD 精确预览工作线程异常：" + Utf8ToWide(error.what());
                RecordPreviewDeliveryFailure(job, reason.c_str());
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
            }
        } catch (...) {
            if (!stale()) {
                RecordPreviewDeliveryFailure(job, L"PSD 精确预览工作线程发生未知异常。");
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
            }
        }
    }
}

bool EnsurePreviewWorkerStarted() {
    std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
    if (g_previewWorker.joinable()) return true;
    try {
        g_previewWorkerStop = false;
        g_previewWorker = std::thread(PreviewWorkerMain);
        return true;
    } catch (...) {
        return false;
    }
}

void CancelExactPreviewWork() {
    g_textMoveProxyLive = false;
    if (g_hwnd) {
        KillTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
        if (!g_readyNotificationPending) KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
    }
    std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
    g_previewGeneration.fetch_add(1, std::memory_order_relaxed);
    g_previewPendingJob.reset();
    g_previewDeliveryFailure.reset();
    g_previewAsyncPending = false;
}

void QueueExactPreviewAsync() {
    if (!g_doc) return;
    const PreviewOperation operation = DescribePreviewOperation(*g_doc);
    if (!operation.hasVisualEdits()) return;
    if (!operation.supported) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        g_previewGpuLive = false;
        SetPsdOperationStatus(operation.unsupportedReason.empty()
            ? L"当前 PSD 变换无法安全生成预览，已保留最后一次有效画面。"
            : operation.unsupportedReason);
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }
    if (!EnsurePreviewWorkerStarted()) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        SetPsdOperationStatus(L"无法启动 PSD 精确预览线程；当前修改已保留，编辑已暂停。");
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }

    PreviewAsyncJob job;
    job.generation = g_previewGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewPendingJob.reset();
        g_previewDeliveryFailure.reset();
        g_previewAsyncPending = false;
    }
    job.operation = operation;
    job.sessionGeneration = g_sessionGeneration;
    job.documentGeneration = g_documentGeneration;
    job.requestGeneration = job.generation;
    job.revision = g_currentRevision;
    job.layer = g_selectedLayer >= 0 ? g_selectedLayer : g_selectedImageLayer;
    job.notifyWindow = g_hwnd;
    job.document = SnapshotPsdDocument(job.layer);
    if (!job.document) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        SetPsdOperationStatus(L"无法创建 PSD 精确预览快照；当前修改已保留，编辑已暂停。");
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }
    job.nativeBase = g_imageNativeBasePreview;
    job.path = g_openPath;
    job.compositeDecoder = g_compositePreviewDecoder;
    job.previewMaxEdge = CurrentPreviewBudgetEdge();


    if (!g_hwnd || !SetTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY, 100, nullptr)) {
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        g_previewGpuLive = false;
        SetPsdOperationStatus(L"无法启动 PSD 预览恢复定时器；当前修改已保留，编辑已暂停。");
        UpdatePsdWorkspaceReadinessUiState();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        // Latest-only queue: rapid drag/scale changes replace queued stale work.
        g_previewDeliveryFailure.reset();
        g_previewPendingJob = std::move(job);
        g_previewAsyncPending = true;
    }
    g_previewWorkerCv.notify_one();
}

void ScheduleExactPreviewAsync() {
    // A running job for the previous draft is stale immediately, not after the
    // debounce. This also invalidates cached overflow bounds.
    CancelExactPreviewWork();
    RefreshTextOverflowWarningUi();
    if (g_doc && !g_doc->hasVisualTextEdit() && !HasPendingImagePreviewEdit()) {
        g_imageStackApproxNote.clear();
        RebuildImagePreviewCache();
        UpdateImagePreviewHint();
        return;
    }
    if (!g_hwnd) {
        QueueExactPreviewAsync();
        return;
    }
    KillTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
    if (!SetTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE,
            IMAGE_EXACT_PREVIEW_DEBOUNCE_MS, nullptr)) {
        // Debounce timer exhaustion must not silently suppress exact preview.
        QueueExactPreviewAsync();
    }
}

void StopPreviewWorker() {
    // Session close must never wait for a full-resolution exact preview. Invalidate
    // the generation and drop queued work, but keep the single process-lifetime
    // worker alive; an in-flight pass sees the stale generation at its existing
    // cancellation checkpoints and retires without touching the closed workspace.
    if (g_hwnd) KillTimer(g_hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
    if (g_hwnd) KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewGeneration.fetch_add(1, std::memory_order_relaxed);
        g_previewPendingJob.reset();
        g_previewDeliveryFailure.reset();
        g_previewAsyncPending = false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdExactPreview,
        CurrentPsdMetricsContext(g_previewGeneration.load(std::memory_order_relaxed)),
        L"close");
    g_previewWorkerCv.notify_all();
}

void ShutdownPreviewWorker() {
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        g_previewGeneration.fetch_add(1, std::memory_order_relaxed);
        g_previewWorkerStop = true;
        g_previewPendingJob.reset();
        g_previewDeliveryFailure.reset();
        g_previewAsyncPending = false;
    }
    g_previewWorkerCv.notify_all();
    if (g_previewWorker.joinable()) g_previewWorker.join();
}

bool DocumentHasPendingImageReplacement(const ITextDocument& doc) {
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        if (doc.imageInfo(i).sourceImage) return true;
    }
    return false;
}

bool HasPendingImageReplacement() {
    return g_doc && DocumentHasPendingImageReplacement(*g_doc);
}

bool DocumentHasPendingImagePreviewEdit(const ITextDocument& doc) {
    for (size_t i = 0; i < doc.imageLayerCount(); ++i) {
        const auto& image = doc.imageInfo(i);
        if (image.sourceImage || ImageContentTransformChanged(image) || ImageContainerChanged(image))
            return true;
    }
    return false;
}

bool HasPendingImagePreviewEdit() {
    return g_doc && DocumentHasPendingImagePreviewEdit(*g_doc);
}

std::optional<psdtext::RgbRaster> NativeImagePreviewBase(std::string& note) {
    if (!g_doc) return std::nullopt;

    // Text mutations require the document's edited composite. A retained
    // original/native base must never hide unsupported or changed text.
    if (g_doc->hasVisualTextEdit()) return g_doc->editedTextPreview(0, note);

    // RefreshImageBasePreview keeps the native Photoshop composite cached.
    // Copying that raster for a settled delta is far cheaper than decoding the
    // PSD merged image again after every drag/zoom settle.
    if (g_imageNativeBasePreview &&
        g_imageNativeBasePreview->width != 0 &&
        g_imageNativeBasePreview->height != 0 &&
        !g_imageNativeBasePreview->rgb.empty()) {
        note = "native merged preview cache";
        return *g_imageNativeBasePreview;
    }

    // Safety fallback if a caller reaches here before the base preview cache.
    auto base = g_doc->editedTextPreview(0, note);
    if (base) return base;
    // Only original merged truth can use the host decoder; unsupported text
    // mutations must not be replaced by an unedited source composite.
    if (!g_doc->hasVisualTextEdit() && g_compositePreviewDecoder) {
        psdtext::RgbRaster decoded;
        if (g_compositePreviewDecoder(g_openPath, 0u, decoded, note, {})) return decoded;
    }

    // Native output cannot silently substitute an embedded thumbnail.
    return std::nullopt;
}


void ReleasePreviewD2DTarget() {
    g_previewHistoryTextFormat.Reset();
    g_previewHistorySelectedBrush.Reset();
    g_previewHistoryEdgeBrush.Reset();
    g_previewHistoryTextBrush.Reset();
    g_previewChromeBorderBrush.Reset();
    g_previewChromeFillBrush.Reset();
    g_previewD2dContext.Reset();
    g_previewD2dOutlineBrush.Reset();
    g_previewD2dExactBitmap.Reset();
    g_previewD2dBackdropBitmap.Reset();
    g_previewD2dSourceBitmap.Reset();
    g_textMoveBackgroundBitmap.Reset();
    g_textMoveGlyphBitmap.Reset();
    g_previewD2dTarget.Reset();
    g_previewD2dSourceIdentity = nullptr;
    g_previewExactBitmapDirty = true;
    g_previewBackdropBitmapDirty = true;
    g_previewSourceBitmapDirty = true;
}

bool EnsurePreviewD2DTarget(HWND hwnd) {
    if (!hwnd) return false;
    if (!g_previewD2dFactory) {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            g_previewD2dFactory.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return false;
    }

    RECT rc{};
    GetClientRect(hwnd, &rc);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

    if (!g_previewD2dTarget) {
        const auto hwndProps = D2D1::HwndRenderTargetProperties(
            hwnd, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_NONE);
        HRESULT hr = g_previewD2dFactory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_HARDWARE),
            hwndProps, g_previewD2dTarget.ReleaseAndGetAddressOf());
        g_previewD2dHardware = SUCCEEDED(hr);
        if (FAILED(hr)) {
            hr = g_previewD2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT),
                hwndProps, g_previewD2dTarget.ReleaseAndGetAddressOf());
            g_previewD2dHardware = false;
        }
        if (FAILED(hr) || !g_previewD2dTarget) return false;
        // Layout and bitmap destinations are expressed in device pixels. Keep
        // Direct2D on the same coordinate system at every monitor DPI.
        g_previewD2dTarget->SetDpi(96.0f, 96.0f);
        g_previewD2dContext.Reset();
        g_previewD2dTarget.As(&g_previewD2dContext);
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(246.0f / 255.0f, 246.0f / 255.0f, 246.0f / 255.0f, 1.0f),
            g_previewChromeFillBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(205.0f / 255.0f, 205.0f / 255.0f, 205.0f / 255.0f, 0.92f),
            g_previewChromeBorderBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(42.0f / 255.0f, 42.0f / 255.0f, 42.0f / 255.0f),
            g_previewHistoryTextBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(205.0f / 255.0f, 205.0f / 255.0f, 205.0f / 255.0f),
            g_previewHistoryEdgeBrush.ReleaseAndGetAddressOf());
        g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(232.0f / 255.0f, 226.0f / 255.0f, 218.0f / 255.0f),
            g_previewHistorySelectedBrush.ReleaseAndGetAddressOf());

        hr = g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(1.0f, 186.0f / 255.0f, 0.0f),
            g_previewD2dOutlineBrush.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            ReleasePreviewD2DTarget();
            return false;
        }
        g_previewExactBitmapDirty = true;
        g_previewBackdropBitmapDirty = true;
        g_previewSourceBitmapDirty = true;
        g_previewD2dSourceIdentity = nullptr;
    } else {
        const D2D1_SIZE_U current = g_previewD2dTarget->GetPixelSize();
        if (current.width != width || current.height != height) {
            const HRESULT hr = g_previewD2dTarget->Resize(D2D1::SizeU(width, height));
            if (FAILED(hr)) {
                ReleasePreviewD2DTarget();
                return EnsurePreviewD2DTarget(hwnd);
            }
        }
    }
    return true;
}

HRESULT CreatePreviewD2DBitmap(
    const std::vector<uint8_t>& bgra,
    uint32_t width,
    uint32_t height,
    D2D1_ALPHA_MODE alphaMode,
    ComPtr<ID2D1Bitmap>& out) {
    out.Reset();
    if (!g_previewD2dTarget || width == 0 || height == 0 ||
        bgra.size() != static_cast<size_t>(width) * height * 4u) {
        return E_INVALIDARG;
    }
    const auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, alphaMode));
    return g_previewD2dTarget->CreateBitmap(
        D2D1::SizeU(width, height), bgra.data(), width * 4u, props, out.ReleaseAndGetAddressOf());
}

bool EnsureTextMoveProxyBitmaps() {
    if (!g_textMoveProxy || !g_previewD2dTarget) return false;
    if (g_textMoveBackgroundBitmap && g_textMoveGlyphBitmap) return true;
    const auto& proxy = *g_textMoveProxy;
    if (FAILED(CreatePreviewD2DBitmap(proxy.backgroundBgra, proxy.width, proxy.height,
            D2D1_ALPHA_MODE_IGNORE, g_textMoveBackgroundBitmap)) ||
        FAILED(CreatePreviewD2DBitmap(proxy.glyphBgra, proxy.glyphWidth, proxy.glyphHeight,
            D2D1_ALPHA_MODE_PREMULTIPLIED, g_textMoveGlyphBitmap))) {
        g_textMoveBackgroundBitmap.Reset();
        g_textMoveGlyphBitmap.Reset();
        return false;
    }
    return true;
}

bool EnsurePreviewExactBitmap() {
    if (!g_previewD2dTarget || g_imagePreviewBgra.empty() ||
        g_imageCompositedPreview.width == 0 || g_imageCompositedPreview.height == 0) {
        return false;
    }
    if (!g_previewExactBitmapDirty && g_previewD2dExactBitmap) return true;
    const HRESULT hr = CreatePreviewD2DBitmap(
        g_imagePreviewBgra,
        g_imageCompositedPreview.width,
        g_imageCompositedPreview.height,
        D2D1_ALPHA_MODE_IGNORE,
        g_previewD2dExactBitmap);
    g_previewExactBitmapDirty = FAILED(hr);
    return SUCCEEDED(hr);
}

bool EnsurePreviewBackdropBitmap() {
    if (!g_previewD2dTarget || g_imageFastBackdropBgra.empty() ||
        g_imageFastBackdropPreview.width == 0 || g_imageFastBackdropPreview.height == 0) {
        return false;
    }
    if (!g_previewBackdropBitmapDirty && g_previewD2dBackdropBitmap) return true;
    const HRESULT hr = CreatePreviewD2DBitmap(
        g_imageFastBackdropBgra,
        g_imageFastBackdropPreview.width,
        g_imageFastBackdropPreview.height,
        D2D1_ALPHA_MODE_IGNORE,
        g_previewD2dBackdropBitmap);
    g_previewBackdropBitmapDirty = FAILED(hr);
    return SUCCEEDED(hr);
}

bool EnsurePreviewSourceBitmap() {
    if (!g_previewD2dTarget || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        return false;
    }
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const auto source = ii.sourceImage ? ii.sourceImage : ii.interactionSourcePreview;
    if (!source || source->width == 0 || source->height == 0 ||
        source->rgba.size() != static_cast<size_t>(source->width) * source->height * 4u) {
        return false;
    }
    if (!g_previewSourceBitmapDirty && g_previewD2dSourceBitmap &&
        g_previewD2dSourceIdentity == source.get()) {
        return true;
    }

    const auto& src = *source;
    const UINT deviceMax = g_previewD2dTarget->GetMaximumBitmapSize();
    const uint32_t interactionMax = std::min<uint32_t>(
        deviceMax, std::min<uint32_t>(
            IMAGE_INTERACTION_SOURCE_MAX_EDGE, CurrentPreviewBudgetEdge()));
    const double scale = std::min(
        1.0,
        static_cast<double>(interactionMax) /
            std::max<uint32_t>(1u, std::max(src.width, src.height)));
    const uint32_t outW = std::max<uint32_t>(1u,
        static_cast<uint32_t>(std::lround(src.width * scale)));
    const uint32_t outH = std::max<uint32_t>(1u,
        static_cast<uint32_t>(std::lround(src.height * scale)));

    // GPU interaction never needs the full replacement source. Sample directly
    // into a <=1024 px/current-preview-budget premultiplied bitmap so a 13MP/40MP
    // source does not cause a giant CPU
    // conversion and PCIe upload on the first mouse move.
    std::vector<uint8_t> premulBgra(static_cast<size_t>(outW) * outH * 4u);
    struct SourceAxisSample {
        uint32_t i0 = 0;
        uint32_t i1 = 0;
        float w = 0.0f;
    };
    std::vector<SourceAxisSample> xmap(outW);
    for (uint32_t x = 0; x < outW; ++x) {
        const double fx = ((static_cast<double>(x) + 0.5) * src.width / outW) - 0.5;
        const int raw0 = static_cast<int>(std::floor(fx));
        const int raw1 = raw0 + 1;
        xmap[x].i0 = static_cast<uint32_t>(std::clamp(raw0, 0, static_cast<int>(src.width) - 1));
        xmap[x].i1 = static_cast<uint32_t>(std::clamp(raw1, 0, static_cast<int>(src.width) - 1));
        xmap[x].w = static_cast<float>(fx - raw0);
    }
    for (uint32_t y = 0; y < outH; ++y) {
        const double fy = ((static_cast<double>(y) + 0.5) * src.height / outH) - 0.5;
        const int rawY0 = static_cast<int>(std::floor(fy));
        const int rawY1 = rawY0 + 1;
        const uint32_t y0 = static_cast<uint32_t>(std::clamp(rawY0, 0, static_cast<int>(src.height) - 1));
        const uint32_t y1 = static_cast<uint32_t>(std::clamp(rawY1, 0, static_cast<int>(src.height) - 1));
        const float wy = static_cast<float>(fy - rawY0);
        const float iy = 1.0f - wy;
        const uint8_t* row0 = src.rgba.data() + static_cast<size_t>(y0) * src.width * 4u;
        const uint8_t* row1 = src.rgba.data() + static_cast<size_t>(y1) * src.width * 4u;
        uint8_t* dst = premulBgra.data() + static_cast<size_t>(y) * outW * 4u;
        for (uint32_t x = 0; x < outW; ++x) {
            const auto& xm = xmap[x];
            const float wx = xm.w;
            const float ix = 1.0f - wx;
            const float w00 = ix * iy;
            const float w10 = wx * iy;
            const float w01 = ix * wy;
            const float w11 = wx * wy;
            const uint8_t* p00 = row0 + static_cast<size_t>(xm.i0) * 4u;
            const uint8_t* p10 = row0 + static_cast<size_t>(xm.i1) * 4u;
            const uint8_t* p01 = row1 + static_cast<size_t>(xm.i0) * 4u;
            const uint8_t* p11 = row1 + static_cast<size_t>(xm.i1) * 4u;
            const float a00 = p00[3] / 255.0f;
            const float a10 = p10[3] / 255.0f;
            const float a01 = p01[3] / 255.0f;
            const float a11 = p11[3] / 255.0f;
            const float a = w00 * a00 + w10 * a10 + w01 * a01 + w11 * a11;
            const size_t d = static_cast<size_t>(x) * 4u;
            // D2D wants premultiplied BGRA. Keep premultiplication inside the
            // four source taps so transparent RGB never bleeds into edges.
            for (int dc = 0; dc < 3; ++dc) {
                const int sc = dc == 0 ? 2 : (dc == 2 ? 0 : 1);
                const float v = w00 * p00[sc] * a00 + w10 * p10[sc] * a10 +
                                w01 * p01[sc] * a01 + w11 * p11[sc] * a11;
                dst[d + static_cast<size_t>(dc)] = static_cast<uint8_t>(std::clamp<int>(
                    static_cast<int>(v + 0.5f), 0, 255));
            }
            dst[d + 3u] = static_cast<uint8_t>(std::clamp<int>(
                static_cast<int>(a * 255.0f + 0.5f), 0, 255));
        }
    }
    const HRESULT hr = CreatePreviewD2DBitmap(
        premulBgra, outW, outH,
        D2D1_ALPHA_MODE_PREMULTIPLIED,
        g_previewD2dSourceBitmap);
    if (FAILED(hr)) {
        g_previewSourceBitmapDirty = true;
        g_previewD2dSourceIdentity = nullptr;
        return false;
    }
    g_previewSourceBitmapDirty = false;
    g_previewD2dSourceIdentity = source.get();
    return true;
}

D2D1_RECT_F PreviewRectF(const RECT& rc) {
    return D2D1::RectF(
        static_cast<FLOAT>(rc.left), static_cast<FLOAT>(rc.top),
        static_cast<FLOAT>(rc.right), static_cast<FLOAT>(rc.bottom));
}

D2D1_RECT_F FastReplacementDestRect(
    const ImageLayerUiInfo& ii,
    const DecodedReplacementImage& source,
    const RECT& previewRect) {
    const double targetW = std::max<double>(1.0, static_cast<double>(ii.right - ii.left));
    const double targetH = std::max<double>(1.0, static_cast<double>(ii.bottom - ii.top));
    const ImageFitMode fitMode = ii.sourceImage ? ii.fitMode : ImageFitMode::Stretch;
    const ImagePlacement placement = ResolveImagePlacement(
        static_cast<double>(source.width), static_cast<double>(source.height),
        targetW, targetH, fitMode, ii.userScale, ii.offsetX, ii.offsetY);
    const double drawW = placement.width;
    const double drawH = placement.height;
    const double localX = placement.offset_x;
    const double localY = placement.offset_y;

    const double sx = static_cast<double>(previewRect.right - previewRect.left) /
        std::max<uint32_t>(1u, g_doc->documentWidth());
    const double sy = static_cast<double>(previewRect.bottom - previewRect.top) /
        std::max<uint32_t>(1u, g_doc->documentHeight());
    return D2D1::RectF(
        static_cast<FLOAT>(previewRect.left + (ii.left + localX) * sx),
        static_cast<FLOAT>(previewRect.top + (ii.top + localY) * sy),
        static_cast<FLOAT>(previewRect.left + (ii.left + localX + drawW) * sx),
        static_cast<FLOAT>(previewRect.top + (ii.top + localY + drawH) * sy));
}

D2D1_RECT_F FastReplacementClipRect(const ImageLayerUiInfo& ii, const RECT& previewRect) {
    const double sx = static_cast<double>(previewRect.right - previewRect.left) /
        std::max<uint32_t>(1u, g_doc->documentWidth());
    const double sy = static_cast<double>(previewRect.bottom - previewRect.top) /
        std::max<uint32_t>(1u, g_doc->documentHeight());
    return D2D1::RectF(
        static_cast<FLOAT>(previewRect.left + ii.left * sx),
        static_cast<FLOAT>(previewRect.top + ii.top * sy),
        static_cast<FLOAT>(previewRect.left + ii.right * sx),
        static_cast<FLOAT>(previewRect.top + ii.bottom * sy));
}

void InvalidateFastInteractionBackdrop() {
    g_previewFastBackdropLayer = -1;
    g_previewFastBackdropSourceIdentity = nullptr;
    g_imageFastBackdropPreview = {};
    g_imageFastBackdropBgra.clear();
    g_previewFastSuppressedLayers.clear();
    g_previewFastOccluderBounds.clear();
    g_previewBackdropBitmapDirty = true;
    g_previewD2dBackdropBitmap.Reset();
}

bool BuildFastInteractionBackdrop() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount() ||
        g_imageBasePreview.width == 0 || g_imageBasePreview.height == 0 ||
        g_imageBasePreview.rgb.empty()) {
        return false;
    }
    const auto& selected = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    if (selected.right <= selected.left || selected.bottom <= selected.top) return false;
    const auto sourceIdentity = selected.sourceImage
        ? selected.sourceImage.get() : selected.interactionSourcePreview.get();
    if (!sourceIdentity || (!selected.originalRaster && !selected.interactionSourcePreview)) return false;
    const auto operation = DescribePreviewOperation(*g_doc);
    // The fast image-only compositor cannot replay committed text raster
    // edits. Keep the last accepted frame and let the exact worker settle.
    if (!operation.supported || operation.hasTextEdit) return false;

    // The D2D overlay is above the merged backdrop. It is safe around ordinary
    // upper layers only while the moving target does not intersect their bounds.
    g_previewFastOccluderBounds.clear();
    for (size_t i = 0; i < g_doc->rawLayerCount(); ++i) {
        const auto raw = g_doc->rawLayerInfo(i);
        if (!raw.visible || raw.stack_index <= selected.stackIndex) continue;
        if (raw.section_type == psdtext::LayerSectionType::GroupEnd) continue;
        if (raw.section_type == psdtext::LayerSectionType::GroupOpen ||
            raw.section_type == psdtext::LayerSectionType::GroupClosed || raw.adjustment_or_fill) continue;
        if (raw.text_index && raw.image_index) continue;
        if (raw.text_index) {
            if (*raw.text_index >= g_doc->layerCount()) continue;
            const auto& upper = g_doc->info(*raw.text_index);
            if (!upper.visible || upper.opacity == 0) continue;
            if (upper.originalBounds) {
                const auto& b = *upper.originalBounds;
                if (b[3] > b[1] && b[2] > b[0])
                    g_previewFastOccluderBounds.push_back({b[1] + upper.translationX, b[0] + upper.translationY,
                                                           b[3] + upper.translationX, b[2] + upper.translationY});
            }
            continue;
        }
        if (raw.image_index) {
            if (*raw.image_index >= g_doc->imageLayerCount()) continue;
            const auto& upper = g_doc->imageInfo(*raw.image_index);
            if (!upper.visible || upper.opacity == 0 || upper.clipping != 0) continue;
            if (upper.right <= upper.left || upper.bottom <= upper.top) continue;
            g_previewFastOccluderBounds.push_back({upper.left, upper.top, upper.right, upper.bottom});
            continue;
        }
    }

    // A fast backdrop is allowed to consume only the bounded source proxy that
    // the thumbnail worker prepared. Never decode the full PSD layer on the UI.
    if (g_previewFastBackdropLayer == g_selectedImageLayer &&
        g_previewFastBackdropSourceIdentity == sourceIdentity &&
        !g_imageFastBackdropBgra.empty() &&
        g_imageFastBackdropPreview.width == g_imageBasePreview.width &&
        g_imageFastBackdropPreview.height == g_imageBasePreview.height) {
        return true;
    }

    g_previewFastSuppressedLayers =
        selected.smartObjectEmbedded && !selected.smartObjectId.empty()
            ? SharedEmbeddedSmartObjectInstances(static_cast<size_t>(g_selectedImageLayer))
            : std::vector<size_t>{static_cast<size_t>(g_selectedImageLayer)};
    if (selected.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked) {
        const auto attached = CollectAttachedChildrenForBase(*g_doc, selected.stackIndex);
        for (size_t childIdx : attached.imageIndices) {
            if (std::find(g_previewFastSuppressedLayers.begin(), g_previewFastSuppressedLayers.end(), childIdx) ==
                g_previewFastSuppressedLayers.end()) {
                g_previewFastSuppressedLayers.push_back(childIdx);
            }
        }
    }
    std::unordered_set<size_t> suppressed(
        g_previewFastSuppressedLayers.begin(), g_previewFastSuppressedLayers.end());

    // Never run the native-resolution delta synchronously from mouse/slider
    // input. A preview-sized neutral backdrop is cheap enough for the first
    // frame; the worker replaces it with the native-quality backdrop later.
    const std::wstring settledNote = g_imageStackApproxNote;
    // Incremental fast composition always starts from the original-sized
    // accepted base. Reusing an already composited preview as the next base
    // stack folded the previous gesture's pixels into every new frame (ghosts).
    const psdtext::RgbRaster& baseCanvas = g_imageBasePreview;
    g_imageFastBackdropPreview = baseCanvas;
    const bool composed = CompositeImageEditsInto(
        g_imageFastBackdropPreview, &suppressed, &baseCanvas, true);
    g_imageStackApproxNote = settledNote;
    if (!composed) {
        g_imageFastBackdropPreview = baseCanvas;
    }
    ConvertRasterToBgra(g_imageFastBackdropPreview, g_imageFastBackdropBgra);
    g_previewFastBackdropLayer = g_selectedImageLayer;
    g_previewFastBackdropSourceIdentity = sourceIdentity;
    g_previewBackdropBitmapDirty = true;
    g_previewD2dBackdropBitmap.Reset();
    return !g_imageFastBackdropBgra.empty();
}

// Determine whether the current image target intersects any supported upper-layer bounds.
bool FastImageOverlayOccludedByUpperLayer() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return true;
    const auto& target = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const qiewer::psdedit::PreviewLayerBounds targetBounds{
        target.left, target.top, target.right, target.bottom};
    return std::any_of(g_previewFastOccluderBounds.begin(), g_previewFastOccluderBounds.end(),
        [&](const auto& upper) {
            return qiewer::psdedit::PreviewLayerBoundsOverlap(targetBounds, upper);
        });
}

void UpdateFastImageOverlayOcclusionState() {
    if (g_previewFastBackdropLayer != g_selectedImageLayer) return;
    // During an active drag or scale gesture, always keep the live GPU overlay
    // visible so the user sees real-time pixel movement instead of only a yellow
    // outline; exact upper-layer occlusion is composited on release/settle.
    const bool canDrawFast = g_previewDragging || !FastImageOverlayOccludedByUpperLayer();
    if (canDrawFast == g_previewFastInteraction) return;
    g_previewFastInteraction = canDrawFast;
    g_previewGpuLive = canDrawFast;
}

// The existing gesture snapshot owns both image and text moves. Negative
// identities below -1 distinguish text from image indices without a second history.
int TextInteractionIdentity(int index) { return -2 - index; }
constexpr int GroupInteractionIdentity = -1000001;

bool BeginPsdGroupMoveTransaction(const UnifiedLayerRef& group) {
    if (!PsdCanMutate() || !g_doc || !group.group || g_textEditPending) return false;
    if (g_imageInteractionBaseline && g_imageInteractionLayer == GroupInteractionIdentity) {
        KillImagePreviewSettleTimer(g_hwnd);
        return true;
    }
    std::wstring reason;
    if (!GroupMoveCapability(group, &reason)) {
        SetPsdOperationStatus(reason);
        return false;
    }
    FinishPsdImageInteraction();
    auto baseline = SnapshotPsdDocument();
    if (!baseline) {
        SetPsdOperationStatus(L"无法创建图层组移动快照，本次修改未应用。");
        return false;
    }
    g_imageInteractionBaseline = std::move(baseline);
    g_imageInteractionLayer = GroupInteractionIdentity;
    CancelExactPreviewWork();
    return true;
}

bool BeginPsdTextMoveTransaction() {
    if (!PsdCanMutate() || !g_doc || g_selectedLayer < 0 || g_textEditPending) return false;
    const auto capability = g_doc->textContainerTransformCapability(static_cast<size_t>(g_selectedLayer));
    if (!capability) { SetPsdOperationStatus(capability.reason); return false; }
    const size_t index = static_cast<size_t>(g_selectedLayer);
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked &&
        g_doc->info(index).clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc, g_doc->info(index).stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return false;
        }
    }
    if (!TextMoveProxyPresentationEligible(*g_doc, index)) {
        SetPsdOperationStatus(L"当前文档已有其他视觉编辑，文字移动只能使用精确预览。");
        return false;
    }
    if (!TextMoveProxyCurrent(index)) {
        RequestTextMoveProxy(index);
        SetPsdOperationStatus(L"正在后台验证文字与背景合成；完成后可移动文字。");
        return false;
    }
    if (!g_textMoveProxy) {
        SetPsdOperationStatus(L"原始文字合成无法安全验证，请使用 Photoshop 移动。");
        return false;
    }
    const int identity = TextInteractionIdentity(g_selectedLayer);
    if (g_imageInteractionBaseline && g_imageInteractionLayer == identity) {
        KillImagePreviewSettleTimer(g_hwnd);
        return true;
    }
    FinishPsdImageInteraction();
    auto baseline = SnapshotPsdDocument(g_selectedLayer);
    if (!baseline) return false;
    g_imageInteractionBaseline = std::move(baseline);
    g_imageInteractionLayer = identity;
    CancelExactPreviewWork();
    g_textMoveProxyLive = true;
    return true;
}

void SetTextMoveDraft(LayerInfo& layer, double x, double y) {
    layer.translationX = static_cast<int32_t>(std::lround(std::clamp(x, -1000000.0, 1000000.0)));
    layer.translationY = static_cast<int32_t>(std::lround(std::clamp(y, -1000000.0, 1000000.0)));
    layer.dirty = layer.nameChanged || HasVisualTextChange(layer);
}

bool BeginPsdImageInteractionTransaction() {
    if (!PsdCanMutate() || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    if (g_imageInteractionBaseline) {
        if (g_imageInteractionLayer == g_selectedImageLayer) return true;
        FinishPsdImageInteraction();
    }
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked) {
        const auto& baseImage = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
        if (baseImage.clipping == 0) {
            std::wstring reason;
            if (!AttachedChildrenCanTransform(*g_doc, baseImage.stackIndex, &reason)) {
                SetPsdOperationStatus(reason);
                return false;
            }
        }
    }
    try {
        g_imageInteractionBaseline = SnapshotPsdDocument(g_selectedImageLayer);
        if (!g_imageInteractionBaseline) {
            SetPsdOperationStatus(L"无法创建图片操作撤销快照，本次修改未应用。");
            return false;
        }
        g_imageInteractionLayer = g_selectedImageLayer;
        return true;
    } catch (...) {
        g_imageInteractionBaseline.reset();
        g_imageInteractionLayer = -1;
        return false;
    }
}

bool BeginFastImageInteraction() {
    if (!BeginPsdImageInteractionTransaction()) return false;
    if (g_hwnd) KillImagePreviewSettleTimer(g_hwnd);
    if (g_previewFastInteraction) return true;
    CancelExactPreviewWork();
    g_previewGpuLive = false;
    if (!g_imagePreview || !EnsurePreviewD2DTarget(g_imagePreview)) {
        InvalidateFastInteractionBackdrop();
        return false;
    }
    if (!EnsurePreviewSourceBitmap()) {
        InvalidateFastInteractionBackdrop();
        return false;
    }
    if (!BuildFastInteractionBackdrop()) {
        InvalidateFastInteractionBackdrop();
        SetPsdOperationStatus(L"当前图层无法安全使用实时覆盖预览；将使用后台精确预览。");
        return false;
    }
    if (!EnsurePreviewBackdropBitmap()) {
        InvalidateFastInteractionBackdrop();
        return false;
    }
    const bool canDrawFast = true;
    g_previewFastInteraction = canDrawFast;
    g_previewGpuLive = canDrawFast;
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    return true;
}

void EndFastImageInteraction(bool rebuildExact) {
    if (!g_previewFastInteraction && !rebuildExact && !g_imageInteractionBaseline) return;
    g_previewFastInteraction = false;
    KillImagePreviewSettleTimer(g_hwnd);
    bool changed = false;
    const bool groupMove = g_imageInteractionLayer == GroupInteractionIdentity;
    const bool textMove = g_imageInteractionLayer < -1 && !groupMove;
    if (g_imageInteractionBaseline) {
        auto baseline = std::move(g_imageInteractionBaseline);
        g_imageInteractionLayer = -1;
        changed = CommitOperationFromBaseline(std::move(baseline),
            groupMove ? L"移动图层组" : (textMove ? L"移动文字" : L"调整图片"));
        if (groupMove) RefreshUnifiedLayerRowsPreserveSelection();
        else if (textMove && g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
    }
    if (changed) {
        // Keep the D2D overlay only while it cannot cover an upper layer.
        const bool fastOverlayStillExact = !textMove &&
            g_previewFastBackdropLayer == g_selectedImageLayer &&
            !FastImageOverlayOccludedByUpperLayer();
        g_previewGpuLive = rebuildExact && HasPendingImagePreviewEdit() && fastOverlayStillExact;
        ScheduleExactPreviewAsync();
        // Keep the worker-proved bounded text frame until the exact revision
        // arrives. A no-op, cancellation or other edit retires it.
        g_textMoveProxyLive = textMove && PsdCanMutate() && g_selectedLayer >= 0 &&
            TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) && g_textMoveProxy &&
            HasTextTranslation(g_doc->info(static_cast<size_t>(g_selectedLayer)));
    } else {
        g_previewGpuLive = false;
        g_textMoveProxyLive = false;
    }
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

void KillImagePreviewSettleTimer(HWND hwnd) {
    if (!hwnd) hwnd = g_hwnd;
    if (g_imagePreviewSettleTimerId && hwnd)
        KillTimer(hwnd, g_imagePreviewSettleTimerId);
    g_imagePreviewSettleTimerId = 0;
}

void ScheduleFastImagePreviewSettle() {
    if (!g_hwnd) return;
    KillImagePreviewSettleTimer(g_hwnd);
    ++g_imagePreviewSettleTimerSerial;
    if (g_imagePreviewSettleTimerSerial == 0) ++g_imagePreviewSettleTimerSerial;
    const UINT_PTR timerId = IDT_IMAGE_PREVIEW_SETTLE_BASE |
        (static_cast<UINT_PTR>(g_imagePreviewSettleTimerSerial) & 0x3FFFFFFFu);
    if (!SetTimer(g_hwnd, timerId, IMAGE_PREVIEW_SETTLE_MS, nullptr)) {
        // A failed settle timer must not leave an open gesture with no commit path.
        FinishPsdImageInteraction();
        return;
    }
    g_imagePreviewSettleTimerId = timerId;
}

void StopImageScaleFrameTimer() {
    if (g_previewScaleFrameTimerArmed && g_hwnd) {
        KillTimer(g_hwnd, IDT_IMAGE_SCALE_FRAME);
        g_previewScaleFrameTimerArmed = false;
    }
}

bool ScheduleImageScaleFrame() {
    if (!g_hwnd) return false;
    if (g_previewScaleFrameTimerArmed) return true;
    g_previewScaleFrameTimerArmed =
        SetTimer(g_hwnd, IDT_IMAGE_SCALE_FRAME, IMAGE_DRAG_FRAME_MS, nullptr) != 0;
    return g_previewScaleFrameTimerArmed;
}

void ApplyPendingImageScaleFrame(bool deferExactPreview = false) {
    if (!g_previewScaleFramePending || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        g_previewScaleFramePending = false;
        return;
    }
    g_previewScaleFramePending = false;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const LayerContainerState prevContainer = ii.currentContainer;
    const double nextScale = std::clamp(g_previewScaleLatestPos / 100.0, 0.25, 4.0);
    if (ii.containerMode == ContainerMode::Removed) {
        const double prior = std::max(0.01, ii.removedScale);
        ScaleRemovedImageContainer(ii, nextScale / prior);
        ii.removedScale = nextScale;
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    } else {
        ii.userScale = nextScale;
    }
    ii.pendingRaster.reset();
    ii.dirty = true;
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectTransformFast(static_cast<size_t>(g_selectedImageLayer));
    }
    UpdateFastImageOverlayOcclusionState();
    UpdateImageTransformTextOnly();
    if (g_previewFastInteraction || deferExactPreview) {
        if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    } else {
        RebuildImagePreviewCache();
    }
}

void RebuildImagePreviewCache() {
    // Gesture drafts are not committed revisions. Keep the last settled frame
    // until Commit/Cancel schedules the exact snapshot, even without D2D.
    if (g_imageInteractionBaseline) {
        if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
        return;
    }
    CancelExactPreviewWork();
    InvalidateFastInteractionBackdrop();
    g_previewGpuLive = false;
    if (g_imageBasePreview.width == 0 || g_imageBasePreview.height == 0) {
        g_imageCompositedPreview = {};
        g_imagePreviewBgra.clear();
    } else if (g_doc && (g_doc->hasVisualTextEdit() || HasPendingImagePreviewEdit())) {
        // Keep the last accepted raster until the worker admits this revision.
        // Never publish a partially composed raster or do a full decode on UI.
        QueueExactPreviewAsync();
    } else {
        g_imageCompositedPreview = g_imageBasePreview;
        ConvertPreviewToBgra();
    }
    g_previewExactBitmapDirty = true;
    g_previewD2dExactBitmap.Reset();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

void UpdateImagePreviewHint() {
    const bool embeddedThumbnail =
        g_imagePreviewSourceNote.find(L"using PSD embedded JPEG thumbnail fallback") != std::wstring::npos;
    std::wstring hint =
        L"预览：黄框=原图层容器 · 左键拖动位置 · 滚轮缩放画布 · 图层缩放用属性/滑轨 · 方向键微调";
    if (!g_imagePreviewSourceNote.empty()) {
        hint += L" · " + g_imagePreviewSourceNote;
    }
    if (!g_imageStackApproxNote.empty()) {
        hint += L" · " + g_imageStackApproxNote;
    }
    if (embeddedThumbnail) hint = L"当前为内嵌缩略图预览，清晰度受限。";
    if (g_imagePreviewHint) {
        SetWindowTextW(g_imagePreviewHint, hint.c_str());
        const bool visible = IsWindowVisible(g_imagePreviewHint) != FALSE;
        if (g_hwnd && ((embeddedThumbnail && !visible && g_propertyScroll == 0 &&
                       g_workspaceTool != PsdWorkspaceTool::Batch) || (!embeddedThumbnail && visible)))
            Layout(g_hwnd);
    }
}

void RefreshImageBasePreview(bool includeCurrentTextEdits) {
    // The original composite is installed by the initial preview worker and
    // remains the truth for this document. History restoration only changes
    // the editable projection, not the source cache.
    InvalidateFastInteractionBackdrop();
    if (g_doc && includeCurrentTextEdits && g_doc->hasVisualTextEdit()) {
        ScheduleExactPreviewAsync();
    } else {
        RebuildImagePreviewCache();
    }
}

void UpdateImageTransformUi() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        SetWindowTextW(g_imageTransformStatus, L"缩放/位置：—");
        if (g_imageScaleTrack) SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
        return;
    }
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool imageOwnsContainer = ii.containerMode == ContainerMode::Removed;
    const double scaleValue = imageOwnsContainer ? ii.removedScale : ii.userScale;
    const double xValue = imageOwnsContainer ? ii.currentContainer.x : ii.offsetX;
    const double yValue = imageOwnsContainer ? ii.currentContainer.y : ii.offsetY;
    const double rotationValue = imageOwnsContainer ? ii.currentContainer.rotation : ii.imageRotation;
    const int percent = static_cast<int>(std::lround(scaleValue * 100.0));
    SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, std::clamp(percent, 25, 400));
    g_loadingUi = true;
    SetDoubleControl(g_imageOffsetXEdit, xValue);
    SetDoubleControl(g_imageOffsetYEdit, yValue);
    SetDoubleControl(g_imageRotationEdit, rotationValue);
    g_loadingUi = false;
    std::wstring text = L"缩放 " + std::to_wstring(percent) + L"%  ·  X " +
                        std::to_wstring(static_cast<int>(std::lround(xValue))) + L" px  ·  Y " +
                        std::to_wstring(static_cast<int>(std::lround(yValue))) + L" px  ·  旋转 " +
                        std::to_wstring(static_cast<int>(std::lround(rotationValue))) + L"°";
    SetPsdDynamicLabelText(g_imageTransformStatus, text);
}

void UpdateImageTransformTextOnly(bool force) {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const ULONGLONG now = GetTickCount64();
    // Text/trackbar HWND traffic was surprisingly visible during high-rate
    // mouse input. Limit text refresh to ~30 Hz; the canvas itself still paints
    // as fast as WM_PAINT/D2D can consume invalidations.
    if (!force && now - g_previewTransformUiTick < 33) return;
    g_previewTransformUiTick = now;
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool imageOwnsContainer = ii.containerMode == ContainerMode::Removed;
    const double scaleValue = imageOwnsContainer ? ii.removedScale : ii.userScale;
    const double xValue = imageOwnsContainer ? ii.currentContainer.x : ii.offsetX;
    const double yValue = imageOwnsContainer ? ii.currentContainer.y : ii.offsetY;
    const double rotationValue = imageOwnsContainer ? ii.currentContainer.rotation : ii.imageRotation;
    const int percent = static_cast<int>(std::lround(scaleValue * 100.0));
    std::wstring text = L"缩放 " + std::to_wstring(percent) + L"%  ·  X " +
                        std::to_wstring(static_cast<int>(std::lround(xValue))) + L" px  ·  Y " +
                        std::to_wstring(static_cast<int>(std::lround(yValue))) + L" px  ·  旋转 " +
                        std::to_wstring(static_cast<int>(std::lround(rotationValue))) + L"°";
    SetWindowTextW(g_imageTransformStatus, text.c_str());
}

void CommitImageInteractionUiFeedback() {
    UpdateImageTransformUi();
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    UpdateDirtyStatus();
}

void ResetCurrentImageTransform() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const bool fast = BeginFastImageInteraction();
    if (!g_imageInteractionBaseline) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const LayerContainerState prevContainer = ii.currentContainer;
    if (ii.containerMode == ContainerMode::Removed && ii.removedBaseValid) {
        ii.currentContainer = ii.removedBaseContainer;
        ii.removedScale = 1.0;
        SyncImageBoundsFromContainer(ii);
    } else {
        ii.userScale = 1.0;
        ii.offsetX = 0.0;
        ii.offsetY = 0.0;
        ii.imageRotation = 0.0;
    }
    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    ii.pendingRaster.reset();
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectEditState(
            static_cast<size_t>(g_selectedImageLayer), false);
    }
    UpdateImageTransformUi();
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    if (fast) EndFastImageInteraction(true);
    else { RebuildImagePreviewCache(); EndFastImageInteraction(false); }
    UpdateDirtyStatus();
}

bool PsdPanelRectVisible(const RECT& rect) noexcept {
    return rect.right > rect.left && rect.bottom > rect.top;
}

std::wstring PsdHistoryLabel(int i) {
    if (i==0) return L"原始状态";
    const auto index=static_cast<std::size_t>(i-1);
    if (index<g_undoHistory.size()) return g_undoHistory[index].label;
    return g_redoHistory[g_redoHistory.size()-1-(index-g_undoHistory.size())].label;
}

void DrawPsdHistoryD2D(HWND hwnd) {
    if (!g_previewD2dTarget) return;
    const float scale=static_cast<float>(PsdWorkspaceDpi(hwnd))/96.0f;
    const float fontSize=qiewer::editorshell::kBodyFontLogicalPx*scale;
    if (!g_previewHistoryTextFormat || g_previewHistoryTextFormat->GetFontSize()!=fontSize) {
        ComPtr<IDWriteFactory> factory;
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) return;
        g_previewHistoryTextFormat.Reset();
        if (FAILED(factory->CreateTextFormat(L"Segoe UI",nullptr,DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,fontSize,L"zh-cn",&g_previewHistoryTextFormat))) return;
        g_previewHistoryTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    ComPtr<ID2D1SolidColorBrush> text = g_previewHistoryTextBrush;
    ComPtr<ID2D1SolidColorBrush> edge = g_previewHistoryEdgeBrush;
    ComPtr<ID2D1SolidColorBrush> selected = g_previewHistorySelectedBrush;
    if ((!text && FAILED(g_previewD2dTarget->CreateSolidColorBrush(D2D1::ColorF(42.0f/255,42.0f/255,42.0f/255),&text))) ||
        (!edge && FAILED(g_previewD2dTarget->CreateSolidColorBrush(D2D1::ColorF(205.0f/255,205.0f/255,205.0f/255),&edge))) ||
        (!selected && FAILED(g_previewD2dTarget->CreateSolidColorBrush(D2D1::ColorF(232.0f/255,226.0f/255,218.0f/255),&selected)))) return;
    text->SetColor(D2D1::ColorF(42.0f/255,42.0f/255,42.0f/255));
    const auto rect=[](const RECT& r) {return D2D1::RectF(static_cast<float>(r.left),static_cast<float>(r.top),
        static_cast<float>(r.right),static_cast<float>(r.bottom));};
    auto divider=rect(g_inspectorSplit.divider);
    g_previewD2dTarget->FillRectangle(D2D1::RectF(divider.left+12*scale,divider.top+2*scale,
        divider.right-12*scale,divider.top+4*scale),edge.Get());
    auto header=rect(g_inspectorSplit.header);header.left+=12*scale;header.right-=12*scale;
    const wchar_t* caption=g_historyCollapsed?L"历史记录  ▸":L"历史记录  ▾";
    g_previewD2dTarget->DrawTextW(caption,static_cast<UINT32>(wcslen(caption)),g_previewHistoryTextFormat.Get(),header,text.Get());
    if (g_historyCollapsed) return;
    const auto body=rect(g_inspectorSplit.history);
    g_previewD2dTarget->PushAxisAlignedClip(body,D2D1_ANTIALIAS_MODE_ALIASED);
    const int count=static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1);
    for (int i=0;i<count;++i) {
        auto row=D2D1::RectF(body.left+8*scale,body.top+(4+i*30)*scale-g_historyScroll,
            body.right-8*scale,body.top+(30+i*30)*scale-g_historyScroll);
        if (row.bottom<body.top || row.top>body.bottom) continue;
        const bool current=static_cast<std::size_t>(i)==g_undoHistory.size();
        if (current) g_previewD2dTarget->FillRectangle(row,selected.Get());
        text->SetColor(current?D2D1::ColorF(42.0f/255,42.0f/255,42.0f/255):D2D1::ColorF(108.0f/255,108.0f/255,108.0f/255));
        row.left+=8*scale;const auto label=PsdHistoryLabel(i);
        g_previewD2dTarget->DrawTextW(label.c_str(),static_cast<UINT32>(label.size()),g_previewHistoryTextFormat.Get(),row,text.Get(),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    g_previewD2dTarget->PopAxisAlignedClip();
}

void DrawPsdWorkspaceChromeD2D(HWND hwnd) {
    if (!g_previewD2dTarget) return;
    ComPtr<ID2D1SolidColorBrush> fill = g_previewChromeFillBrush;
    ComPtr<ID2D1SolidColorBrush> border = g_previewChromeBorderBrush;
    if ((!fill && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(246.0f / 255.0f, 246.0f / 255.0f, 246.0f / 255.0f, 1.0f), &fill))) ||
        (!border && FAILED(g_previewD2dTarget->CreateSolidColorBrush(
            D2D1::ColorF(205.0f / 255.0f, 205.0f / 255.0f, 205.0f / 255.0f, 0.92f), &border)))) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    RECT canvas = g_canvasRect;
    if (canvas.right <= canvas.left || canvas.bottom <= canvas.top) {
        // Until the first layout pass completes, keep the backing image fully
        // covered by the opaque shell instead of treating the entire client as
        // the hollow opening and allowing image pixels through the dock sides.
        canvas = RECT{client.left, client.top, client.left, client.top};
    }
    const auto fillRect = [&](const RECT& rect) {
        if (rect.right <= rect.left || rect.bottom <= rect.top) return;
        g_previewD2dTarget->FillRectangle(
            D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
                        static_cast<float>(rect.right), static_cast<float>(rect.bottom)), fill.Get());
    };
    // The fixed shell is one contiguous square frame. The center remains
    // untouched so the image viewport and its aspect-ratio fit stay in the
    // hollow middle between the three docked sides.
    fillRect(RECT{client.left, client.top, canvas.left, client.bottom});
    fillRect(RECT{canvas.right, client.top, client.right, client.bottom});
    fillRect(RECT{canvas.left, client.top, canvas.right, canvas.top});
    fillRect(RECT{canvas.left, canvas.bottom, canvas.right, client.bottom});
    const D2D1_RECT_F canvasOutline = D2D1::RectF(
        static_cast<float>(canvas.left), static_cast<float>(canvas.top),
        static_cast<float>(canvas.right), static_cast<float>(canvas.bottom));
    g_previewD2dTarget->DrawRectangle(canvasOutline, border.Get(),
        static_cast<float>(std::max(1, PsdUiPx(hwnd, 1))));

    const float radius = static_cast<float>(std::max(4, PsdUiPx(hwnd, 12)));
    for (const RECT& rect : {g_topPanelRect, g_batchPanelRect}) {
        if (!PsdPanelRectVisible(rect)) continue;
        const D2D1_RECT_F r = D2D1::RectF(
            static_cast<float>(rect.left), static_cast<float>(rect.top),
            static_cast<float>(rect.right), static_cast<float>(rect.bottom));
        const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(r, radius, radius);
        g_previewD2dTarget->FillRoundedRectangle(rounded, fill.Get());
        g_previewD2dTarget->DrawRoundedRectangle(rounded, border.Get(),
            static_cast<float>(std::max(1, PsdUiPx(hwnd, 1))));
    }
    DrawPsdHistoryD2D(hwnd);
}

void DrawPsdWorkspaceChromeGdi(HWND hwnd, HDC dc) {
    if (!dc) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    qiewer::editorshell::DrawDockedFrame(dc, client, g_canvasRect);
    qiewer::editorshell::DrawHistoryPane(dc,g_inspectorSplit,g_uiFont,g_historyCollapsed,
        static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1),static_cast<int>(g_undoHistory.size()),
        g_historyScroll,static_cast<float>(PsdWorkspaceDpi(hwnd))/96.0f,
        PsdHistoryLabel);
    HBRUSH fill = CreateSolidBrush(qiewer::editorshell::kPanelColor);
    HPEN border = CreatePen(PS_SOLID, std::max(1, PsdUiPx(hwnd, 1)), qiewer::editorshell::kPanelBorderColor);
    const HGDIOBJ oldBrush = SelectObject(dc, fill);
    const HGDIOBJ oldPen = SelectObject(dc, border);
    const int radius = std::max(4, PsdUiPx(hwnd, 12));
    for (const RECT& rect : {g_topPanelRect, g_batchPanelRect}) {
        if (!PsdPanelRectVisible(rect)) continue;
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(border);
    DeleteObject(fill);
}

void DrawPreviewBitmapD2D(ID2D1Bitmap* bitmap, const D2D1_RECT_F& destRect,
    float opacity = 1.0f, bool interactive = false) noexcept {
    if (!bitmap || !g_previewD2dTarget) return;
    D2D1_RECT_F aligned = destRect;
    const float dstW = aligned.right - aligned.left;
    const float dstH = aligned.bottom - aligned.top;
    if (!(dstW > 0.0f && dstH > 0.0f)) return;
    const D2D1_SIZE_U srcSize = bitmap->GetPixelSize();
    const float scaleX = dstW / std::max(1.0f, static_cast<float>(srcSize.width));
    const float scaleY = dstH / std::max(1.0f, static_cast<float>(srcSize.height));
    const float scale = std::max(scaleX, scaleY);
    if (std::fabs(scaleX - 1.0f) < 0.01f && std::fabs(scaleY - 1.0f) < 0.01f) {
        aligned.left = std::floor(aligned.left + 0.5f);
        aligned.top = std::floor(aligned.top + 0.5f);
        aligned.right = aligned.left + static_cast<float>(srcSize.width);
        aligned.bottom = aligned.top + static_cast<float>(srcSize.height);
    }
    if (g_previewD2dContext) {
        const D2D1_INTERPOLATION_MODE interp = interactive
            ? D2D1_INTERPOLATION_MODE_LINEAR
            : (scale >= 3.0f ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                             : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        g_previewD2dContext->DrawBitmap(bitmap, &aligned, opacity, interp);
    } else {
        const D2D1_BITMAP_INTERPOLATION_MODE interp = (!interactive && scale >= 3.0f)
            ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        g_previewD2dTarget->DrawBitmap(bitmap, &aligned, opacity, interp);
    }
}

bool PaintImagePreviewCanvasD2D(HWND hwnd) {
    if (!EnsurePreviewD2DTarget(hwnd) || !g_previewD2dTarget) return false;
    const bool hasExact = EnsurePreviewExactBitmap();
    bool useFast = (g_previewFastInteraction || g_previewGpuLive) &&
                   EnsurePreviewBackdropBitmap() &&
                   EnsurePreviewSourceBitmap();
    const bool useTextMove = g_textMoveProxyLive && PsdCanMutate() && g_doc &&
        g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
        TextMoveProxyPresentationEligible(*g_doc, static_cast<size_t>(g_selectedLayer)) &&
        TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) && g_doc->documentWidth() &&
        g_doc->documentHeight() && EnsureTextMoveProxyBitmaps();
    if (!hasExact && !useFast && !useTextMove) return false;

    const RECT dr = ImagePreviewDrawRect(hwnd);
    g_previewD2dTarget->BeginDraw();
    g_previewD2dTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    g_previewD2dTarget->Clear(D2D1::ColorF(0.84f, 0.84f, 0.84f));

    if (useTextMove) {
        const auto& proxy = *g_textMoveProxy;
        const auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
        const float sx = static_cast<float>(dr.right-dr.left) / g_doc->documentWidth();
        const float sy = static_cast<float>(dr.bottom-dr.top) / g_doc->documentHeight();
        DrawPreviewBitmapD2D(g_textMoveBackgroundBitmap.Get(), PreviewRectF(dr), 1.0f, true);
        g_previewD2dTarget->PushAxisAlignedClip(PreviewRectF(dr), D2D1_ANTIALIAS_MODE_ALIASED);
        DrawPreviewBitmapD2D(g_textMoveGlyphBitmap.Get(), D2D1::RectF(
            dr.left + (proxy.left + layer.translationX)*sx,
            dr.top + (proxy.top + layer.translationY)*sy,
            dr.left + (proxy.right + layer.translationX)*sx,
            dr.top + (proxy.bottom + layer.translationY)*sy), 1.0f, true);
        g_previewD2dTarget->PopAxisAlignedClip();
    } else if (useFast) {
        DrawPreviewBitmapD2D(g_previewD2dBackdropBitmap.Get(), PreviewRectF(dr), 1.0f, true);

        for (size_t index : g_previewFastSuppressedLayers) {
            if (!g_doc || index >= g_doc->imageLayerCount()) continue;
            const auto& ii = g_doc->imageInfo(index);
            const auto source = ii.sourceImage ? ii.sourceImage : ii.interactionSourcePreview;
            if (!ii.visible || !source) continue;
            const auto clip = FastReplacementClipRect(ii, dr);
            const auto dest = FastReplacementDestRect(ii, *source, dr);
            ID2D1Bitmap* drawBitmap = (static_cast<int>(index) == g_selectedImageLayer)
                ? g_previewD2dSourceBitmap.Get() : nullptr;
            Microsoft::WRL::ComPtr<ID2D1Bitmap> childBitmap;
            if (!drawBitmap && source->width > 0 && source->height > 0 &&
                source->rgba.size() == static_cast<size_t>(source->width) * source->height * 4u) {
                std::vector<uint8_t> premul(source->rgba.size());
                for (size_t p = 0; p < source->rgba.size(); p += 4) {
                    const uint32_t a = source->rgba[p + 3];
                    premul[p + 0] = static_cast<uint8_t>((source->rgba[p + 2] * a + 127u) / 255u);
                    premul[p + 1] = static_cast<uint8_t>((source->rgba[p + 1] * a + 127u) / 255u);
                    premul[p + 2] = static_cast<uint8_t>((source->rgba[p + 0] * a + 127u) / 255u);
                    premul[p + 3] = static_cast<uint8_t>(a);
                }
                const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(g_previewD2dTarget->CreateBitmap(
                        D2D1::SizeU(source->width, source->height), premul.data(),
                        source->width * 4u, props, childBitmap.GetAddressOf()))) {
                    drawBitmap = childBitmap.Get();
                }
            }
            if (!drawBitmap) continue;
            g_previewD2dTarget->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
            const double totalRot = ii.imageRotation + ii.currentContainer.rotation;
            const bool hasRot = std::fabs(totalRot) > 1e-4;
            if (hasRot) {
                const D2D1_POINT_2F center = D2D1::Point2F(
                    (dest.left + dest.right) * 0.5f, (dest.top + dest.bottom) * 0.5f);
                g_previewD2dTarget->SetTransform(D2D1::Matrix3x2F::Rotation(static_cast<FLOAT>(totalRot), center));
            }
            DrawPreviewBitmapD2D(
                drawBitmap, dest,
                static_cast<FLOAT>(ii.opacity) / 255.0f, true);
            if (hasRot) g_previewD2dTarget->SetTransform(D2D1::Matrix3x2F::Identity());
            g_previewD2dTarget->PopAxisAlignedClip();
        }
    } else if (hasExact) {
        DrawPreviewBitmapD2D(
            g_previewD2dExactBitmap.Get(), PreviewRectF(dr), 1.0f,
            g_previewFastInteraction || g_previewGpuLive);
    }

    if (g_doc && g_selectedImageLayer >= 0 && g_previewD2dOutlineBrush &&
        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
        const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
        const auto outline = FastReplacementClipRect(ii, dr);
        g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(1.0f, 186.0f / 255.0f, 0.0f));
        g_previewD2dTarget->DrawRectangle(outline, g_previewD2dOutlineBrush.Get(), 2.0f);
    }
    if (g_doc && g_selectedLayer >= 0 && g_previewD2dOutlineBrush &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
        if (layer.originalBounds && g_doc->documentWidth() && g_doc->documentHeight()) {
            const auto& b = *layer.originalBounds;
            const float sx = static_cast<float>(dr.right-dr.left)/g_doc->documentWidth();
            const float sy = static_cast<float>(dr.bottom-dr.top)/g_doc->documentHeight();
            g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(1.0f, 186.0f/255.0f, 0.0f));
            g_previewD2dTarget->DrawRectangle(D2D1::RectF(
                dr.left+(b[1]+layer.translationX)*sx, dr.top+(b[0]+layer.translationY)*sy,
                dr.left+(b[3]+layer.translationX)*sx, dr.top+(b[2]+layer.translationY)*sy),
                g_previewD2dOutlineBrush.Get(), 2.0f);
        }
    }
    if (g_doc && g_selectedLayer >= 0 && g_previewD2dOutlineBrush &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
        CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) {
        const auto original = CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer));
        if (original && g_doc->documentWidth() && g_doc->documentHeight()) {
            const float sx = static_cast<float>(dr.right - dr.left) / g_doc->documentWidth();
            const float sy = static_cast<float>(dr.bottom - dr.top) / g_doc->documentHeight();
            const D2D1_RECT_F warning = D2D1::RectF(
                dr.left + original->left * sx, dr.top + original->top * sy,
                dr.left + original->right * sx, dr.top + original->bottom * sy);
            g_previewD2dOutlineBrush->SetColor(D2D1::ColorF(0.92f, 0.18f, 0.16f));
            g_previewD2dTarget->DrawRectangle(warning, g_previewD2dOutlineBrush.Get(), 2.0f);
        }
    }

    if (!g_exitAnimationActive) DrawPsdWorkspaceChromeD2D(hwnd);

    const HRESULT hr = g_previewD2dTarget->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleasePreviewD2DTarget();
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }
    return SUCCEEDED(hr);
}

void PaintImagePreviewCanvasGdi(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    HBRUSH bg = CreateSolidBrush(qiewer::editorshell::kCanvasColor);
    FillRect(hdc, &rc, bg);
    DeleteObject(bg);

    if (!g_imagePreviewBgra.empty() && g_imageCompositedPreview.width && g_imageCompositedPreview.height) {
        const RECT dr = ImagePreviewDrawRect(hwnd);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(g_imageCompositedPreview.width);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(g_imageCompositedPreview.height);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(hdc, HALFTONE);
        StretchDIBits(hdc, dr.left, dr.top, dr.right - dr.left, dr.bottom - dr.top,
                      0, 0, g_imageCompositedPreview.width, g_imageCompositedPreview.height,
                      g_imagePreviewBgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);

        if (g_doc && g_selectedImageLayer >= 0 &&
            static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
            const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
            const double sx = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
            const double sy = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
            RECT lr{
                dr.left + static_cast<LONG>(std::lround(ii.left * sx)),
                dr.top + static_cast<LONG>(std::lround(ii.top * sy)),
                dr.left + static_cast<LONG>(std::lround(ii.right * sx)),
                dr.top + static_cast<LONG>(std::lround(ii.bottom * sy))
            };
            HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 186, 0));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
            Rectangle(hdc, lr.left, lr.top, lr.right, lr.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }
        if (g_doc && g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
            const auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
            if (layer.originalBounds && g_doc->documentWidth() && g_doc->documentHeight()) {
                const auto& b = *layer.originalBounds;
                const double sx = static_cast<double>(dr.right-dr.left)/g_doc->documentWidth();
                const double sy = static_cast<double>(dr.bottom-dr.top)/g_doc->documentHeight();
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(255,186,0));
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(hdc, dr.left+static_cast<LONG>(std::lround((b[1]+layer.translationX)*sx)),
                    dr.top+static_cast<LONG>(std::lround((b[0]+layer.translationY)*sy)),
                    dr.left+static_cast<LONG>(std::lround((b[3]+layer.translationX)*sx)),
                    dr.top+static_cast<LONG>(std::lround((b[2]+layer.translationY)*sy)));
                SelectObject(hdc, oldBrush); SelectObject(hdc, oldPen); DeleteObject(pen);
            }
        }
        if (g_doc && g_selectedLayer >= 0 &&
            static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
            CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) {
            const auto original = CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer));
            if (original && g_doc->documentWidth() && g_doc->documentHeight()) {
                const double sx = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
                const double sy = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
                RECT tr{
                    dr.left + static_cast<LONG>(std::lround(original->left * sx)),
                    dr.top + static_cast<LONG>(std::lround(original->top * sy)),
                    dr.left + static_cast<LONG>(std::lround(original->right * sx)),
                    dr.top + static_cast<LONG>(std::lround(original->bottom * sy))
                };
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(235, 46, 41));
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(hdc, tr.left, tr.top, tr.right, tr.bottom);
                SelectObject(hdc, oldBrush);
                SelectObject(hdc, oldPen);
                DeleteObject(pen);
            }
        }
    } else if (!g_hostEntryPreviewBgra.empty() && g_hostEntryPreviewWidth && g_hostEntryPreviewHeight) {
        const RECT dr = ImagePreviewDrawRect(hwnd);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = static_cast<LONG>(g_hostEntryPreviewWidth);
        bmi.bmiHeader.biHeight = -static_cast<LONG>(g_hostEntryPreviewHeight);
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(hdc, HALFTONE);
        StretchDIBits(hdc, dr.left, dr.top, dr.right - dr.left, dr.bottom - dr.top,
                      0, 0, g_hostEntryPreviewWidth, g_hostEntryPreviewHeight,
                      g_hostEntryPreviewBgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
    } else {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(220, 220, 220));
        std::wstring msg;
        if (g_psdOpenBusy) {
            msg = L"正在解析 PSD / PSB…";
        } else if (PsdPreviewPending()) {
            msg = L"正在生成 PSD 编辑预览…";
        } else {
            msg = L"当前 PSD 无法生成预览";
            if (!g_imagePreviewSourceNote.empty()) msg += L"： " + g_imagePreviewSourceNote;
        }
        RECT messageRect = g_canvasRect;
        if (messageRect.right <= messageRect.left || messageRect.bottom <= messageRect.top)
            messageRect = rc;
        DrawTextW(hdc, msg.c_str(), -1, &messageRect,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (!g_exitAnimationActive) DrawPsdWorkspaceChromeGdi(hwnd, hdc);
    EndPaint(hwnd, &ps);
}

void PaintImagePreviewCanvas(HWND hwnd) {
    if (PaintImagePreviewCanvasD2D(hwnd)) {
        ValidateRect(hwnd, nullptr);
        return;
    }
    PaintImagePreviewCanvasGdi(hwnd);
}

void StopImageDragFrameTimer(HWND hwnd) {
    if (g_previewDragFrameTimerArmed) {
        KillTimer(hwnd, IDT_IMAGE_DRAG_FRAME);
        g_previewDragFrameTimerArmed = false;
    }
}

void ApplyPendingImageDragFrame(HWND hwnd) {
    if (g_previewDragFramePending && g_previewDragging && g_doc && g_selectedLayer >= 0 &&
        g_imageInteractionBaseline && g_imageInteractionLayer == TextInteractionIdentity(g_selectedLayer)) {
        g_previewDragFramePending = false;
        const RECT dr = ImagePreviewDrawRect(hwnd);
        const double sx = static_cast<double>(dr.right-dr.left) / g_doc->documentWidth();
        const double sy = static_cast<double>(dr.bottom-dr.top) / g_doc->documentHeight();
        if (sx > 0 && sy > 0) {
            const size_t i = static_cast<size_t>(g_selectedLayer);
            const auto& before = g_imageInteractionBaseline->info(i);
            auto& cur = g_doc->info(i);
            const double totalDx = static_cast<double>(g_previewDragLatest.x - g_previewDragLast.x) / sx;
            const double totalDy = static_cast<double>(g_previewDragLatest.y - g_previewDragLast.y) / sy;
            SetTextMoveDraft(cur, before.translationX + totalDx, before.translationY + totalDy);
            if (cur.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked) {
                TranslateAttachedChildrenFromBaseline(
                    *g_doc, *g_imageInteractionBaseline, cur.stackIndex, totalDx, totalDy);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return;
    }
    if (!g_previewDragFramePending || !g_previewDragging || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) {
        g_previewDragFramePending = false;
        return;
    }
    const POINT now = g_previewDragLatest;
    g_previewDragFramePending = false;
    const RECT dr = ImagePreviewDrawRect(hwnd);
    const double displayScaleX = static_cast<double>(dr.right - dr.left) / g_doc->documentWidth();
    const double displayScaleY = static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight();
    if (displayScaleX <= 0.0 || displayScaleY <= 0.0) return;

    const int dx = now.x - g_previewDragLast.x;
    const int dy = now.y - g_previewDragLast.y;
    if (dx == 0 && dy == 0) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const LayerContainerState prevContainer = ii.currentContainer;
    const double docDx = dx / displayScaleX;
    const double docDy = dy / displayScaleY;
    if (g_workspaceTool == PsdWorkspaceTool::SelectMove) {
        ii.currentContainer.x += docDx;
        ii.currentContainer.y += docDy;
        SyncImageBoundsFromContainer(ii);
        if (ii.containerMode != ContainerMode::Removed) {
            ii.containerMode = ContainerMode::Adjusted;
        }
        ii.pendingRaster.reset();
        ii.dirty = true;
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked &&
            g_imageInteractionBaseline) {
            const auto& baselineBase = g_imageInteractionBaseline->imageInfo(
                static_cast<size_t>(g_selectedImageLayer));
            TranslateAttachedChildrenFromBaseline(*g_doc, *g_imageInteractionBaseline,
                ii.stackIndex,
                ii.currentContainer.x - baselineBase.currentContainer.x,
                ii.currentContainer.y - baselineBase.currentContainer.y);
        }
    } else {
        if (ii.containerMode == ContainerMode::Removed) {
            MoveRemovedImageContainer(ii, docDx, docDy);
            if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
        } else {
            ii.offsetX += docDx;
            ii.offsetY += docDy;
        }
        ii.pendingRaster.reset();
        ii.dirty = true;
        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
            PropagateSharedSmartObjectTransformFast(static_cast<size_t>(g_selectedImageLayer));
        }
    }
    UpdateFastImageOverlayOcclusionState();
    g_previewDragLast = now;
    UpdateImageTransformTextOnly();
    // Pause the overlay before it can paint over an upper layer; retain the
    // last accepted composite and resume only after the target leaves the bound.
    InvalidateRect(hwnd, nullptr, FALSE);
}

void FinishPsdImageInteraction() {
    const bool wasDragging = g_previewDragging;
    if (wasDragging && g_imagePreview) {
        ApplyPendingImageDragFrame(g_imagePreview);
        StopImageDragFrameTimer(g_imagePreview);
        g_previewDragging = false;
    }
    if (g_previewScaleFramePending) {
        StopImageScaleFrameTimer();
        ApplyPendingImageScaleFrame(true);
    }
    if (g_previewFastInteraction || g_imageInteractionBaseline)
        EndFastImageInteraction(g_previewFastInteraction);
    if (wasDragging && g_imagePreview && GetCapture() == g_imagePreview)
        ReleaseCapture();
    g_previewDragFramePending = false;
    g_previewScaleFramePending = false;
    CommitImageInteractionUiFeedback();
}

void CancelPsdImageInteraction() {
    const bool hadTransaction = static_cast<bool>(g_imageInteractionBaseline);
    const bool groupMove = g_imageInteractionLayer == GroupInteractionIdentity;
    const bool wasDragging = g_previewDragging;
    g_previewDragging = false;
    if (g_imagePreview) StopImageDragFrameTimer(g_imagePreview);
    StopImageScaleFrameTimer();
    g_previewDragFramePending = false;
    g_previewScaleFramePending = false;
    KillImagePreviewSettleTimer(g_hwnd);
    g_previewFastInteraction = false;
    g_previewGpuLive = false;
    if (hadTransaction) {
        g_doc = std::move(g_imageInteractionBaseline);
        g_imageInteractionLayer = -1;
        InvalidateFastInteractionBackdrop();
        if (groupMove) RefreshUnifiedLayerRowsPreserveSelection();
        if (!g_closing && g_psdReadiness != PsdWorkspaceReadiness::Closing)
            RebuildImagePreviewCache();
    }
    if (wasDragging && g_imagePreview && GetCapture() == g_imagePreview)
        ReleaseCapture();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    if (!g_closing && g_psdReadiness != PsdWorkspaceReadiness::Closing)
        CommitImageInteractionUiFeedback();
}

LRESULT CALLBACK ImagePreviewSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (g_closing && msg != WM_PAINT && msg != WM_TIMER && msg != WM_ERASEBKGND &&
        msg != WM_NCDESTROY) {
        return 0;
    }
    switch (msg) {
        case WM_PAINT:
            PaintImagePreviewCanvas(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN: {
            const POINT chromePoint{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)};
            if (PtInRect(&g_inspectorSplit.header,chromePoint)) {
                g_historyCollapsed=!g_historyCollapsed; Layout(GetParent(hwnd)); InvalidateRect(hwnd,&g_rightPanelRect,FALSE); return 0;
            }
            if (PtInRect(&g_inspectorSplit.divider,chromePoint)) {
                g_historyCollapsed=false; g_historyDividerDragging=true; SetCapture(hwnd); SetCursor(LoadCursorW(nullptr,IDC_SIZENS)); return 0;
            }
            if (!PsdCanBrowse() || !g_doc) return 0;
            const POINT pt = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
                !PtInRect(&g_canvasRect, pt)) return 0;
            const RECT dr = ImagePreviewDrawRect(hwnd);
            const double displayScaleX = (dr.right > dr.left && g_doc->documentWidth() > 0)
                ? static_cast<double>(dr.right - dr.left) / g_doc->documentWidth() : 0.0;
            const double displayScaleY = (dr.bottom > dr.top && g_doc->documentHeight() > 0)
                ? static_cast<double>(dr.bottom - dr.top) / g_doc->documentHeight() : 0.0;
            const double canvasX = displayScaleX > 0.0 ? (pt.x - dr.left) / displayScaleX : 0.0;
            const double canvasY = displayScaleY > 0.0 ? (pt.y - dr.top) / displayScaleY : 0.0;

            if (g_workspaceTool == PsdWorkspaceTool::SelectMove) {
                if (!PtInRect(&dr, pt)) return 0;
                const auto hit = HitTestWorkspaceLayer(canvasX, canvasY);
                if (!hit || g_textEditPending) return 0;
                SelectUnifiedLayerByRef(*hit);
                if (hit->kind == UnifiedLayerKind::Text) {
                    SetFocus(hwnd);
                    if (BeginPsdTextMoveTransaction()) {
                        g_previewDragging = true;
                        g_previewDragLast = g_previewDragLatest = pt;
                        g_previewDragFramePending = false;
                        StopImageDragFrameTimer(hwnd);
                        SetCapture(hwnd);
                        if (GetCapture() != hwnd) CancelPsdImageInteraction();
                    }
                    return 0;
                }
                if (hit->kind == UnifiedLayerKind::Image && PsdCanMutate() && g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount() &&
                    g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) {
                    BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline) return 0;
                    g_previewDragging = true;
                    g_previewDragLast = pt;
                    g_previewDragLatest = pt;
                    g_previewDragFramePending = false;
                    StopImageDragFrameTimer(hwnd);
                    SetCapture(hwnd);
                    if (GetCapture() != hwnd) { CancelPsdImageInteraction(); return 0; }
                    SetFocus(hwnd);
                }
            } else if (g_workspaceTool == PsdWorkspaceTool::Transform || g_workspaceTool == PsdWorkspaceTool::ImageReplace) {
                if (PsdCanMutate() && g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const bool canDrag = (ii.containerMode == ContainerMode::Removed)
                        ? g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer)).supported
                        : g_doc->imageContentTransformCapability(static_cast<size_t>(g_selectedImageLayer)).supported;
                    if (canDrag) {
                        BeginFastImageInteraction();
                        if (!g_imageInteractionBaseline) return 0;
                        g_previewDragging = true;
                        g_previewDragLast = pt;
                        g_previewDragLatest = pt;
                        g_previewDragFramePending = false;
                        StopImageDragFrameTimer(hwnd);
                        SetCapture(hwnd);
                        if (GetCapture() != hwnd) { CancelPsdImageInteraction(); return 0; }
                        SetFocus(hwnd);
                    }
                }
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (g_historyDividerDragging) {
                g_historyDividerDragging = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return 0;
            }
            if (g_previewDragging) {
                // The release can arrive before a final WM_MOUSEMOVE/frame tick.
                // Both image and text transactions must include its position.
                g_previewDragLatest = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                g_previewDragFramePending = true;
            }
            FinishPsdImageInteraction();
            return 0;
        case WM_CAPTURECHANGED:
            if (g_historyDividerDragging) {
                g_historyDividerDragging = false;
                return 0;
            }
            // Capture loss is an interrupted draft, not a release. Restore the
            // baseline without adding a history node.
            CancelPsdImageInteraction();
            return 0;
        case WM_CANCELMODE:
            if (g_historyDividerDragging && GetCapture() == hwnd) ReleaseCapture();
            g_historyDividerDragging = false;
            CancelPsdImageInteraction();
            return 0;
        case WM_MOUSEMOVE:
            if (g_historyDividerDragging) {
                g_historyHeight=std::max(0,MulDiv(g_rightPanelRect.bottom-GET_Y_LPARAM(lParam),96,static_cast<int>(PsdWorkspaceDpi(hwnd)))-qiewer::editorshell::kHistoryHeaderHeight-qiewer::editorshell::kHistoryDividerHeight);
                Layout(GetParent(hwnd));InvalidateRect(hwnd,&g_rightPanelRect,FALSE);return 0;
            }
            if (g_previewDragging && g_doc && (g_selectedImageLayer >= 0 ||
                (g_selectedLayer >= 0 && g_imageInteractionLayer == TextInteractionIdentity(g_selectedLayer)))) {
                // Pointer messages can arrive much faster than D2D can present.
                // Keep only the newest point and apply the transform on an 8ms
                // frame cadence; mouse-up flushes the last point exactly.
                g_previewDragLatest = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                g_previewDragFramePending = true;
                if (!g_previewDragFrameTimerArmed) {
                    g_previewDragFrameTimerArmed =
                        SetTimer(hwnd, IDT_IMAGE_DRAG_FRAME, IMAGE_DRAG_FRAME_MS, nullptr) != 0;
                    if (!g_previewDragFrameTimerArmed) ApplyPendingImageDragFrame(hwnd);
                }
            }
            return 0;
        case WM_TIMER:
            if (g_closing && wParam != IDT_EDITOR_EXIT_ANIMATION) return 0;
            if (wParam == IDT_EDITOR_EXIT_ANIMATION) {
                if (!g_exitAnimationActive) {
                    KillTimer(hwnd, IDT_EDITOR_EXIT_ANIMATION);
                    return 0;
                }
                if (qiewer::editorshell::MonotonicMillisecondsNow() - g_exitAnimationStartedAt >=
                    qiewer::editorshell::kEntryAnimationDurationMs) {
                    KillTimer(hwnd, IDT_EDITOR_EXIT_ANIMATION);
                    g_exitAnimationActive = false;
                    if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
                    return 0;
                }
                InvalidateRect(hwnd, &g_canvasRect, FALSE);
                return 0;
            }
            if (wParam==IDT_EDITOR_ENTRY_ANIMATION) {
                if (qiewer::editorshell::MonotonicMillisecondsNow()-g_entryAnimationStartedAt>=qiewer::editorshell::kEntryAnimationDurationMs) KillTimer(hwnd,IDT_EDITOR_ENTRY_ANIMATION);
                InvalidateRect(hwnd,&g_canvasRect,FALSE);return 0;
            }
            if (wParam == IDT_IMAGE_DRAG_FRAME) {
                // One-shot pacing: consume the newest point, then let the next
                // pointer message arm another frame only when there is new work.
                StopImageDragFrameTimer(hwnd);
                ApplyPendingImageDragFrame(hwnd);
                return 0;
            }
            break;
        case WM_MOUSEWHEEL: {
            if (ScrollPropertyWheel(wParam, lParam)) return 0;
            POINT wheelPoint{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &wheelPoint);
            if (PtInRect(&g_inspectorSplit.history,wheelPoint)) {
                const int maximum=std::max(0,PsdUiPx(hwnd,static_cast<int>(g_undoHistory.size()+g_redoHistory.size()+1)*30+8)-static_cast<int>(g_inspectorSplit.history.bottom-g_inspectorSplit.history.top));
                g_historyScroll=std::clamp(g_historyScroll-(GET_WHEEL_DELTA_WPARAM(wParam)>0?PsdUiPx(hwnd,60):-PsdUiPx(hwnd,60)),0,maximum);
                InvalidateRect(hwnd,&g_rightPanelRect,FALSE);return 0;
            }
            // v2.1 canvas contract: every wheel over the canvas is viewport zoom
            // only. It never edits layer geometry, history, dirty or revision.
            ZoomPsdCanvasByWheel(hwnd, wParam, lParam);
            return 0;
        }
        case WM_LBUTTONDBLCLK:
            if (!PsdCanMutate() || !g_doc) return 0;
            if (g_canvasRect.right > g_canvasRect.left && g_canvasRect.bottom > g_canvasRect.top &&
                !PtInRect(&g_canvasRect, POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) return 0;
            ResetCurrentImageTransform();
            return 0;
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_ESCAPE ||
                (ctrl && (wParam == 'Z' || wParam == 'Y' || wParam == 'S'))) {
                // Preview owns focus while manipulating a replacement image. Route
                // workspace-level commands back to the editor instead of silently
                // swallowing Esc/Undo/Redo/Save in this child HWND.
                if (g_hwnd) SendMessageW(g_hwnd, WM_KEYDOWN, wParam,
                    static_cast<LPARAM>((shift ? 1u : 0u) << 29));
                return 0;
            }
            if (!ctrl && g_workspaceTool == PsdWorkspaceTool::SelectMove &&
                (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN)) {
                const auto groupSelection = CurrentUnifiedSelectionRef();
                if (groupSelection && groupSelection->group) {
                    if (g_previewDragging) return 0;
                    if (!BeginPsdGroupMoveTransaction(*groupSelection)) return 0;
                    const int step = shift ? 10 : 1;
                    const double dx = wParam == VK_RIGHT ? step : (wParam == VK_LEFT ? -step : 0);
                    const double dy = wParam == VK_DOWN ? step : (wParam == VK_UP ? -step : 0);
                    ShiftGroupDescendants(*groupSelection, dx, dy);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    ScheduleFastImagePreviewSettle();
                    return 0;
                }
            }
            if (!ctrl && g_workspaceTool == PsdWorkspaceTool::SelectMove && g_selectedLayer >= 0 &&
                (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN)) {
                if (g_previewDragging) return 0;
                if (!BeginPsdTextMoveTransaction()) return 0;
                auto& layer = g_doc->info(static_cast<size_t>(g_selectedLayer));
                const int step = shift ? 10 : 1;
                const int32_t dtx = (wParam == VK_RIGHT ? step : wParam == VK_LEFT ? -step : 0);
                const int32_t dty = (wParam == VK_DOWN ? step : wParam == VK_UP ? -step : 0);
                SetTextMoveDraft(layer, layer.translationX + dtx, layer.translationY + dty);
                if (layer.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
                    TranslateAttachedChildren(*g_doc, layer.stackIndex, dtx, dty);
                InvalidateRect(hwnd, nullptr, FALSE);
                ScheduleFastImagePreviewSettle();
                return 0;
            }
            if (PsdCanMutate() && g_doc && g_selectedImageLayer >= 0 &&
                static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                const size_t imageIndex = static_cast<size_t>(g_selectedImageLayer);
                const double step = shift ? 10.0 : 1.0;
                const bool isArrow = wParam == VK_LEFT || wParam == VK_RIGHT ||
                    wParam == VK_UP || wParam == VK_DOWN;
                if (!isArrow) break;

                double dx = 0.0;
                double dy = 0.0;
                switch (wParam) {
                    case VK_LEFT: dx = -step; break;
                    case VK_RIGHT: dx = step; break;
                    case VK_UP: dy = -step; break;
                    case VK_DOWN: dy = step; break;
                    default: break;
                }

                if (g_workspaceTool == PsdWorkspaceTool::SelectMove) {
                    if (!g_doc->imageContainerTransformCapability(imageIndex)) return 0;
                    const bool fast = BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer)
                        return 0;
                    auto& ii = g_doc->imageInfo(imageIndex);
                    const LayerContainerState prevContainer = ii.currentContainer;
                    ii.currentContainer.x += dx;
                    ii.currentContainer.y += dy;
                    SyncImageBoundsFromContainer(ii);
                    if (ii.containerMode != ContainerMode::Removed)
                        ii.containerMode = ContainerMode::Adjusted;
                    ii.pendingRaster.reset();
                    ii.dirty = true;
                    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
                    UpdateFastImageOverlayOcclusionState();
                    UpdateImageTransformUi();
                    LoadContainerControls();
                    if (fast) {
                        InvalidateRect(hwnd, nullptr, FALSE);
                    } else {
                        RebuildImagePreviewCache();
                    }
                    ScheduleFastImagePreviewSettle();
                    return 0;
                }

                const bool imageOwnsContainer =
                    g_doc->imageInfo(imageIndex).containerMode == ContainerMode::Removed;
                const bool canTransform = imageOwnsContainer
                    ? g_doc->imageContainerTransformCapability(imageIndex).supported
                    : g_doc->imageContentTransformCapability(imageIndex).supported;
                if (!canTransform) return 0;

                const bool fast = BeginFastImageInteraction();
                if (!g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer)
                    return 0;
                auto& ii = g_doc->imageInfo(imageIndex);
                const LayerContainerState prevContainer = ii.currentContainer;
                if (imageOwnsContainer) {
                    MoveRemovedImageContainer(ii, dx, dy);
                    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
                } else {
                    ii.offsetX += dx;
                    ii.offsetY += dy;
                }
                ii.pendingRaster.reset();
                ii.dirty = true;
                if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
                    PropagateSharedSmartObjectTransformFast(imageIndex);
                }
                UpdateFastImageOverlayOcclusionState();
                UpdateImageTransformUi();
                if (fast) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    RebuildImagePreviewCache();
                }
                ScheduleFastImagePreviewSettle();
                return 0;
            }
            break;
        }
    }
    if (msg == WM_NCDESTROY) {
        StopImageDragFrameTimer(hwnd);
        RemoveWindowSubclass(hwnd, ImagePreviewSubclassProc, 1);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK ImageScaleTrackSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    switch (msg) {
        case WM_CAPTURECHANGED:
            if (g_imageInteractionBaseline &&
                g_imageInteractionLayer == g_selectedImageLayer)
                CancelPsdImageInteraction();
            break;
        case WM_CANCELMODE:
            if (g_imageInteractionBaseline &&
                g_imageInteractionLayer == g_selectedImageLayer)
                CancelPsdImageInteraction();
            break;
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wParam == VK_ESCAPE || (ctrl &&
                (wParam == 'Z' || wParam == 'Y' || wParam == 'S'))) {
                if (g_hwnd) SendMessageW(g_hwnd, WM_KEYDOWN, wParam, lParam);
                return 0;
            }
            break;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, ImageScaleTrackSubclassProc, subclassId);
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool ConfirmPsdOutputTarget(const std::filesystem::path& target,
    fasticc::FileIdentityRecord& expected) {
    expected = fasticc::QueryFileIdentity(target.wstring(), false);
    const DWORD attributes = GetFileAttributesW(target.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            expected = {};
            return true;
        }
        PsdSaveMessageBox(g_hwnd, L"无法确认导出目标状态。", L"PSD 编辑", MB_OK | MB_ICONERROR);
        return false;
    }
    if (!expected.valid || !expected.hasStableFileId) {
        PsdSaveMessageBox(g_hwnd, L"无法确认覆盖目标身份。", L"PSD 编辑", MB_OK | MB_ICONERROR);
        return false;
    }
    const auto currentSource = fasticc::QueryFileIdentity(g_openPath, false);
    if (currentSource.valid && currentSource.hasStableFileId &&
        currentSource.volumeSerialNumber == expected.volumeSerialNumber && currentSource.fileIndex == expected.fileIndex) {
        PsdSaveMessageBox(g_hwnd, L"导出或另存副本不能覆盖源文件及其物理别名，请使用保存原文档。", L"PSD 编辑", MB_OK | MB_ICONWARNING);
        return false;
    }
    const auto message = L"确定覆盖以下最终目标吗？\n\n" + target.wstring();
    return PsdSaveMessageBox(g_hwnd, message.c_str(), L"确认覆盖", MB_YESNO | MB_ICONWARNING) == IDYES;
}

void ExportImageModulePreview() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    StoreCurrentLayerEdits();
    StoreCurrentImageEdits();
    bool any = false;
    bool complex = false;
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (li.dirty) {
            any = true;
            break;
        }
    }
    for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
        const auto& ii = g_doc->imageInfo(i);
        if (!ii.dirty) continue;
        any = true;
        if (ii.hasLayerEffects || ii.hasPixelMask || ii.hasVectorMask || ii.blendMode != "norm" ||
            ii.opacity != 255 || ii.clipping != 0) complex = true;
    }
    if (!any) {
        PsdSaveMessageBox(g_hwnd, L"当前没有文字修改或图像替换需要渲染导出。", L"渲染导出", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (complex) {
        const int result = PsdSaveMessageBox(g_hwnd,
            L"当前修改图层包含 Photoshop 图层效果/蒙版/混合属性。\n\n"
            L"导出功能会输出“当前预览渲染”，不会复刻 Photoshop 的完整 FX renderer。\n"
            L"PSD 另存本身仍会保留这些图层数据。\n\n继续导出预览图吗？",
            L"预览渲染说明", MB_YESNO | MB_ICONWARNING);
        if (result != IDYES) return;
    }

    std::string note;
    auto full = NativeImagePreviewBase(note);
    if (!full) {
        PsdSaveMessageBox(g_hwnd,
            (L"无法生成包含当前文字修改的 PSD 复合预览：\n" + Utf8ToWide(note)).c_str(),
            L"渲染导出", MB_OK | MB_ICONERROR);
        return;
    }
    if (!CompositeImageEditsInto(*full)) {
        PsdSaveMessageBox(g_hwnd,
            (L"无法安全合成导出画面：\n" + g_imageStackApproxNote).c_str(),
            L"渲染导出", MB_OK | MB_ICONERROR);
        return;
    }

    std::filesystem::path src(g_openPath);
    std::filesystem::path exportPath;
    unsigned int exportFilterIndex = 0u;
    const bool controlledExport = ReadControlledRenderExportTarget(
        exportPath, exportFilterIndex);
    if (controlledExport) {
        // The controlled sequence supplies a project-local destination while
        // still entering this production export button and publishing through
        // the same staged output path. An empty path means the controlled
        // configuration was rejected or the test intentionally cancelled.
        if (exportPath.empty()) return;
        exportPath = qiewer::psdedit::detail::NormalizePreviewExportPath(
            exportPath, exportFilterIndex);
    } else {
        std::wstring initial = (src.parent_path() / (src.stem().wstring() + L"_render.png")).wstring();
        wchar_t fileBuf[32768]{};
        wcsncpy_s(fileBuf, initial.c_str(), _TRUNCATE);
        const wchar_t* filter =
            L"PNG 图像 (*.png)\0*.png\0"
            L"JPEG 图像 (*.jpg;*.jpeg)\0*.jpg;*.jpeg\0"
            L"TIFF 图像 (*.tif;*.tiff)\0*.tif;*.tiff\0\0";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_EXPLORER;
        ofn.lpstrDefExt = L"png";
        if (!GetSaveFileNameW(&ofn)) return;
        exportFilterIndex = ofn.nFilterIndex;
        exportPath = qiewer::psdedit::detail::NormalizePreviewExportPath(
            fileBuf, exportFilterIndex);
    }
    fasticc::FileIdentityRecord targetIdentity{};
    if (!ConfirmPsdOutputTarget(exportPath, targetIdentity)) return;
    try {
        qiewer::psdedit::detail::PsdOutputStage stage(exportPath);
        if (full->alpha.size() == static_cast<size_t>(full->width) * full->height) {
            SaveRgbaImageWic(stage.Path(), full->rgb, full->alpha, full->width, full->height);
        } else {
            SaveRgbImageWic(stage.Path(), full->rgb, full->width, full->height);
        }
        const auto commit = stage.Publish(exportPath, targetIdentity.valid ? &targetIdentity : nullptr);
        if (!commit.committed) throw std::runtime_error(WideToUtf8(commit.error));
        if (controlledExport) {
            const auto rendered = LoadReplacementImageWic(exportPath);
            if (rendered.width != full->width || rendered.height != full->height ||
                rendered.rgba.empty()) {
                throw std::runtime_error("Controlled PSD render export did not reopen as a complete image.");
            }
            std::error_code sizeError;
            const auto bytes = std::filesystem::file_size(exportPath, sizeError);
            if (sizeError || bytes == 0u) {
                throw std::runtime_error("Controlled PSD render export has no published bytes.");
            }
            fasticc::AppendDiagnosticLog(
                L"PSD_CONTROLLED_RENDER_EXPORT",
                L"path=" + exportPath.wstring() + L" width=" +
                    std::to_wstring(rendered.width) + L" height=" +
                    std::to_wstring(rendered.height) + L" bytes=" +
                    std::to_wstring(bytes));
        }
        SetPsdOperationStatus(L"渲染导出完成：" + exportPath.wstring());
    } catch (const std::exception& e) {
        PsdSaveMessageBox(g_hwnd, (L"导出失败：\n" + Utf8ToWide(e.what())).c_str(),
            L"渲染导出", MB_OK | MB_ICONERROR);
    }
}

void StoreCurrentImageEdits() {
    if (!PsdCanMutate() || g_loadingUi || g_historyRestoreInProgress || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const std::wstring name = GetWindowTextString(g_imageNameEdit);
    if (name != ii.editedName) {
        ii.editedName = name;
        ii.nameChanged = ii.editedName != ii.originalName;
    }
    const int mode = static_cast<int>(SendMessageW(g_imageFitCombo, CB_GETCURSEL, 0, 0));
    if (mode >= 0 && mode <= static_cast<int>(ImageFitMode::Center)) ii.fitMode = static_cast<ImageFitMode>(mode);
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty() && ii.sourceImage) {
        PropagateSharedSmartObjectEditState(
            static_cast<size_t>(g_selectedImageLayer), false);
    }
}

std::wstring BuildImageStatus(const ImageLayerUiInfo& ii) {
    const int64_t w = static_cast<int64_t>(ii.right) - ii.left;
    const int64_t h = static_cast<int64_t>(ii.bottom) - ii.top;
    std::wstring out;
    bool canReplace = ii.replaceSupported;
    std::wstring replReason = ii.unsupportedReason;
    std::wstring contentTransformReason;
    std::wstring containerTransformReason;
    if (g_doc && g_selectedImageLayer >= 0 && static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
        const size_t index = static_cast<size_t>(g_selectedImageLayer);
        const auto replaceCapability = g_doc->imageSourceReplacementCapability(index);
        const auto contentCapability = g_doc->imageContentTransformCapability(index);
        const auto containerCapability = g_doc->imageContainerTransformCapability(index);
        canReplace = replaceCapability.supported;
        if (!replaceCapability.supported && !replaceCapability.reason.empty()) replReason = replaceCapability.reason;
        if (!contentCapability.supported) contentTransformReason = contentCapability.reason;
        if (!containerCapability.supported) containerTransformReason = containerCapability.reason;
    }
    if (ii.smartObject && ii.smartObjectEmbedded && canReplace) {
        out = L"嵌入智能对象 · 真替换源内容（保留原置入变换）";
        const size_t sharedCount = SharedEmbeddedSmartObjectInstanceCount(ii);
        if (sharedCount > 1) {
            out += L" · 共享实例 " + std::to_wstring(sharedCount);
        }
    } else if (ii.smartObjectExternal) {
        out = L"链接智能对象 · 当前只读（尚未实现重链接）";
    } else if (ii.shapeLayer) {
        out = canReplace ? L"形状层 · 可移动/缩放/替换" : L"形状层 · 只读";
    } else {
        out = canReplace ? L"普通像素层 · 可替换" : L"当前层只读 · 暂不替换";
    }
    out += L" · " + std::to_wstring(w) + L"×" + std::to_wstring(h);
    if (ii.protectionFlags & 0x80000000u) out += L" · 完全锁定";
    else {
        if (ii.protectionFlags & 0x01u) out += L" · 透明度锁定";
        if (ii.protectionFlags & 0x02u) out += L" · 复合内容锁定";
        if (ii.protectionFlags & 0x04u) out += L" · 位置锁定";
    }
    if (ii.smartObject) out += L" · 智能对象";
    if (ii.smartObjectEmbedded && ii.smartObjectSourceWidth > 0 && ii.smartObjectSourceHeight > 0) {
        out += L" · 源 " + std::to_wstring(ii.smartObjectSourceWidth) + L"×" +
               std::to_wstring(ii.smartObjectSourceHeight);
    }
    if (ii.adjustmentOrFill) out += L" · 调整/填充/形状层";
    if (ii.hasAlpha) out += L" · Alpha";
    if (ii.hasPixelMask) out += L" · 像素蒙版保留";
    if (ii.hasVectorMask) out += L" · 矢量蒙版保留";
    if (ii.hasLayerEffects) {
        out += L" · 图层效果保留";
        if (!ii.layerEffectNames.empty()) {
            out += L":";
            for (size_t i = 0; i < ii.layerEffectNames.size(); ++i) {
                if (i) out += L"/";
                out += ii.layerEffectNames[i];
            }
        }
    }
    if (ii.opacity != 255) out += L" · 不透明度 " + std::to_wstring(ii.opacity);
    if (ii.blendMode != "norm") out += L" · 混合:" + Utf8ToWide(ii.blendMode);
    if (ii.clipping != 0) {
        const std::wstring baseName = g_doc ? FindClippingBaseName(*g_doc, ii.stackIndex) : L"";
        out += baseName.empty() ? L" · 剪贴层" : (L" · 剪贴附属于：" + baseName);
    } else if (g_doc) {
        const auto attached = CollectAttachedChildrenForBase(*g_doc, ii.stackIndex);
        const size_t totalAttached = attached.imageIndices.size() + attached.textIndices.size();
        if (totalAttached > 0) out += L" · 联动 " + std::to_wstring(totalAttached) + L" 个剪贴层";
    }
    if (!canReplace && !replReason.empty()) out += L" · 替换只读：" + replReason;
    if (!contentTransformReason.empty()) out += L" · 内容变换只读：" + contentTransformReason;
    if (!containerTransformReason.empty()) out += L" · 容器变换只读：" + containerTransformReason;
    if (ii.sourceImage) {
        out += L" · ✓ 已载入替换图 " + std::to_wstring(ii.sourceWidth) + L"×" +
               std::to_wstring(ii.sourceHeight);
        out += L" · 缩放 " + std::to_wstring(static_cast<int>(std::lround(ii.userScale * 100.0))) + L"%";
        out += L" · X " + std::to_wstring(static_cast<int>(std::lround(ii.offsetX))) +
               L" / Y " + std::to_wstring(static_cast<int>(std::lround(ii.offsetY)));
    }
    return out;
}

void LoadImageLayerIntoUi(int idx) {
    if (!g_doc || idx < 0 || static_cast<size_t>(idx) >= g_doc->imageLayerCount()) return;
    if (g_previewFastInteraction) EndFastImageInteraction(true);
    InvalidateFastInteractionBackdrop();
    g_loadingUi = true;
    g_selectedImageLayer = idx;
    g_selectedLayer = -1;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(idx));
    SetWindowTextW(g_imageNameEdit, ii.editedName.c_str());
    SetWindowTextW(g_imagePathEdit, ii.replacementPath.c_str());
    SendMessageW(g_imageFitCombo, CB_SETCURSEL, static_cast<WPARAM>(ii.fitMode), 0);
    std::wstring status = BuildImageStatus(ii);
    {
        UnifiedLayerRef capabilityRef;
        capabilityRef.kind = UnifiedLayerKind::Image;
        capabilityRef.sourceIndex = static_cast<size_t>(idx);
        capabilityRef.stackIndex = ii.stackIndex;
        const auto projected = DescribePsdLayerCapabilities(*g_doc, capabilityRef);
        status += std::wstring(L" · 能力：预览") + (projected.canPreview ? L"✓" : L"—") +
            L" / 提交" + (projected.canCommitEdit ? L"✓" : L"—") +
            L" / 保存" + (projected.canSavePSD ? L"✓" : L"—") +
            L" / 导出" + (projected.canExportFlattened ? L"✓" : L"—");
        if (!projected.reason.empty() && !projected.canCommitEdit) status += L"（" + projected.reason + L"）";
    }
    SetPsdDynamicLabelText(g_imageStatus, status);
    const BOOL canEdit = PsdCanMutate() ? TRUE : FALSE;
    const auto replCap = g_doc->imageSourceReplacementCapability(static_cast<size_t>(idx));
    const auto contCap = g_doc->imageContainerTransformCapability(static_cast<size_t>(idx));
    const auto contentCap = g_doc->imageContentTransformCapability(static_cast<size_t>(idx));
    const bool interactionSourceReady = ii.sourceImage || ii.interactionSourcePreview;
    for (HWND field : {g_containerXEdit, g_containerYEdit, g_containerWEdit,
                       g_containerHEdit, g_containerRotationEdit}) {
        if (field) SendMessageW(field, EM_SETREADONLY, FALSE, 0);
    }
    EnableWindow(g_imageNameEdit, canEdit);
    EnableWindow(g_imagePathEdit, canEdit);
    EnableWindow(g_imageChooseButton, (canEdit && replCap) ? TRUE : FALSE);
    EnableWindow(g_imageFitCombo, (canEdit && replCap) ? TRUE : FALSE);
    EnableWindow(g_imageScaleTrack,
        (canEdit && interactionSourceReady &&
         (contentCap || (contCap && ii.containerMode == ContainerMode::Removed))) ? TRUE : FALSE);
    EnableWindow(g_imageResetButton, (canEdit && (replCap || ii.dirty)) ? TRUE : FALSE);
    EnableWindow(g_imageExportButton, canEdit);
    if (g_imageOffsetXEdit) EnableWindow(g_imageOffsetXEdit, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_imageOffsetYEdit) EnableWindow(g_imageOffsetYEdit, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_imageRotationEdit) EnableWindow(g_imageRotationEdit, (canEdit && interactionSourceReady && contentCap) ? TRUE : FALSE);
    if (g_containerAdjustButton) EnableWindow(g_containerAdjustButton, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerRemoveButton)
        EnableWindow(g_containerRemoveButton, (canEdit && interactionSourceReady && contCap && ii.containerMode != ContainerMode::Removed) ? TRUE : FALSE);
    if (g_containerRestoreButton)
        EnableWindow(g_containerRestoreButton, (canEdit && interactionSourceReady && ii.containerMode == ContainerMode::Removed) ? TRUE : FALSE);
    if (g_containerXEdit) EnableWindow(g_containerXEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerYEdit) EnableWindow(g_containerYEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerWEdit) EnableWindow(g_containerWEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerHEdit) EnableWindow(g_containerHEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerRotationEdit) EnableWindow(g_containerRotationEdit, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_containerLockButton) EnableWindow(g_containerLockButton, (canEdit && interactionSourceReady && contCap) ? TRUE : FALSE);
    if (g_renderToImageButton) EnableWindow(g_renderToImageButton, canEdit);
    EnableWindow(g_saveButton, canEdit);
    UpdateImageTransformUi();
    LoadContainerControls();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    g_loadingUi = false;
    const bool needsSourceProxy = !ii.interactionSourcePreview &&
        (!ii.sourceImage || !ii.originalRaster);
    if (needsSourceProxy && !ii.smartObjectExternal && (contentCap || contCap)) {
        UnifiedLayerRef sourceRef;
        sourceRef.kind = UnifiedLayerKind::Image;
        sourceRef.sourceIndex = static_cast<size_t>(idx);
        sourceRef.stackIndex = ii.stackIndex;
        RequestLayerThumbAsync(sourceRef, true);
        RequestImageInteractionSourcesForRegion(static_cast<size_t>(idx));
        SetPsdOperationStatus(L"正在后台准备当前图层及重叠图层的交互预览；准备完成后可进行变换。");
    } else if (contentCap || contCap) {
        RequestImageInteractionSourcesForRegion(static_cast<size_t>(idx));
    }
    UpdateDirtyStatus();
}


void SetDoubleControl(HWND edit, double value) {
    if (!edit) return;
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.2f", value);
    SetWindowTextW(edit, buffer);
}

bool ParseDoubleControl(HWND edit, double& value) {
    if (!edit) return false;
    const std::wstring text = GetWindowTextString(edit);
    wchar_t* end = nullptr;
    const double parsed = wcstod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(parsed)) return false;
    value = parsed;
    return true;
}

void LoadContainerControls() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const auto& c = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).currentContainer;
    g_loadingUi = true;
    SetDoubleControl(g_containerXEdit, c.x);
    SetDoubleControl(g_containerYEdit, c.y);
    SetDoubleControl(g_containerWEdit, c.width);
    SetDoubleControl(g_containerHEdit, c.height);
    SetDoubleControl(g_containerRotationEdit, c.rotation);
    g_loadingUi = false;
}

bool ApplyContainerControlsAsOperation() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    if (!g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) return false;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked && ii.clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc, ii.stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return false;
        }
    }
    double x=0, y=0, w=0, h=0, rotation=0;
    if (!ParseDoubleControl(g_containerXEdit, x) || !ParseDoubleControl(g_containerYEdit, y) ||
        !ParseDoubleControl(g_containerWEdit, w) || !ParseDoubleControl(g_containerHEdit, h) ||
        !ParseDoubleControl(g_containerRotationEdit, rotation) || w < 1.0 || h < 1.0) return false;
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline) return false;
    const LayerContainerState prevContainer = ii.currentContainer;
    if (ii.containerAspectLocked && ii.currentContainer.width > 0.0 && ii.currentContainer.height > 0.0) {
        const double aspect = ii.currentContainer.width / ii.currentContainer.height;
        const bool widthChanged = std::fabs(w - ii.currentContainer.width) > 1e-6;
        const bool heightChanged = std::fabs(h - ii.currentContainer.height) > 1e-6;
        if (widthChanged && !heightChanged) h = std::max(1.0, w / aspect);
        else if (heightChanged && !widthChanged) w = std::max(1.0, h * aspect);
        else if (widthChanged && heightChanged) h = std::max(1.0, w / aspect);
        SetDoubleControl(g_containerWEdit, w);
        SetDoubleControl(g_containerHEdit, h);
    }
    ii.currentContainer = LayerContainerState{x, y, w, h, rotation};
    if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
    SyncImageBoundsFromContainer(ii);
    ii.pendingRaster.reset();
    ii.dirty = true;
    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    CommitOperationFromBaseline(std::move(baseline), L"调整容器");
    UpdateImageTransformUi();
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    RebuildImagePreviewCache();
    RefreshUnifiedLayerRow(UnifiedLayerKind::Image, static_cast<size_t>(g_selectedImageLayer));
    UpdateDirtyStatus();
    return true;
}

void RemoveCurrentContainer() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked &&
        g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc,
                g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return;
        }
    }
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const LayerContainerState prevContainer = ii.currentContainer;
    if (ii.containerMode != ContainerMode::Removed) {
        BakeImageIntoRemovedContainer(ii);
        if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    }
    ii.dirty = true;
    CommitOperationFromBaseline(std::move(baseline), L"移除容器");
    LoadContainerControls();
    UpdateImageTransformUi();
    RebuildImagePreviewCache();
}

void RestoreCurrentContainer() {
    if (!g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked &&
        g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).clipping == 0) {
        std::wstring reason;
        if (!AttachedChildrenCanTransform(*g_doc,
                g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).stackIndex, &reason)) {
            SetPsdOperationStatus(reason);
            return;
        }
    }
    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!baseline) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const LayerContainerState prevContainer = ii.currentContainer;
    ii.currentContainer = ii.originalContainer;
    ii.containerMode = ContainerMode::Original;
    ii.removedBaseValid = false;
    ii.removedScale = 1.0;
    ii.fitMode = ImageFitMode::Contain;
    ii.userScale = 1.0;
    ii.offsetX = ii.offsetY = 0.0;
    ii.imageRotation = 0.0;
    SyncImageBoundsFromContainer(ii);
    if (ii.clipping == 0 && g_clippingMoveMode == PsdClippingMoveMode::Linked)
            RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContentTransformChanged(ii);
    CommitOperationFromBaseline(std::move(baseline), L"恢复原容器");
    LoadContainerControls();
    RebuildImagePreviewCache();
}

enum class PsdNumericField : uint8_t {
    None,
    FontSize,
    ImageOffsetX,
    ImageOffsetY,
    ImageRotation,
    ContainerX,
    ContainerY,
    ContainerW,
    ContainerH,
    ContainerRotation,
};

struct PsdNumericScrubState {
    PsdNumericField field = PsdNumericField::None;
    bool active = false;
    bool imageTransaction = false;
};
PsdNumericScrubState g_numericScrubState{};

bool IsPsdImageNumericField(PsdNumericField field) noexcept {
    return field != PsdNumericField::None && field != PsdNumericField::FontSize;
}

bool PsdNumericFieldCanInteract(PsdNumericField field) noexcept {
    if (!PsdCanMutate() || !g_doc || g_loadingUi) return false;
    if (field == PsdNumericField::FontSize) {
        return g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
            (!g_textEditPending ||
             g_pendingTextLayerIndex == static_cast<size_t>(g_selectedLayer));
    }
    if (!IsPsdImageNumericField(field) || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return false;
    const size_t index = static_cast<size_t>(g_selectedImageLayer);
    const auto& ii = g_doc->imageInfo(index);
    if (field == PsdNumericField::ContainerX || field == PsdNumericField::ContainerY ||
        field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH ||
        field == PsdNumericField::ContainerRotation) {
        return g_doc->imageContainerTransformCapability(index).supported;
    }
    const bool ownsContainer = ii.containerMode == ContainerMode::Removed;
    return ownsContainer ? g_doc->imageContainerTransformCapability(index).supported
                         : g_doc->imageContentTransformCapability(index).supported;
}

fasticc::numeric_scrub::NumericScrubStepSpec PsdNumericFieldSpec(PsdNumericField field) {
    fasticc::numeric_scrub::NumericScrubStepSpec spec{};
    spec.minValue = -100000.0;
    spec.maxValue = 100000.0;
    spec.normalStep = 1.0;
    spec.shiftStep = 10.0;
    spec.ctrlStep = 0.1;
    spec.normalPixelsPerStepDip = 3.0;
    spec.shiftPixelsPerStepDip = 10.0;
    spec.ctrlPixelsPerStepDip = 8.0;
    if (field == PsdNumericField::FontSize) {
        spec.minValue = 0.1;
        spec.maxValue = 10000.0;
        spec.defaultValue = 12.0;
        spec.shiftStep = 5.0;
    } else if (field == PsdNumericField::ImageRotation || field == PsdNumericField::ContainerRotation) {
        spec.minValue = -3600.0;
        spec.maxValue = 3600.0;
        spec.shiftStep = 15.0;
    } else if (field == PsdNumericField::ContainerW || field == PsdNumericField::ContainerH) {
        spec.minValue = 1.0;
        spec.maxValue = 100000.0;
        spec.defaultValue = 1.0;
    }
    return spec;
}

double PsdNumericFieldValue(PsdNumericField field) {
    if (!g_doc) return 0.0;
    if (field == PsdNumericField::FontSize && g_selectedLayer >= 0 &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        return g_doc->info(static_cast<size_t>(g_selectedLayer)).editedFontSize;
    }
    if (!IsPsdImageNumericField(field) || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return 0.0;
    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    const bool ownsContainer = ii.containerMode == ContainerMode::Removed;
    switch (field) {
        case PsdNumericField::ImageOffsetX:
            return ownsContainer ? ii.currentContainer.x : ii.offsetX;
        case PsdNumericField::ImageOffsetY:
            return ownsContainer ? ii.currentContainer.y : ii.offsetY;
        case PsdNumericField::ImageRotation:
            return ownsContainer ? ii.currentContainer.rotation : ii.imageRotation;
        case PsdNumericField::ContainerX: return ii.currentContainer.x;
        case PsdNumericField::ContainerY: return ii.currentContainer.y;
        case PsdNumericField::ContainerW: return ii.currentContainer.width;
        case PsdNumericField::ContainerH: return ii.currentContainer.height;
        case PsdNumericField::ContainerRotation: return ii.currentContainer.rotation;
        default: return 0.0;
    }
}

void ApplyPsdNumericFieldValue(PsdNumericField field, double value) {
    if (!std::isfinite(value) || !PsdNumericFieldCanInteract(field) || !g_doc) return;
    if (field == PsdNumericField::FontSize) {
        const size_t index = static_cast<size_t>(g_selectedLayer);
        auto& li = g_doc->info(index);
        value = std::clamp(value, 0.1, 10000.0);
        li.editedFontSize = value;
        RecomputeTextLayerDirty(li);
        g_loadingUi = true;
        if (g_fontSizeEdit) {
            const auto text = FormatFontSize(value);
            SetWindowTextW(g_fontSizeEdit, text.c_str());
        }
        g_loadingUi = false;
        UpdateFontStatusForLayer(li);
        RefreshUnifiedLayerRow(UnifiedLayerKind::Text, index);
        RefreshTextOverflowWarningUi();
        UpdateDirtyStatus();
        ScheduleExactPreviewAsync();
        return;
    }
    if (g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    const size_t index = static_cast<size_t>(g_selectedImageLayer);
    auto& ii = g_doc->imageInfo(index);
    const bool ownsContainer = ii.containerMode == ContainerMode::Removed;
    const LayerContainerState prevContainer = ii.currentContainer;
    switch (field) {
        case PsdNumericField::ImageOffsetX:
            if (ownsContainer) ii.currentContainer.x = value; else ii.offsetX = value;
            break;
        case PsdNumericField::ImageOffsetY:
            if (ownsContainer) ii.currentContainer.y = value; else ii.offsetY = value;
            break;
        case PsdNumericField::ImageRotation:
            if (ownsContainer) ii.currentContainer.rotation = value; else ii.imageRotation = value;
            break;
        case PsdNumericField::ContainerX:
            ii.currentContainer.x = value;
            break;
        case PsdNumericField::ContainerY:
            ii.currentContainer.y = value;
            break;
        case PsdNumericField::ContainerW: {
            const double aspect = ii.currentContainer.height > 0.0
                ? ii.currentContainer.width / ii.currentContainer.height : 1.0;
            ii.currentContainer.width = std::max(1.0, value);
            if (ii.containerAspectLocked) ii.currentContainer.height = std::max(1.0, ii.currentContainer.width / aspect);
            break;
        }
        case PsdNumericField::ContainerH: {
            const double aspect = ii.currentContainer.height > 0.0
                ? ii.currentContainer.width / ii.currentContainer.height : 1.0;
            ii.currentContainer.height = std::max(1.0, value);
            if (ii.containerAspectLocked) ii.currentContainer.width = std::max(1.0, ii.currentContainer.height * aspect);
            break;
        }
        case PsdNumericField::ContainerRotation:
            ii.currentContainer.rotation = value;
            break;
        default:
            return;
    }
    if (ownsContainer || field == PsdNumericField::ContainerX ||
        field == PsdNumericField::ContainerY || field == PsdNumericField::ContainerW ||
        field == PsdNumericField::ContainerH || field == PsdNumericField::ContainerRotation) {
        SyncImageBoundsFromContainer(ii);
        if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
    }
    ii.pendingRaster.reset();
    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr ||
        ImageContainerChanged(ii) || ImageContentTransformChanged(ii);
    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
        PropagateSharedSmartObjectTransformFast(index);
    }
    if (g_clippingMoveMode == PsdClippingMoveMode::Linked && ii.clipping == 0 &&
        std::fabs(ii.currentContainer.width - prevContainer.width) > 1e-6) {
        RelinkAttachedChildrenAfterContainerChange(*g_doc, ii.stackIndex, prevContainer, ii.currentContainer);
    }
    g_loadingUi = true;
    UpdateImageTransformUi();
    LoadContainerControls();
    g_loadingUi = false;
    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
    UpdateDirtyStatus();
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
}

void BeginPsdNumericFieldScrub(PsdNumericField field) {
    if (g_numericScrubState.active || !PsdNumericFieldCanInteract(field)) return;
    if (field == PsdNumericField::FontSize) {
        if (!BeginPendingTextEdit(true)) return;
        g_numericScrubState = PsdNumericScrubState{field, true, false};
        return;
    }
    if (!BeginPsdImageInteractionTransaction()) return;
    g_numericScrubState = PsdNumericScrubState{field, true, true};
}

void FinishPsdNumericFieldScrub(bool commit, bool changed) {
    if (!g_numericScrubState.active) return;
    const PsdNumericScrubState finished = g_numericScrubState;
    g_numericScrubState = {};
    if (finished.imageTransaction) {
        if (commit && changed) {
            EndFastImageInteraction(false);
            CommitImageInteractionUiFeedback();
            UpdateImageTransformUi();
            LoadContainerControls();
        } else {
            CancelPsdImageInteraction();
            if (g_doc) {
                UpdateImageTransformUi();
                LoadContainerControls();
                if (g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount())
                    SetPsdDynamicLabelText(g_imageStatus,
                        BuildImageStatus(g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer))));
            }
        }
    } else if (finished.field == PsdNumericField::FontSize) {
        if (commit && changed) ConfirmPendingTextEdit();
        else CancelPendingTextEdit();
    }
}

void ResetPsdNumericFieldFromScrub(PsdNumericField field) {
    if (!PsdNumericFieldCanInteract(field)) return;
    if (field == PsdNumericField::FontSize) {
        if (g_selectedLayer < 0) return;
        if (!g_textEditPending && !BeginPendingTextEdit(true)) return;
        auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
        li.editedFontSize = li.originalFontSize;
        RecomputeTextLayerDirty(li);
        UpdateFontStatusForLayer(li);
        RefreshUnifiedLayerRow(UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
        ConfirmPendingTextEdit();
        return;
    }
    ResetCurrentImageTransform();
}

void AttachPsdNumericScrubControls() {
    const auto attach = [](HWND control, PsdNumericField field) {
        if (!control) return;
        fasticc::numeric_scrub::NumericScrubCallbacks cb{};
        cb.canInteract = [field] { return PsdNumericFieldCanInteract(field); };
        cb.getSpec = [field] { return PsdNumericFieldSpec(field); };
        cb.getValue = [field] { return PsdNumericFieldValue(field); };
        cb.onBeginScrub = [field] { BeginPsdNumericFieldScrub(field); };
        cb.onScrubValue = [field](double value, fasticc::numeric_scrub::ScrubModifier) {
            if (g_numericScrubState.active && g_numericScrubState.field == field)
                ApplyPsdNumericFieldValue(field, value);
        };
        cb.onEndScrub = [field](bool commit, bool changed, double) {
            if (g_numericScrubState.active && g_numericScrubState.field == field)
                FinishPsdNumericFieldScrub(commit, changed);
        };
        cb.onCommitRequested = [field] {
            if (field == PsdNumericField::FontSize && g_doc && g_selectedLayer >= 0) {
                double value = 0.0;
                if (g_fontSizeEdit && ParseFontSizeText(GetWindowTextString(g_fontSizeEdit), value))
                    ApplySelectedFontSize(value, true);
                if (g_textEditPending) ConfirmPendingTextEdit();
            } else if (g_hwnd) {
                // Native single-line EDIT commit: move focus to the owner so
                // the existing EN_KILLFOCUS path validates and commits all
                // related properties through the same PSD transaction.
                SetFocus(g_hwnd);
            }
        };
        cb.onReset = [field] { ResetPsdNumericFieldFromScrub(field); };
        cb.unfocusTarget = g_hwnd;
        fasticc::numeric_scrub::AttachNumericScrubEdit(control, std::move(cb));
    };
    attach(g_fontSizeEdit, PsdNumericField::FontSize);
    attach(g_imageOffsetXEdit, PsdNumericField::ImageOffsetX);
    attach(g_imageOffsetYEdit, PsdNumericField::ImageOffsetY);
    attach(g_imageRotationEdit, PsdNumericField::ImageRotation);
    attach(g_containerXEdit, PsdNumericField::ContainerX);
    attach(g_containerYEdit, PsdNumericField::ContainerY);
    attach(g_containerWEdit, PsdNumericField::ContainerW);
    attach(g_containerHEdit, PsdNumericField::ContainerH);
    attach(g_containerRotationEdit, PsdNumericField::ContainerRotation);
}


void PrepareReplacementForCurrentImage(const std::wstring& path) {
    if (!PsdCanMutate() || !g_doc || g_selectedImageLayer < 0 ||
        static_cast<size_t>(g_selectedImageLayer) >= g_doc->imageLayerCount()) return;
    StoreCurrentImageEdits();
    if (!g_doc->imageSourceReplacementCapability(static_cast<size_t>(g_selectedImageLayer))) return;
    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
    auto operationBaseline = SnapshotPsdDocument(g_selectedImageLayer);
    if (!operationBaseline) return;
    try {
        auto decoded = std::make_shared<DecodedReplacementImage>(
            LoadReplacementImageWic(std::filesystem::path(path)));
        if (!ii.originalRaster) {
            auto original = g_doc->originalImageRaster(static_cast<size_t>(g_selectedImageLayer));
            if (original) ii.originalRaster = std::make_shared<psdtext::ImageRaster>(std::move(*original));
        }
        ii.sourceImage = decoded;
        ii.pendingRaster.reset();
        InvalidateFastInteractionBackdrop();
        g_previewSourceBitmapDirty = true;
        g_previewD2dSourceBitmap.Reset();
        g_previewD2dSourceIdentity = nullptr;
        ii.replacementPath = path;
        ii.sourceWidth = decoded->width;
        ii.sourceHeight = decoded->height;
        // Quick Edit defaults to template-preserving Cover: keep the original
        // layout bounds and crop the new content inside that frame.
        ii.fitMode = ImageFitMode::Cover;
        SendMessageW(g_imageFitCombo, CB_SETCURSEL, static_cast<WPARAM>(ii.fitMode), 0);
        ii.userScale = 1.0;
        ii.offsetX = 0.0;
        ii.offsetY = 0.0;
        ii.imageRotation = 0.0;
        ii.dirty = true;

        // Replace Contents is source-scoped. Multiple placed Smart Object
        // layers may share one embedded Idnt; Photoshop updates all of them.
        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
            PropagateSharedSmartObjectEditState(
                static_cast<size_t>(g_selectedImageLayer), true);
            for (size_t sharedIndex :
                 SharedEmbeddedSmartObjectInstances(static_cast<size_t>(g_selectedImageLayer))) {
                auto& shared = g_doc->imageInfo(sharedIndex);
                if (!shared.originalRaster) {
                    auto original = g_doc->originalImageRaster(sharedIndex);
                    if (original) {
                        shared.originalRaster =
                            std::make_shared<psdtext::ImageRaster>(std::move(*original));
                    }
                }
            }
        }

        SetWindowTextW(g_imagePathEdit, path.c_str());
        EnableWindow(g_imageScaleTrack, TRUE);
        EnableWindow(g_imageResetButton, TRUE);
        UpdateImageTransformUi();
        const std::wstring status = BuildImageStatus(ii);
        SetPsdDynamicLabelText(g_imageStatus, status);
        CommitOperationFromBaseline(std::move(operationBaseline), L"替换图片");
        RebuildImagePreviewCache();
        RefreshUnifiedLayerRowsPreserveSelection();
        UpdateDirtyStatus();
    } catch (const std::exception& e) {
        std::wstring m = L"替换图片读取失败：\n" + Utf8ToWide(e.what());
        MessageBoxW(g_hwnd, m.c_str(), L"图像替换", MB_OK | MB_ICONERROR);
    }
}

void ChooseReplacementImage() {
    if (!g_doc || g_selectedImageLayer < 0) return;
    wchar_t fileBuf[32768]{};
    const wchar_t* filter =
        L"常用图片 (*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0"
        L"所有文件 (*.*)\0*.*\0\0";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) PrepareReplacementForCurrentImage(fileBuf);
}

void SetEditorMode(int mode) {
    mode = mode == 1 ? 1 : (mode == 2 ? 2 : 0);
    FinishPsdImageInteraction();
    if (g_editorMode == 0) StoreCurrentLayerEdits();
    else if (g_editorMode == 1) StoreCurrentImageEdits();
    g_editorMode = mode;
    if (mode == 2) {
        g_selectedLayer = -1;
        g_selectedImageLayer = -1;
    }
    // Visibility is owned by Layout() so the same controls can migrate between
    // the fixed top option bar and right layer float without creating another UI.
    if (g_hwnd) Layout(g_hwnd);
}

std::wstring HeaderDescription(const PsdHeader& h) {
    std::wstring mode;
    switch (h.colorMode) {
        case 1: mode = L"灰度"; break;
        case 3: mode = L"RGB"; break;
        case 4: mode = L"CMYK"; break;
        case 7: mode = L"多通道"; break;
        case 9: mode = L"Lab"; break;
        default: mode = L"ColorMode " + std::to_wstring(h.colorMode); break;
    }
    return (h.version == 2 ? L"PSB" : L"PSD") + std::wstring(L" · ") +
           std::to_wstring(h.depth) + L"bit · " + mode;
}

bool PostPsdOpenAsyncResult(HWND hwnd, std::unique_ptr<PsdOpenAsyncResult> result) {
    if (!hwnd || !result) return false;
    const auto context = PsdMetricsContext(
        result->sessionGeneration,
        result->documentGeneration,
        result->requestGeneration,
        result->layer,
        result->revision);
    auto* raw = result.release();
    if (!PostMessageW(hwnd, WM_APP_PSD_OPEN_READY, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
        EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdOpen, context, L"post_failed");
        return false;
    }
    EmitPsdMetricsOutcome(fasticc::PerformanceStage::PsdOpen, context, L"posted");
    return true;
}

bool PostPsdInitialPreviewAsyncResult(
    HWND hwnd, std::unique_ptr<PsdInitialPreviewAsyncResult> result) {
    if (!hwnd || !result) return false;
    const auto context = PsdMetricsContext(
        result->sessionGeneration,
        result->documentGeneration,
        result->requestGeneration,
        result->layer,
        result->revision);
    auto* raw = result.release();
    if (!PostMessageW(hwnd, WM_APP_PSD_PREVIEW_READY, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdExactPreview, context, L"post_failed");
        return false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdExactPreview, context, L"posted");
    return true;
}

PsdAsyncPostStatus PostPsdOpenResultIfCurrent(
    const PsdOpenAsyncJob& job,
    std::unique_ptr<PsdOpenAsyncResult> result) {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration)
        return PsdAsyncPostStatus::Stale;
    if (!PostPsdOpenAsyncResult(job.notify, std::move(result))) {
        StorePsdOpenDeliveryFailureLocked(
            job, PsdOpenDeliveryFailureKind::OpenResult,
            L"PSD 解析结果未能投递到工作区；请重新打开文件。");
        return PsdAsyncPostStatus::DeliveryFailed;
    }
    return PsdAsyncPostStatus::Posted;
}

PsdAsyncPostStatus PostPsdInitialPreviewIfCurrent(
    const PsdOpenAsyncJob& job,
    std::unique_ptr<PsdInitialPreviewAsyncResult> result) {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration)
        return PsdAsyncPostStatus::Stale;
    if (!PostPsdInitialPreviewAsyncResult(job.notify, std::move(result))) {
        StorePsdOpenDeliveryFailureLocked(
            job, PsdOpenDeliveryFailureKind::InitialPreview,
            L"PSD 初始预览结果未能投递到工作区；当前只能只读浏览。");
        return PsdAsyncPostStatus::DeliveryFailed;
    }
    return PsdAsyncPostStatus::Posted;
}

void NotifyHostPsdReady(bool success, bool allowSynchronousFallback = true) {
    if (g_closing || !g_hwnd || !IsWindow(g_hwnd) || g_readyNotified) return;
    g_readyNotificationSuccess = success;
    if (!g_parentHwnd || !IsWindow(g_parentHwnd)) {
        g_readyNotified = true;
        g_readyNotificationPending = false;
        return;
    }
    const WPARAM generation = static_cast<WPARAM>(g_sessionGeneration);
    const LPARAM result = success ? 1 : 0;
    if (PostMessageW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditReady, generation, result)) {
        g_readyNotified = true;
        g_readyNotificationPending = false;
        return;
    }
    if (allowSynchronousFallback) {
        DWORD_PTR sendResult = 0;
        if (SendMessageTimeoutW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditReady,
                generation, result, SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &sendResult)) {
            g_readyNotified = true;
            g_readyNotificationPending = false;
            return;
        }
    }
    g_readyNotificationPending = true;
    if (g_hwnd) SetTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY, 100, nullptr);
    SetPsdOperationStatus(L"PSD 工作区已完成处理，正在重试宿主就绪通知。");
}

void HandlePsdAsyncDeliveryRecovery() {
    std::optional<PsdOpenDeliveryFailure> openFailure;
    std::optional<PreviewAsyncFailure> previewFailure;
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        if (g_psdOpenDeliveryFailure) {
            openFailure = std::move(g_psdOpenDeliveryFailure);
            g_psdOpenDeliveryFailure.reset();
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_previewWorkerMutex);
        if (g_previewDeliveryFailure) {
            previewFailure = std::move(g_previewDeliveryFailure);
            g_previewDeliveryFailure.reset();
        }
    }

    bool handled = false;
    if (openFailure && !g_closing &&
        openFailure->sessionGeneration == g_sessionGeneration &&
        openFailure->documentGeneration == g_documentGeneration &&
        openFailure->requestGeneration == g_psdOpenGeneration.load(std::memory_order_relaxed)) {
        if (openFailure->kind == PsdOpenDeliveryFailureKind::InitialPreview && !g_doc) {
            std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
            if (g_psdOpenGeneration.load(std::memory_order_relaxed) == openFailure->requestGeneration)
                g_psdOpenDeliveryFailure = std::move(openFailure);
            return;
        }
        handled = true;
        g_psdOpenBusy = false;
        g_psdDocumentViewportReady = false;
        if (openFailure->kind == PsdOpenDeliveryFailureKind::OpenResult) {
            g_psdReadiness = PsdWorkspaceReadiness::Failed;
            g_psdWorkspaceReadyInfoText.clear();
            const std::wstring message = openFailure->reason.empty()
                ? L"PSD 解析结果未能送达工作区。请重新打开文件。"
                : openFailure->reason;
            SetPsdDynamicLabelText(g_infoLabel, message);
            SetPsdOperationStatus(message);
            NotifyHostPsdReady(false);
        } else {
            g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
            g_imagePreviewSourceNote = openFailure->reason.empty()
                ? L"PSD 初始预览未能送达工作区；当前只能只读浏览。"
                : openFailure->reason;
            UpdateImagePreviewHint();
            if (g_infoLabel) {
                std::wstring message = g_psdWorkspaceReadyInfoText;
                message += L" · 初始预览不可用，当前为只读浏览";
                SetPsdDynamicLabelText(g_infoLabel, message);
            }
            SetPsdOperationStatus(g_imagePreviewSourceNote);
            NotifyHostPsdReady(true);
        }
        UpdatePsdWorkspaceReadinessUiState();
    }

    if (previewFailure &&
        previewFailure->generation == g_previewGeneration.load(std::memory_order_relaxed))
        g_previewAsyncPending = false;

    if (previewFailure && !g_closing && g_doc &&
        previewFailure->generation == g_previewGeneration.load(std::memory_order_relaxed) &&
        previewFailure->sessionGeneration == g_sessionGeneration &&
        previewFailure->documentGeneration == g_documentGeneration &&
        previewFailure->requestGeneration == previewFailure->generation &&
        previewFailure->revision == g_currentRevision) {
        handled = true;
        g_previewAsyncPending = false;
        g_psdReadiness = PsdWorkspaceReadiness::PreviewDegraded;
        g_psdDocumentViewportReady = false;
        g_previewGpuLive = false;
        g_previewFastInteraction = false;
        g_imagePreviewSourceNote = previewFailure->reason.empty()
            ? L"PSD 精确预览失败；当前修改已保留，编辑已暂停。"
            : previewFailure->reason;
        UpdateImagePreviewHint();
        if (g_infoLabel) {
            std::wstring message = g_psdWorkspaceReadyInfoText;
            message += L" · 精确预览失败，当前为只读浏览";
            SetPsdDynamicLabelText(g_infoLabel, message);
        }
        SetPsdOperationStatus(g_imagePreviewSourceNote);
        UpdatePsdWorkspaceReadinessUiState();
    }

    if (g_readyNotificationPending && !handled)
        NotifyHostPsdReady(g_readyNotificationSuccess, false);
    if (!g_psdOpenBusy && !PsdPreviewPending() && !g_previewAsyncPending &&
        !g_readyNotificationPending && g_hwnd)
        KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
}

void ProcessPsdOpenJob(const PsdOpenAsyncJob& job) {
    // Interactive document metadata loading should not suffer background-mode
    // I/O throttling; still yield to the active Viewer thread.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const auto stale = [&]() noexcept {
        return g_psdOpenGeneration.load(std::memory_order_relaxed) != job.requestGeneration;
    };
    const auto metricsContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"job");
    fasticc::ScopedPerformanceStage jobTiming(
        fasticc::PerformanceStage::PsdOpen, metricsContext);
    const auto headerContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"header");
    const auto parseContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"parse");
    const auto previewContext = PsdMetricsContext(
        job.sessionGeneration,
        job.documentGeneration,
        job.requestGeneration,
        job.layer,
        job.revision,
        L"preview");
    const auto markStale = [&]() noexcept {
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdOpen, metricsContext, L"stale");
    };
    auto result = std::make_unique<PsdOpenAsyncResult>();
    bool modelPosted = false;
    result->sessionGeneration = job.sessionGeneration;
    result->documentGeneration = job.documentGeneration;
    result->requestGeneration = job.requestGeneration;
    result->revision = job.revision;
    result->layer = job.layer;
    result->path = job.path;
    PsdFileVersion fileBeforeParse{};
    try {
        result->openedIdentity = fasticc::QueryFileIdentity(job.path, false);
        if (!result->openedIdentity.valid || !result->openedIdentity.hasStableFileId)
            throw std::runtime_error("Cannot establish the opened PSD file version.");
        if (!ReadPsdFileVersion(job.path, fileBeforeParse)) {
            throw std::runtime_error("Cannot identify original PSD before parse.");
        }
        const auto h = [&]() {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdOpen, headerContext);
            return ReadPsdHeader(job.path);
        }();
        result->version = h.version;
        result->depth = h.depth;
        result->colorMode = h.colorMode;
        if (h.depth != 8 && h.depth != 16 && h.depth != 32) {
            throw std::runtime_error("Only 8/16/32-bit PSD/PSB is supported by this Demo.");
        }
        if (stale()) {
            markStale();
            return;
        }

        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdOpen, parseContext);
            result->document = std::make_shared<TextDocument>(job.path);
        }
        if (!fasticc::SameFileIdentity(result->openedIdentity, fasticc::QueryFileIdentity(job.path, false)))
            throw std::runtime_error("PSD source changed while opening the document.");
        if (stale()) {
            markStale();
            return;
        }
        {
            const auto context = PsdMetricsContext(
                job.sessionGeneration,
                job.documentGeneration,
                job.requestGeneration,
                job.layer,
                job.revision,
                L"refs");
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdLayerIndex, context);
            result->unifiedLayers = BuildUnifiedLayerRefs(*result->document);
        }
        if (!ReadPsdFileVersion(job.path, result->sourceVersion) ||
            !SamePsdFileVersion(fileBeforeParse, result->sourceVersion)) {
            throw std::runtime_error("PSD changed while loading. Reopen latest source.");
        }
        if (stale()) {
            markStale();
            return;
        }

        const std::shared_ptr<ITextDocument> document = result->document;
        const std::shared_ptr<ITextDocument> previewDocument = document->snapshot();
        if (!previewDocument) throw std::runtime_error("Cannot snapshot PSD for initial preview.");
        auto openResult = std::move(result);
        const auto openPostStatus = PostPsdOpenResultIfCurrent(job, std::move(openResult));
        if (openPostStatus != PsdAsyncPostStatus::Posted) {
            if (openPostStatus == PsdAsyncPostStatus::Stale) markStale();
            else EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"post_failed");
            return;
        }
        modelPosted = true;

        auto previewResult = std::make_unique<PsdInitialPreviewAsyncResult>();
        previewResult->sessionGeneration = job.sessionGeneration;
        previewResult->documentGeneration = job.documentGeneration;
        previewResult->requestGeneration = job.requestGeneration;
        previewResult->revision = job.revision;
        previewResult->layer = job.layer;
        previewResult->path = job.path;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdExactPreview, previewContext);
            try {
                std::string note;
                auto base = previewDocument->mergedPreview(job.previewEdge, note);
                if (!base && job.compositeDecoder && !stale()) {
                    psdtext::RgbRaster decoded;
                    if (job.compositeDecoder(job.path, job.previewEdge, decoded, note, stale))
                        base = std::move(decoded);
                }
                if (!base) {
                    const std::string mergedFailure = note;
                    std::string fallbackNote;
                    base = LoadPsdEmbeddedThumbnailWic(
                        std::filesystem::path(job.path), job.previewEdge, fallbackNote);
                    if (base) {
                        note = fallbackNote;
                        if (!mergedFailure.empty()) note += " / merged composite: " + mergedFailure;
                    }
                }
                if (base) previewResult->preview = std::move(*base);
                previewResult->previewNote = Utf8ToWide(note);
            } catch (const std::exception& e) {
                previewResult->previewNote = L"PSD 编辑预览生成失败：" + Utf8ToWide(e.what());
            } catch (...) {
                previewResult->previewNote = L"PSD 编辑预览生成失败";
            }
        }
        if (previewResult->preview.rgb.empty()) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"failed");
        }
        if (stale()) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
            markStale();
            return;
        }
        const auto previewPostStatus = PostPsdInitialPreviewIfCurrent(job, std::move(previewResult));
        if (previewPostStatus != PsdAsyncPostStatus::Posted) {
            if (previewPostStatus == PsdAsyncPostStatus::Stale) markStale();
            else EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"post_failed");
            return;
        }
        return;
    } catch (const std::exception& e) {
        if (result) result->error = Utf8ToWide(e.what());
        else if (modelPosted && !stale())
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::InitialPreview,
                L"PSD 初始预览工作线程异常终止。");
    } catch (...) {
        if (result) result->error = L"未知 PSD 解析错误";
        else if (modelPosted && !stale())
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::InitialPreview,
                L"PSD 初始预览工作线程发生未知错误。");
    }
    if (stale()) {
        markStale();
        return;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdOpen, metricsContext, L"failed");
    if (result) {
        const auto postStatus = PostPsdOpenResultIfCurrent(job, std::move(result));
        if (postStatus == PsdAsyncPostStatus::Stale) markStale();
        else if (postStatus == PsdAsyncPostStatus::DeliveryFailed)
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"post_failed");
    }
}

void PsdOpenWorkerMain() {
    for (;;) {
        PsdOpenAsyncJob job;
        {
            std::unique_lock<std::mutex> lock(g_psdOpenWorkerMutex);
            g_psdOpenWorkerCv.wait(lock, [] {
                return g_psdOpenWorkerStop || g_psdOpenPendingJob.has_value();
            });
            if (g_psdOpenWorkerStop) return;
            job = std::move(*g_psdOpenPendingJob);
            g_psdOpenPendingJob.reset();
        }
        try {
            ProcessPsdOpenJob(job);
        } catch (const std::exception& error) {
            const std::wstring reason = L"PSD 解析工作线程异常：" + Utf8ToWide(error.what());
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::OpenResult, reason.c_str());
        } catch (...) {
            RecordPsdOpenDeliveryFailure(job, PsdOpenDeliveryFailureKind::OpenResult,
                L"PSD 解析工作线程发生未知异常。");
        }
    }
}

bool EnsurePsdOpenWorker() {
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    if (g_psdOpenWorker.joinable()) return true;
    try {
        g_psdOpenWorkerStop = false;
        g_psdOpenWorker = std::thread(PsdOpenWorkerMain);
        return true;
    } catch (...) {
        return false;
    }
}

bool QueuePsdOpenJob(PsdOpenAsyncJob job) {
    if (!EnsurePsdOpenWorker()) return false;
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        // Latest request wins. At most one heavy parse can be in-flight and one can
        // be queued; repeated open/close actions can no longer create an unbounded
        // detached-thread pile-up.
        g_psdOpenPendingJob = std::move(job);
    }
    g_psdOpenWorkerCv.notify_one();
    return true;
}

void CancelPsdOpenWork() {
    if (g_hwnd) KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
    std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
    g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed);
    g_psdOpenPendingJob.reset();
    g_psdOpenDeliveryFailure.reset();
}

void ShutdownPsdOpenWorker() {
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed);
        g_psdOpenWorkerStop = true;
        g_psdOpenPendingJob.reset();
        g_psdOpenDeliveryFailure.reset();
    }
    g_psdOpenWorkerCv.notify_all();
    if (g_psdOpenWorker.joinable()) g_psdOpenWorker.join();
}

void OpenPsd(const std::wstring& path, bool retainHostEntryPreview = false) {
    SaveLayerViewPreferences();
    if (PsdCanMutate()) StoreCurrentLayerEdits();
    FinishPsdImageInteraction();
    CancelExactPreviewWork();
    g_psdDocumentViewportReady = false;
    g_psdReadiness = PsdWorkspaceReadiness::Parsing;
    g_psdWorkspaceReadyInfoText.clear();
    if (!retainHostEntryPreview) {
        ClearHostEntryPreview();
        g_hostImageRectValid = false;
    }

    // Opening/replacing a PSD used to parse the complete document and decode its
    // merged composite synchronously immediately after CreateWindowEx returned.
    // While that work ran the child editor could not paint or dispatch input,
    // producing the observed half-empty workspace and apparent lock-up. Invalidate
    // the previous document immediately, paint the complete editor shell, then do
    // parsing + bounded preview hydration on a low-priority worker.
    std::uint64_t requestGeneration = 0;
    {
        std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
        requestGeneration =
            g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed) + 1u;
        g_psdOpenDeliveryFailure.reset();
    }
    CancelLayerThumbWork();
    ++g_documentGeneration;
    if (g_documentGeneration == 0) ++g_documentGeneration;
    g_doc.reset();
    g_openVersion = {};
    ClearDocumentUi();
    UpdatePsdWorkspaceReadinessUiState();
    g_openPath = path;
    g_openIdentity = {};
    g_psdOpenBusy = true;
    SetWindowTextW(g_pathLabel, path.c_str());
    SetPsdDynamicLabelText(g_infoLabel, L"正在解析 PSD / PSB…");
    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);

    if (!SetTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY, 100, nullptr)) {
        g_psdOpenBusy = false;
        g_psdReadiness = PsdWorkspaceReadiness::Failed;
        UpdatePsdWorkspaceReadinessUiState();
        SetPsdOperationStatus(L"无法启动 PSD 加载恢复定时器，请重新打开文件。");
        NotifyHostPsdReady(false);
        return;
    }
    const HWND notify = g_hwnd;
    const std::uint64_t sessionGeneration = g_sessionGeneration;
    const uint32_t previewEdge = CurrentPreviewBudgetEdge();

    const auto metricsContext = PsdMetricsContext(
        sessionGeneration,
        g_documentGeneration,
        requestGeneration,
        g_selectedLayer,
        g_currentRevision);
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::PsdOpen, metricsContext);
        PsdOpenAsyncJob job;
        job.path = path;
        job.notify = notify;
        job.sessionGeneration = sessionGeneration;
        job.documentGeneration = g_documentGeneration;
        job.requestGeneration = requestGeneration;
        job.revision = 0;
        job.layer = g_selectedLayer;
        job.previewEdge = previewEdge;
        job.compositeDecoder = g_compositePreviewDecoder;
        if (!QueuePsdOpenJob(std::move(job))) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"failed");
            KillTimer(g_hwnd, IDT_PSD_ASYNC_RECOVERY);
            g_psdOpenBusy = false;
            g_psdReadiness = PsdWorkspaceReadiness::Failed;
            UpdatePsdWorkspaceReadinessUiState();
            SetPsdDynamicLabelText(g_infoLabel, L"无法启动 PSD 解析线程");
            NotifyHostPsdReady(false);
        }
    }
}

bool ValidateFontsBeforeSave() {
    if (!PsdCanMutate()) return false;
    const auto metricsContext = CurrentPsdMetricsContext(
        g_psdOpenGeneration.load(std::memory_order_relaxed), g_selectedLayer);
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdFontCheck, metricsContext);
    StoreCurrentLayerEdits();

    std::wstring hardProblems;
    bool anyVisualDirty = false;
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (HasTextRasterChange(li)) {
            anyVisualDirty = true;
            break;
        }
    }
    if (anyVisualDirty && !g_fontCatalogReady) {
        hardProblems += L"• 系统字体目录尚未就绪，无法校验文字像素修改。\n";
    }
    for (size_t i = 0; i < g_doc->layerCount(); ++i) {
        const auto& li = g_doc->info(i);
        if (HasTextTranslation(li)) {
            const auto moveCapability = g_doc->textContainerTransformCapability(i);
            if (!moveCapability) hardProblems += L"• " + li.editedName + L"：" + moveCapability.reason + L"\n";
        }
        const bool visualDirty = HasTextRasterChange(li);
        if (!visualDirty) continue;
        const auto capability = TextVisualEditCapability(*g_doc, i);
        if (!capability) {
            hardProblems += L"• " + li.editedName + L"：" + capability.reason + L"\n";
            continue;
        }
        if (!g_fontCatalogReady) continue;

        if (!li.fontChanged && li.originalFonts.size() != 1) {
            hardProblems +=
                L"• " + li.editedName +
                L"：当前文字层包含多个实际字体；当前版本不会猜测新文字应继承哪一段样式。"
                L"如果确实要统一整层，请主动从字体下拉框选择一个字体。\n";
            continue;
        }

        std::wstring effectiveFont;
        if (li.fontChanged && li.chosenFontPs.has_value()) {
            effectiveFont = *li.chosenFontPs;
        } else if (!li.originalFonts.empty()) {
            effectiveFont = li.originalFonts.front();
        }

        auto fontIndex = FindInstalledFontIndex(effectiveFont);
        if (effectiveFont.empty() || !fontIndex) {
            hardProblems +=
                L"• " + li.editedName + L"：" +
                (effectiveFont.empty() ? L"无法确定当前字体" : HumanizePostScriptName(effectiveFont) + L" 未安装/未被 Windows 确认") +
                L"\n";
            continue;
        }

        const GlyphCoverage coverage = AnalyzeGlyphCoverage(*fontIndex, li.editedText);
        if (!coverage.faceAvailable) {
            hardProblems += L"• " + li.editedName + L"：Windows 无法创建这个字体的可绘制 FontFace。\n";
            continue;
        }
        if (!coverage.missingCodepoints.empty()) {
            hardProblems +=
                L"• " + li.editedName + L"：字体缺少当前文字所需的 " +
                std::to_wstring(coverage.missingCodepoints.size()) + L" 个字形：" +
                MissingGlyphPreview(coverage.missingCodepoints) + L"\n";
        }
    }

    if (!hardProblems.empty()) {
        std::wstring msg =
            L"v36 会在保存时直接刷新文字层像素，所以不能把已知不兼容情况静默写进 PSD。\n\n" +
            hardProblems +
            L"\n请修正字体/文字，或换成当前支持的普通横排文字层后再保存。";
        PsdSaveMessageBox(g_hwnd, msg.c_str(), L"无法安全生成同步文字像素", MB_OK | MB_ICONWARNING);
        EmitPsdMetricsOutcome(
            fasticc::PerformanceStage::PsdFontCheck, metricsContext, L"failed");
        return false;
    }
    EmitPsdMetricsOutcome(
        fasticc::PerformanceStage::PsdFontCheck, metricsContext, L"validated");
    return true;
}

std::wstring DefaultSavePath() {
    std::filesystem::path p(g_openPath);
    std::wstring ext = p.extension().wstring();
    std::wstring stem = p.stem().wstring();
    return (p.parent_path() / (stem + L"_edited" + ext)).wstring();
}

bool PsdControlledGuiValidationMode() noexcept {
    wchar_t value[8]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", value, static_cast<DWORD>(std::size(value)));
    return length > 0u && length < std::size(value) && value[0] != L'0';
}

bool ReadPsdControlledEnvironment(const wchar_t* name, std::wstring& out) {
    out.clear();
    if (!name) return false;
    wchar_t value[32768]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        name, value, static_cast<DWORD>(std::size(value)));
    if (!length || length >= std::size(value)) return false;
    out.assign(value, length);
    return true;
}

bool PsdControlledPathInRoot(
    const std::filesystem::path& path,
    const std::filesystem::path& root) {
    const auto normalizedPath = path.lexically_normal();
    const auto normalizedRoot = root.lexically_normal();
    if (normalizedPath.empty() || normalizedRoot.empty() ||
        normalizedPath.filename().empty()) return false;
    const auto parent = normalizedPath.parent_path();
    return !_wcsicmp(parent.c_str(), normalizedRoot.c_str());
}

int PsdSaveMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type) {
    if (g_controlledSaveSequenceActive && PsdControlledGuiValidationMode()) {
        std::wstring record = L"caption=";
        record += caption ? caption : L"";
        record += L" type=" + std::to_wstring(type);
        record += L" text=";
        record += text ? text : L"";
        fasticc::AppendDiagnosticLog(L"PSD_CONTROLLED_DIALOG", record);
        switch (type & MB_TYPEMASK) {
        case MB_YESNO:
        case MB_YESNOCANCEL:
            return IDYES;
        case MB_OKCANCEL:
        case MB_RETRYCANCEL:
            return IDOK;
        default:
            return IDOK;
        }
    }
    return MessageBoxW(owner, text, caption, type);
}

bool ReadControlledSaveAsTarget(std::wstring& out) {
    out.clear();
    if (!g_controlledSaveSequenceActive || !PsdControlledGuiValidationMode()) return false;

    std::wstring cancel;
    if (ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", cancel) &&
        cancel == L"1") {
        fasticc::AppendDiagnosticLog(
            L"PSD_CONTROLLED_SAVE_CANCEL", L"save-copy dialog returned cancel");
        return true;
    }

    std::wstring rootText;
    std::wstring targetText;
    if (!ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText) ||
        !ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", targetText)) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 保存缺少测试根目录或保存目标。",
            L"PSD 保存测试配置错误",
            MB_OK | MB_ICONERROR);
        return true;
    }

    try {
        const std::filesystem::path root = std::filesystem::path(rootText).lexically_normal();
        const std::filesystem::path target = std::filesystem::path(targetText).lexically_normal();
        const auto extension = Lower(target.extension().wstring());
        if (root.empty() || target.empty() ||
            !_wcsicmp(root.c_str(), target.c_str()) ||
            !PsdControlledPathInRoot(target, root) ||
            (extension != L".psd" && extension != L".psb")) {
            PsdSaveMessageBox(
                g_hwnd,
                L"受控 PSD 保存目标必须位于 QIEWER_CONTROLLED_GUI_TEST_ROOT 根目录内，且扩展名为 .psd 或 .psb。",
                L"PSD 保存测试配置错误",
                MB_OK | MB_ICONERROR);
            return true;
        }
        out = target.wstring();
        std::wstring record = L"path=" + out;
        fasticc::AppendDiagnosticLog(L"PSD_CONTROLLED_SAVE_DIALOG", record);
    } catch (...) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 保存目标路径无法解析。",
            L"PSD 保存测试配置错误",
            MB_OK | MB_ICONERROR);
    }
    return true;
}

bool ReadControlledRenderExportTarget(
    std::filesystem::path& out, unsigned int& filterIndex) {
    out.clear();
    filterIndex = 0u;
    if (!g_controlledSaveSequenceActive || !PsdControlledGuiValidationMode()) return false;

    std::wstring rootText;
    std::wstring targetText;
    if (!ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText) ||
        !ReadPsdControlledEnvironment(
            L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", targetText)) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 渲染导出缺少测试根目录或导出目标。",
            L"PSD 渲染导出测试配置错误",
            MB_OK | MB_ICONERROR);
        return true;
    }

    try {
        const std::filesystem::path root = std::filesystem::path(rootText).lexically_normal();
        const std::filesystem::path target = std::filesystem::path(targetText).lexically_normal();
        const auto extension = Lower(target.extension().wstring());
        const bool isPng = extension == L".png";
        const bool isJpeg = extension == L".jpg" || extension == L".jpeg";
        const bool isTiff = extension == L".tif" || extension == L".tiff";
        const DWORD attributes = GetFileAttributesW(target.c_str());
        const DWORD attributeError = attributes == INVALID_FILE_ATTRIBUTES
            ? GetLastError() : ERROR_SUCCESS;
        const bool targetMissing = attributes == INVALID_FILE_ATTRIBUTES &&
            (attributeError == ERROR_FILE_NOT_FOUND || attributeError == ERROR_PATH_NOT_FOUND);
        if (root.empty() || target.empty() ||
            !_wcsicmp(root.c_str(), target.c_str()) ||
            !PsdControlledPathInRoot(target, root) ||
            (!isPng && !isJpeg && !isTiff) || !targetMissing) {
            PsdSaveMessageBox(
                g_hwnd,
                L"受控 PSD 渲染导出目标必须是根目录内尚不存在的 PNG/JPEG/TIFF 文件。",
                L"PSD 渲染导出测试配置错误",
                MB_OK | MB_ICONERROR);
            return true;
        }
        filterIndex = isJpeg ? 2u : (isTiff ? 3u : 1u);
        out = target;
        fasticc::AppendDiagnosticLog(
            L"PSD_CONTROLLED_RENDER_EXPORT_TARGET", L"path=" + out.wstring());
    } catch (...) {
        PsdSaveMessageBox(
            g_hwnd,
            L"受控 PSD 渲染导出目标路径无法解析。",
            L"PSD 渲染导出测试配置错误",
            MB_OK | MB_ICONERROR);
    }
    return true;
}

void NotifyQuickEditSaved(bool originalFile) {
    if (g_parentHwnd && IsWindow(g_parentHwnd)) {
        PostMessageW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditSaved,
                     static_cast<WPARAM>(g_sessionGeneration), originalFile ? 1 : 0);
    }
}

void RenderAsImageAndEdit() {
    if (!g_doc || !g_parentHwnd || !PsdCanMutate()) return;
    FinishPsdImageInteraction();
    if (g_textEditPending) {
        MessageBoxW(g_hwnd, L"请先确定或取消当前文字修改。", L"PSD 编辑", MB_OK | MB_ICONINFORMATION);
        return;
    }
    try {
        std::string note;
        auto full = NativeImagePreviewBase(note);
        if (!full) throw std::runtime_error("Cannot build flattened PSD preview: " + note);
        if (!CompositeImageEditsInto(*full))
            throw std::runtime_error(WideToUtf8(g_imageStackApproxNote));
        wchar_t tempDir[MAX_PATH + 2]{};
        if (!GetTempPathW(static_cast<DWORD>(std::size(tempDir)), tempDir))
            throw std::runtime_error("Cannot resolve temporary folder.");
        std::filesystem::path dir = std::filesystem::path(tempDir) / L"Qiewer" / L"PsdRender";
        std::filesystem::create_directories(dir);
        std::filesystem::path src(g_openPath);
        std::filesystem::path out = dir / (src.stem().wstring() + L"_" +
            std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()) + L".png");
        if (full->alpha.size() == static_cast<size_t>(full->width) * full->height) {
            SaveRgbaImageWic(out, full->rgb, full->alpha, full->width, full->height);
        } else {
            SaveRgbImageWic(out, full->rgb, full->width, full->height);
        }
        HWND parent = g_parentHwnd;
        const std::uint64_t generation = g_sessionGeneration;
        auto* path = new std::wstring(out.wstring());
        g_forceClose = true;
        DestroyWindow(g_hwnd);
        if (!PostMessageW(parent, qiewer::psdedit::kMessageQuickEditRenderAsImage,
                          static_cast<WPARAM>(generation), reinterpret_cast<LPARAM>(path))) {
            delete path;
        }
    } catch (const std::exception& e) {
        MessageBoxW(g_hwnd, (L"渲染为图片失败：\n" + Utf8ToWide(e.what())).c_str(),
                    L"PSD 编辑", MB_OK | MB_ICONERROR);
    }
}

std::filesystem::path TransactionTempPath(const std::filesystem::path& target) {
    const std::wstring stem = target.stem().wstring();
    const std::wstring ext = target.extension().wstring();
    const std::wstring unique = L"." + stem + L".qiewer-psdedit-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + ext;
    return target.parent_path() / unique;
}

void SaveDocument() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    StoreCurrentImageEdits();
    StoreCurrentLayerEdits();
    if (!g_doc || !ValidateFontsBeforeSave()) return;

    wchar_t fileBuf[32768]{};
    std::wstring controlledTarget;
    const bool controlledSaveAs = ReadControlledSaveAsTarget(controlledTarget);
    if (controlledSaveAs) {
        // ReadControlledSaveAsTarget intentionally returns true even for a
        // rejected test configuration, after showing the captured diagnostic
        // dialog. Keep the production file dialog unreachable in that case.
        if (controlledTarget.empty()) return;
        if (controlledTarget.size() >= std::size(fileBuf)) return;
        wcsncpy_s(fileBuf, controlledTarget.c_str(), _TRUNCATE);
    } else {
        const std::wstring initial = DefaultSavePath();
        wcsncpy_s(fileBuf, initial.c_str(), _TRUNCATE);
        const wchar_t* filter =
            L"Photoshop 文件 (*.psd;*.psb)\0*.psd;*.psb\0"
            L"所有文件 (*.*)\0*.*\0\0";
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = filter;
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        ofn.lpstrDefExt = L"psd";
        if (!GetSaveFileNameW(&ofn)) return;
    }

    const std::filesystem::path target(fileBuf);
    const DWORD targetAttributes = GetFileAttributesW(target.c_str());
    const DWORD targetError = targetAttributes == INVALID_FILE_ATTRIBUTES
        ? GetLastError() : ERROR_SUCCESS;
    // "Save Copy" cannot silently become a second overwrite operation. An
    // existing path includes the original PSD and its hardlink aliases.
    if (targetAttributes != INVALID_FILE_ATTRIBUTES ||
        (targetError != ERROR_FILE_NOT_FOUND && targetError != ERROR_PATH_NOT_FOUND)) {
        PsdSaveMessageBox(g_hwnd,
            L"保存副本不能安全覆盖已有文件。请选择一个尚未使用的新文件名。",
            L"PSD 保存目标冲突", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::filesystem::path temp = TransactionTempPath(target);
    const auto metricsContext = CurrentPsdMetricsContextWithBytes(
        g_psdOpenGeneration.load(std::memory_order_relaxed), g_selectedLayer, 0);
    fasticc::PerformanceStage savePhase = fasticc::PerformanceStage::PsdSaveTotal;
    PsdFileVersion ownedStageVersion{};
    try {
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveTotal, metricsContext);
            const auto saved = g_doc->saveAs(temp.wstring());
            ownedStageVersion = PsdVersionFromCommittedIdentity(saved.stagedIdentity);
        }
        if (!ownedStageVersion.valid || !PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion))
            throw std::runtime_error("PSD creator stage identity unavailable or changed.");
        std::error_code metricsFileSizeError;
        const auto metricsBytes = std::filesystem::file_size(temp, metricsFileSizeError);
        const auto verifyContext = CurrentPsdMetricsContextWithBytes(
            g_psdOpenGeneration.load(std::memory_order_relaxed),
            g_selectedLayer,
            metricsFileSizeError ? 0u : static_cast<std::uint64_t>(metricsBytes));
        savePhase = fasticc::PerformanceStage::PsdSaveVerify;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveVerify, verifyContext);
            auto verify = psdtext::Document::load(temp);
            if (verify.width() != g_doc->documentWidth() ||
                verify.height() != g_doc->documentHeight() ||
                verify.layerRecordCount() != g_doc->rawLayerCount()) {
                // Preserve uncertain staging objects; never delete a path that may have been reclaimed.
                throw std::runtime_error("Saved PSD copy structure verification failed.");
            }
        }
        savePhase = fasticc::PerformanceStage::PsdSavePublish;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSavePublish, verifyContext);
            // A non-replacing rename is the publication. The filename can be
            // claimed while serialization runs, but can never be overwritten.
            // Use the version captured immediately after our serialization,
            // not a newly accepted object that may have claimed the stage path.
            if (!PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion))
                throw std::runtime_error("PSD copy staging object changed during verification.");
            const auto expectedStaged = PsdVersionAsFileIdentity(ownedStageVersion);
            const auto published = fasticc::FileCommitTransaction::PublishNew(
                temp.wstring(), target.wstring(), &expectedStaged);
            if (!published.committed || !published.committedIdentity.hasStableFileId) {
                throw std::runtime_error("PSD copy publish was rejected, Win32 error " +
                    std::to_string(published.errorCode));
            }
        }
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, fileBuf, nullptr);
        // The host receives the existing nonmodal save notification. Do not
        // add a second blocking success dialog after publication.
        if (g_controlledSaveSequenceActive) {
            fasticc::AppendDiagnosticLog(
                L"PSD_CONTROLLED_SAVE_COPY", L"path=" + target.wstring());
        }
        NotifyQuickEditSaved(false);
    } catch (const std::exception& e) {
        EmitPsdMetricsOutcome(savePhase, metricsContext, L"failed");
        // Only an actual, verified staging object may be deleted.
        // Uncertain publication keeps both its recovery record and stage.
        if (savePhase != fasticc::PerformanceStage::PsdSavePublish &&
            ownedStageVersion.valid) {
            const auto ownedIdentity = PsdVersionAsFileIdentity(ownedStageVersion);
            fasticc::FileCommitTransaction::DeleteOwnedFile(temp.wstring(), ownedIdentity);
        }
        fasticc::AppendDiagnosticLog(L"PSD_RECOVERY",
            L"PSD save did not finish; inspect stage if present: " + temp.wstring());
        PsdSaveMessageBox(g_hwnd, (L"保存副本失败：\n" + Utf8ToWide(e.what())).c_str(),
                    L"PSD 编辑", MB_OK | MB_ICONERROR);
    }
}

void SaveOriginalDocument() {
    if (!PsdCanMutate()) return;
    FinishPsdImageInteraction();
    StoreCurrentImageEdits();
    StoreCurrentLayerEdits();
    if (!g_doc || g_openPath.empty() || !ValidateFontsBeforeSave()) return;
    if (!PsdSourceStillAtVersion(g_openPath, g_openVersion)) {
        PsdSaveMessageBox(g_hwnd,
            L"原 PSD 已被其他程序修改或替换。未覆盖外部修改，请使用“保存副本”保留当前编辑。",
            L"PSD 保存冲突", MB_OK | MB_ICONWARNING);
        return;
    }
    if (!fasticc::SameFileIdentity(g_openIdentity,
            fasticc::QueryFileIdentity(g_openPath, false))) {
        PsdSaveMessageBox(g_hwnd,
            L"原 PSD 文件身份已变化。未覆盖外部修改，请使用保存副本保留当前编辑。",
            L"PSD 保存冲突", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::filesystem::path target(g_openPath);
    const std::filesystem::path temp = TransactionTempPath(target);
    const auto metricsContext = CurrentPsdMetricsContextWithBytes(
        g_psdOpenGeneration.load(std::memory_order_relaxed), g_selectedLayer, 0);
    fasticc::PerformanceStage savePhase = fasticc::PerformanceStage::PsdSaveTotal;
    PsdFileVersion ownedStageVersion{};
    try {
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveTotal, metricsContext);
            const auto saved = g_doc->saveAs(temp.wstring());
            ownedStageVersion = PsdVersionFromCommittedIdentity(saved.stagedIdentity);
        }
        if (!ownedStageVersion.valid || !PsdSourceStillAtVersion(temp.wstring(), ownedStageVersion))
            throw std::runtime_error("PSD creator stage identity unavailable or changed.");
        std::error_code metricsFileSizeError;
        const auto metricsBytes = std::filesystem::file_size(temp, metricsFileSizeError);
        const auto verifyContext = CurrentPsdMetricsContextWithBytes(
            g_psdOpenGeneration.load(std::memory_order_relaxed),
            g_selectedLayer,
            metricsFileSizeError ? 0u : static_cast<std::uint64_t>(metricsBytes));
        savePhase = fasticc::PerformanceStage::PsdSaveVerify;
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSaveVerify, verifyContext);
            // Re-open before replacement so a serialization failure never touches
            // the original Qiewer file.
            auto verify = psdtext::Document::load(temp);
            if (verify.width() != g_doc->documentWidth() ||
                verify.height() != g_doc->documentHeight() ||
                verify.layerRecordCount() != g_doc->rawLayerCount()) {
                throw std::runtime_error("Saved PSD structure verification failed.");
            }
        }
        const PsdFileVersion preparedVersion = ownedStageVersion;
        if (!PsdSourceStillAtVersion(temp.wstring(), preparedVersion))
            throw std::runtime_error("PSD stage changed after serialization.");
        savePhase = fasticc::PerformanceStage::PsdSavePublish;
        const auto sourceExpected = g_openIdentity;
        const auto stageExpected = PsdVersionAsFileIdentity(preparedVersion);
        fasticc::FileCommitPublishResult published{};
        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::PsdSavePublish, verifyContext);
            // Source and staged identities stay bound to held DELETE handles
            // across two no-overwrite renames. A new filename occupant can
            // never be overwritten by a late ReplaceFileW / MoveFileExW retry.
            published = fasticc::FileCommitTransaction::ReplaceSource(
                g_openPath, temp.wstring(), &sourceExpected, false, &stageExpected);
            if (!published.committed) {
                // A failed multi-step publication can leave the original in
                // its durable .recovery path. Show the transaction's precise
                // recovery instructions, not only a generic Win32 error code.
                EmitPsdMetricsOutcome(savePhase, metricsContext, L"failed");
                const std::wstring failure = published.error.empty()
                    ? L"PSD 原件提交失败；暂存副本已保留，请核对文件位置。"
                    : published.error;
                fasticc::AppendDiagnosticLog(L"PSD_RECOVERY", failure);
                PsdSaveMessageBox(g_hwnd, failure.c_str(),
                    L"PSD 保存与恢复状态", MB_OK | MB_ICONERROR);
                return;
            }
        }
        PsdFileVersion committedVersion =
            PsdVersionFromCommittedIdentity(published.committedIdentity);
        if (!committedVersion.valid ||
            committedVersion.fileId != preparedVersion.fileId ||
            committedVersion.volumeSerial != preparedVersion.volumeSerial) {
            // Do not adopt a fresh pathname identity as the next Ctrl+S
            // authorization. Keep the active edit session dirty.
            throw std::runtime_error("PSD committed object identity unconfirmed; keep edits.");
        }
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, target.c_str(), nullptr);
        g_openVersion = committedVersion;
        g_openIdentity = published.committedIdentity;
        // Our own confirmed publication preserves stack order; carry the
        // presentation configuration to the newly admitted file version.
        if (g_layerViewPreferencesDirty || !g_layerAliases.empty() || !g_quickTargetOverrides.empty()) {
            g_layerViewPreferencesDirty = true;
            SaveLayerViewPreferences();
        }
        if (!published.error.empty()) {
            fasticc::AppendDiagnosticLog(L"PSD_RECOVERY", published.error);
            PsdSaveMessageBox(g_hwnd, published.error.c_str(),
                L"PSD 恢复件需要检查", MB_OK | MB_ICONWARNING);
        }
        NotifyQuickEditSaved(true);
        // Save is a checkpoint, not the end of the edit session. History and
        // the immutable source baseline remain alive so Undo/Redo can cross the
        // save point without re-applying edits to already-flattened pixels.
        g_savedRevision = g_currentRevision;
        UpdateDirtyStatus();
    } catch (const std::exception& e) {
        EmitPsdMetricsOutcome(savePhase, metricsContext, L"failed");
        // Only an actual, verified staging object may be deleted.
        // Uncertain publication keeps both its recovery record and stage.
        if (savePhase != fasticc::PerformanceStage::PsdSavePublish &&
            ownedStageVersion.valid) {
            const auto ownedIdentity = PsdVersionAsFileIdentity(ownedStageVersion);
            fasticc::FileCommitTransaction::DeleteOwnedFile(temp.wstring(), ownedIdentity);
        }
        fasticc::AppendDiagnosticLog(L"PSD_RECOVERY",
            L"PSD save did not finish; inspect stage if present: " + temp.wstring());
        PsdSaveMessageBox(g_hwnd, (L"保存原 PSD 失败或发布结果未确认；磁盘可能已变化，请核对并保留当前编辑：\n" + Utf8ToWide(e.what())).c_str(),
                    L"PSD 编辑", MB_OK | MB_ICONERROR);
    }
}

void OnFontSelectionChanged() {
    if (g_loadingUi || !g_doc || g_selectedLayer < 0) return;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdTextInput,
        CurrentPsdMetricsContext(
            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));

    int sel = static_cast<int>(SendMessageW(g_fontCombo, CB_GETCURSEL, 0, 0));
    if (sel < 0) return;
    LRESULT data = SendMessageW(g_fontCombo, CB_GETITEMDATA, sel, 0);
    if (data < 0 || static_cast<size_t>(data) >= g_fonts.size()) return;
    if (!BeginPendingTextEdit()) return;

    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    const auto& chosen = g_fonts[static_cast<size_t>(data)].postscript;
    g_recentFontPs.erase(std::remove_if(g_recentFontPs.begin(), g_recentFontPs.end(),
        [&](const std::wstring& value) { return _wcsicmp(value.c_str(), chosen.c_str()) == 0; }),
        g_recentFontPs.end());
    g_recentFontPs.insert(g_recentFontPs.begin(), chosen);
    if (g_recentFontPs.size() > 12) g_recentFontPs.resize(12);

    bool sameAsOnlyOriginal =
        li.originalFonts.size() == 1 &&
        IsSameInstalledFontIdentity(li.originalFonts[0], chosen);

    if (sameAsOnlyOriginal) {
        // Preserve the exact PSD font metadata spelling/resource index.
        // Do not rewrite it merely because DirectWrite exposes an alias.
        li.chosenFontPs.reset();
        li.fontChanged = false;
    } else {
        li.chosenFontPs = chosen;
        li.fontChanged = true;
    }
    RecomputeTextLayerDirty(li);
    UpdateFontStatusForLayer(li);
    RefreshUnifiedLayerRow(UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
    UpdateDirtyStatus();
    RefreshTextOverflowWarningUi();
    ScheduleExactPreviewAsync();
}

UINT PsdWorkspaceDpi(HWND hwnd) noexcept {
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96u;
    return dpi == 0u ? 96u : dpi;
}

int PsdUiPx(HWND hwnd, int logical) noexcept {
    return MulDiv(logical, static_cast<int>(PsdWorkspaceDpi(hwnd)), 96);
}

void InvalidateOwnerDrawButton(HWND button) noexcept {
    if (button && IsWindow(button)) InvalidateRect(button, nullptr, FALSE);
}

void SetHoveredOwnerDrawButton(HWND button) noexcept {
    if (g_hoveredOwnerDrawButton == button) return;
    const HWND previous = g_hoveredOwnerDrawButton;
    g_hoveredOwnerDrawButton = button;
    InvalidateOwnerDrawButton(previous);
    InvalidateOwnerDrawButton(button);
}

LRESULT CALLBACK OwnerDrawButtonHoverSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_LBUTTONUP) &&
        g_popupToggleGuard.HandleButtonMouseMessage(hwnd, msg)) {
        return 0;
    }
    switch (msg) {
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            SetHoveredOwnerDrawButton(hwnd);
            break;
        }
        case WM_MOUSELEAVE:
            if (g_hoveredOwnerDrawButton == hwnd) SetHoveredOwnerDrawButton(nullptr);
            break;
        case WM_NCDESTROY:
            if (g_hoveredOwnerDrawButton == hwnd) SetHoveredOwnerDrawButton(nullptr);
            RemoveWindowSubclass(hwnd, OwnerDrawButtonHoverSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void TrackOwnerDrawButton(HWND button) noexcept {
    if (button) SetWindowSubclass(button, OwnerDrawButtonHoverSubclassProc,
                                  kOwnerDrawButtonHoverSubclassId, 0);
}

void RecreatePsdUiFont(HWND hwnd) {
    const int fontHeight = -std::max(12, PsdUiPx(hwnd, qiewer::editorshell::kBodyFontLogicalPx));
    HFONT replacement = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (!replacement) return;
    HFONT previous = g_uiFont;
    g_uiFont = replacement;
    EnumChildWindows(hwnd, [](HWND child, LPARAM fontParam) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(fontParam), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(g_uiFont));
    if (previous) DeleteObject(previous);
}


void SetWorkspaceTool(PsdWorkspaceTool tool) {
    if (tool == g_workspaceTool) return;
    if (g_textEditPending && tool != PsdWorkspaceTool::Text) {
        SetFocus(g_textEdit);
        return;
    }
    FinishPsdImageInteraction();
    g_propertyScroll = 0;
    g_workspaceTool = tool;
    if (tool == PsdWorkspaceTool::Batch) PopulateBatchList();
    const BOOL batchReady = (tool == PsdWorkspaceTool::Batch && PsdCanMutate()) ? TRUE : FALSE;
    for (HWND control : {g_batchSearchEdit, g_batchFilterCombo, g_batchNewContentEdit,
                         g_batchStageButton, g_batchCancelButton, g_batchConfirmButton,
                         g_batchList}) {
        if (control) EnableWindow(control, batchReady);
    }
    if (g_batchChooseImageButton) {
        const auto selectedBatch = SelectedBatchRef();
        EnableWindow(g_batchChooseImageButton,
            batchReady && selectedBatch && selectedBatch->first == UnifiedLayerKind::Image);
    }
    if (tool == PsdWorkspaceTool::Text && g_editorMode != 0) {
        const auto selected = CurrentUnifiedSelectionRef();
        if (selected && selected->kind == UnifiedLayerKind::Text) {
            SetEditorMode(0);
            LoadLayerIntoUi(static_cast<int>(selected->sourceIndex));
        }
    } else if ((tool == PsdWorkspaceTool::ImageReplace || tool == PsdWorkspaceTool::Transform) &&
               g_editorMode != 1) {
        const auto selected = CurrentUnifiedSelectionRef();
        if (selected && selected->kind == UnifiedLayerKind::Image) {
            SetEditorMode(1);
            LoadImageLayerIntoUi(static_cast<int>(selected->sourceIndex));
        }
    }
    Layout(g_hwnd);
    // Layout repaints the preview/chrome and the affected child controls. Do not
    // invalidate the full workspace on a tool switch: that erased canvas causes
    // the visible whole-window flash on rapid PSD editing clicks.
}

void RunPsdLayerRowAction(const UnifiedLayerRef& ref, PsdLayerRowAction action) {
    if (!g_doc || action == PsdLayerRowAction::None) return;
    const std::wstring disabled = PsdLayerActionDisabledReason(ref, action);
    if (!disabled.empty()) {
        SetPsdOperationStatus(disabled);
        return;
    }
    if (action == PsdLayerRowAction::EditContent) {
        SetWorkspaceTool(PsdWorkspaceTool::Text);
        if (g_selectedLayer == static_cast<int>(ref.sourceIndex) && g_textEdit) SetFocus(g_textEdit);
        return;
    }
    if (action == PsdLayerRowAction::ReplaceContent || action == PsdLayerRowAction::ReplaceSource) {
        SetWorkspaceTool(PsdWorkspaceTool::ImageReplace);
        if (g_selectedImageLayer == static_cast<int>(ref.sourceIndex)) ChooseReplacementImage();
        return;
    }
    if (action == PsdLayerRowAction::Move) {
        SetWorkspaceTool(PsdWorkspaceTool::SelectMove);
        if (g_imagePreview) SetFocus(g_imagePreview);
        SetPsdOperationStatus(g_clippingMoveMode == PsdClippingMoveMode::Linked
            ? L"移动模式：拖动选中图层或使用方向键；关联移动将同时移动可变换的剪贴子图层。"
            : L"移动模式：拖动选中图层或使用方向键；剪贴子图层保持独立坐标。");
        return;
    }
    if (action == PsdLayerRowAction::Scale) {
        SetWorkspaceTool(PsdWorkspaceTool::ImageReplace);
        if (g_imageScaleTrack) SetFocus(g_imageScaleTrack);
        SetPsdOperationStatus(L"可在下方属性区使用缩放滑轨或数值调整图层；滚轮只缩放画布。");
        return;
    }
    if (action == PsdLayerRowAction::Reset) {
        if (ref.kind == UnifiedLayerKind::Text) {
            if (g_textEditPending) ConfirmPendingTextEdit();
            if (!g_doc || g_selectedLayer != static_cast<int>(ref.sourceIndex)) return;
            auto baseline = SnapshotPsdDocument(static_cast<int>(ref.sourceIndex));
            if (!baseline) return;
            auto& li = g_doc->info(ref.sourceIndex);
            li.translationX = 0;
            li.translationY = 0;
            li.dirty = li.nameChanged || HasVisualTextChange(li);
            if (CommitOperationFromBaseline(std::move(baseline), L"复位文字位置")) {
                LoadLayerIntoUi(static_cast<int>(ref.sourceIndex));
                ScheduleExactPreviewAsync();
            } else {
                LoadLayerIntoUi(static_cast<int>(ref.sourceIndex));
            }
            UpdateDirtyStatus();
        } else if (ref.kind == UnifiedLayerKind::Image &&
                   g_selectedImageLayer == static_cast<int>(ref.sourceIndex)) {
            ResetCurrentImageTransform();
        }
        return;
    }
    if (action == PsdLayerRowAction::Import) {
        SetPsdOperationStatus(disabled);
    }
}

LRESULT CALLBACK LayerListSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    switch (msg) {
        case WM_LBUTTONDOWN: {
            if (!g_doc || g_textEditPending) break;
            const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam);
            if (HIWORD(hit)) break;
            const int row = static_cast<int>(LOWORD(hit));
            const int selected = static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0));
            if (row < 0 || row != selected || static_cast<size_t>(row) >= g_unifiedLayers.size()) break;
            RECT item{};
            if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(row),
                    reinterpret_cast<LPARAM>(&item)) == LB_ERR) break;
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const auto hits = BuildPsdLayerRowActionHits(g_unifiedLayers[static_cast<size_t>(row)], item);
            for (const auto& button : hits) {
                if (!PtInRect(&button.rect, point)) continue;
                if (button.enabled) RunPsdLayerRowAction(g_unifiedLayers[static_cast<size_t>(row)], button.action);
                else SetPsdOperationStatus(button.reason);
                return 0;
            }
            break;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT point{};
                if (GetCursorPos(&point) && ScreenToClient(hwnd, &point)) {
                    const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y));
                    const int row = HIWORD(hit) ? -1 : static_cast<int>(LOWORD(hit));
                    if (row >= 0 && row == static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0)) &&
                        static_cast<size_t>(row) < g_unifiedLayers.size()) {
                        RECT item{};
                        if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(row),
                                reinterpret_cast<LPARAM>(&item)) != LB_ERR) {
                            for (const auto& button : BuildPsdLayerRowActionHits(
                                     g_unifiedLayers[static_cast<size_t>(row)], item)) {
                                if (PtInRect(&button.rect, point)) {
                                    SetCursor(LoadCursorW(nullptr, button.enabled ? IDC_HAND : IDC_ARROW));
                                    return TRUE;
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, LayerListSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool ScrollPropertyWheel(WPARAM wParam, LPARAM lParam) {
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (!g_hwnd || !g_propertyScrollBar || g_propertyScrollMaximum <= 0 ||
        !(GetWindowLongPtrW(g_propertyScrollBar, GWL_STYLE) & WS_VISIBLE)) return false;
    ScreenToClient(g_hwnd, &point);
    if (!PtInRect(&g_rightPropertiesRect, point)) return false;
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (!delta) return false;
    // Reuse the Inspector's native scroll command and logical row step. A
    // wheel over panel chrome must never scale the selected document image.
    const int steps = std::max(1, std::abs(delta) / WHEEL_DELTA);
    for (int i = 0; i < steps; ++i) {
        SendMessageW(g_hwnd, WM_VSCROLL,
            delta > 0 ? SB_LINEUP : SB_LINEDOWN,
            reinterpret_cast<LPARAM>(g_propertyScrollBar));
    }
    return true;
}

void Layout(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int clientW = std::max(1, static_cast<int>(rc.right - rc.left));
    const int clientH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    const UINT dpi = PsdWorkspaceDpi(hwnd);
    const auto px = [dpi](int logical) noexcept {
        return MulDiv(logical, static_cast<int>(dpi), 96);
    };
    const auto makeRect = [&px](int left, int top, int right, int bottom) noexcept {
        return RECT{px(left), px(top), px(right), px(bottom)};
    };
    HDWP deferred = BeginDeferWindowPos(64);
    const auto move = [&px, &deferred](HWND control, int x, int y, int width, int height, BOOL) {
        if (!control) return;
        const int pxX = px(x), pxY = px(y);
        const int pxW = std::max(1, px(width)), pxH = std::max(1, px(height));
        if (deferred) {
            deferred = DeferWindowPos(deferred, control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        } else {
            SetWindowPos(control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        }
    };
    std::vector<std::pair<HWND, bool>> visibilityChanges;
    const auto setVisible = [&visibilityChanges](HWND control, bool visible) {
        if (!control) return;
        for (auto& change : visibilityChanges) {
            if (change.first == control) {
                change.second = visible;
                return;
            }
        }
        visibilityChanges.emplace_back(control, visible);
    };
    // All editor layout math is authored in the same 96-DPI logical units as
    // Qiewer's main toolbar, then converted exactly once at the HWND boundary.
    // This prevents the PSD workspace from collapsing into tiny controls on 4K/
    // 150-250% displays while keeping the host image rectangle in device pixels.
    const int w = std::max(1, MulDiv(clientW, 96, static_cast<int>(dpi)));
    const int h = std::max(1, MulDiv(clientH, 96, static_cast<int>(dpi)));
    const RECT oldLeftPanelRect = g_leftPanelRect;
    const RECT oldTopPanelRect = g_topPanelRect;
    const RECT oldRightPanelRect = g_rightPanelRect;
    const RECT oldBottomPanelRect = g_bottomPanelRect;
    const RECT oldBatchPanelRect = g_batchPanelRect;
    const RECT oldCanvasRect = g_canvasRect;
    // Panel chrome is painted atomically by the preview surface. The legacy
    // STATIC helper windows stay hidden for the entire layout pass so they can
    // never flash above/below the preview during WM_SIZE/WM_DPICHANGED.
    for (HWND panel : {g_leftPanelBg, g_topPanelBg, g_rightPanelBg, g_bottomPanelBg, g_batchPanelBg}) {
        if (panel) setVisible(panel, false);
    }
    const int margin = qiewer::editorshell::kMargin;
    const int toolW = qiewer::editorshell::kRailWidth;
    const int toolButtonH = qiewer::editorshell::kToolButtonHeight;
    const int toolGap = qiewer::editorshell::kControlGap;
    const int bottomH = qiewer::editorshell::kBottomPanelHeight;
    const int bottomY = std::max(0, h - bottomH);
    const int rightW = std::min(qiewer::editorshell::kInspectorWidth,
        std::max(220, w - toolW - 1));
    if (g_layerList) SendMessageW(g_layerList, LB_SETITEMHEIGHT, 0,
        static_cast<LPARAM>(px(78)));
    const int canvasLeft = toolW;
    const int rightX = std::max(canvasLeft + 1, w - rightW);
    const int canvasRight = rightX;
    const int rightTop = 0;
    const auto split = qiewer::editorshell::BuildInspectorSplit(RECT{rightX,rightTop,rightX+rightW,bottomY},
        g_historyHeight,g_historyCollapsed);
    g_inspectorSplit = {makeRect(split.upper.left,split.upper.top,split.upper.right,split.upper.bottom),
        makeRect(split.divider.left,split.divider.top,split.divider.right,split.divider.bottom),
        makeRect(split.header.left,split.header.top,split.header.right,split.header.bottom),
        makeRect(split.history.left,split.history.top,split.history.right,split.history.bottom)};
    const int rightBottom = split.upper.bottom;
    const int rightH = std::max(1,rightBottom-rightTop);
    g_canvasRect = makeRect(canvasLeft, 0, canvasRight, bottomY);
    const bool batch = g_workspaceTool == PsdWorkspaceTool::Batch;

    // The PSD preview remains the same full Qiewer surface. The docked shell is
    // painted by that surface while the hollow middle retains the document
    // viewport; entering PSD edit does not create a second top-level owner.
    bool previewResized = false;
    if (g_imagePreview) {
        RECT previewClient{};
        if (!GetClientRect(g_imagePreview, &previewClient) ||
            previewClient.right != clientW || previewClient.bottom != clientH) {
            SetWindowPos(g_imagePreview, nullptr, 0, 0, clientW, clientH,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
            previewResized = true;
        }
        // The preview is the single backing surface for canvas + panel chrome.
        // Pin its z-order once per workspace creation; all later Layout() calls
        // preserve that order instead of forcing a z-order transaction on every
        // tool click/resize.
        if (!g_imagePreviewZOrderInitialized) {
            SetWindowPos(g_imagePreview, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOREDRAW);
            g_imagePreviewZOrderInitialized = true;
        }
    }

    const int leftX = 0;
    const int leftY = 0;
    g_leftPanelRect = makeRect(leftX, leftY, leftX + toolW, bottomY);
    HWND tools[] = {g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton,
                    g_toolTransformButton, g_toolBatchButton};
    int ty = 5;
    for (HWND tool : tools) {
        move(tool, leftX + 6, ty, toolW - 12, toolButtonH, TRUE);
        ty += toolButtonH + toolGap;
    }

    // Right Layers panel is the fixed inspector dock. Batch content may hide
    // its controls, but the shell remains flush with the right edge through the
    // footer so the image viewport never grows underneath it.
    g_rightPanelRect = makeRect(rightX, rightTop, rightX + rightW, bottomY);
    const int rp = 12;
    move(g_layerSearchEdit, rightX + rp, rightTop + rp, rightW - rp * 2, 30, TRUE);
    const int layersH = std::max(130, rightH * 2 / 5);
    const int layerListH = std::max(36, layersH - 90);
    const int filterW = std::max(40, rightW - rp * 2 - 70);
    move(g_layerViewFilter, rightX + rp, rightTop + 46, filterW, 200, TRUE);
    move(g_layerTargetMenu, rightX + rp + filterW + 4, rightTop + 46, 66, 30, TRUE);
    setVisible(g_layerViewFilter, !batch);
    setVisible(g_layerTargetMenu, !batch);
    g_rightLayersRect = batch ? RECT{} : makeRect(rightX, rightTop, rightX + rightW, rightTop + layersH);
    const int propertiesTop = rightTop + layersH + 8;
    g_rightPropertiesRect = batch ? RECT{} : makeRect(rightX, propertiesTop, rightX + rightW, rightBottom);
    move(g_layerList, rightX + rp, rightTop + 82, rightW - rp * 2, layerListH, TRUE);
    setVisible(g_layerSearchEdit, !batch);
    setVisible(g_layerList, !batch);
    for (HWND control : {g_textContentLabel, g_textEdit, g_textCancelButton, g_textConfirmButton}) setVisible(control, false);

    // Batch options remain an optional overlay inside the hollow center. They
    // are sized from the middle region so they never claim the fixed rails.
    constexpr int topH = qiewer::editorshell::kTopPanelHeight;
    int preferredTopW = 0;
    switch (g_workspaceTool) {
        case PsdWorkspaceTool::Text: preferredTopW = 620; break;
        case PsdWorkspaceTool::ImageReplace: preferredTopW = 780; break;
        case PsdWorkspaceTool::Transform: preferredTopW = 610; break;
        case PsdWorkspaceTool::Batch: preferredTopW = 420; break;
        default: preferredTopW = 0; break;
    }
    const int availableTopW = std::max(0, canvasRight - canvasLeft - margin * 2);
    const int topW = std::min(preferredTopW, availableTopW);
    const bool showTop = topW >= 320 && batch;
    const int topX = canvasLeft + std::max(margin, (canvasRight - canvasLeft - topW) / 2);
    const int topY = margin;
    g_topPanelRect = showTop ? makeRect(topX, topY, topX + topW, topY + topH) : RECT{};

    // Hide every option control first, then expose the active tool's compact set.
    for (HWND hnd : {g_textNameLabel, g_layerNameEdit, g_textFontLabel, g_fontCombo, g_fontSizeLabel,
                     g_fontSizeMinusButton, g_fontSizeEdit, g_fontSizePlusButton, g_textColorButton,
                     g_textAlignCombo, g_imageNameLabel, g_imageNameEdit, g_imageReplaceLabel, g_imagePathEdit,
                     g_imageChooseButton, g_imageFitLabel, g_imageFitCombo, g_imageScaleTrack,
                     g_imageTransformStatus, g_imageResetButton, g_imageOffsetXEdit, g_imageOffsetYEdit,
                     g_imageRotationEdit, g_imageOffsetXLabel, g_imageOffsetYLabel, g_imageRotationLabel,
                     g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                     g_containerXLabel, g_containerYLabel, g_containerWLabel, g_containerHLabel,
                     g_containerRotationLabel, g_layerAliasLabel, g_containerLockButton,
                     g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton,
                     g_containerRestoreButton, g_batchSearchEdit, g_batchFilterCombo}) {
        if (hnd) setVisible(hnd, false);
    }
    if (!g_propertyScrollBar || !IsWindow(g_propertyScrollBar)) {
        g_propertyScrollBar = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PROPERTY_SCROLL)), GetModuleHandleW(nullptr), nullptr);
        // Layout creates this after the preview's one-time HWND_BOTTOM pass.
        // Keep its painted track and its actual mouse target above that surface.
        SetWindowPos(g_propertyScrollBar, HWND_TOP, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    const int propW = std::max(80, rightW - rp * 2 - 18);
    const auto measureLabelH = [&](HWND control, int minH, int maxH) -> int {
        if (!control) return minH;
        const std::wstring text = GetWindowTextString(control);
        if (text.empty()) return minH;
        HDC hdc = GetDC(hwnd);
        if (!hdc) return minH;
        HGDIOBJ oldFont = g_uiFont ? SelectObject(hdc, g_uiFont) : nullptr;
        RECT calc{0, 0, std::max(1, px(propW)), 0};
        DrawTextW(hdc, text.c_str(), -1, &calc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        if (oldFont) SelectObject(hdc, oldFont);
        ReleaseDC(hwnd, hdc);
        const int logicalH = MulDiv(calc.bottom - calc.top, 96, static_cast<int>(dpi)) + 6;
        return std::clamp(logicalH, minH, maxH);
    };
    struct PropertyCell {
        HWND control = nullptr;
        int xOffset = 0;
        int width = 0;
        int yOffset = 0;
        int height = 26;
    };
    struct PropertyRowGroup {
        int height = 26;
        std::vector<PropertyCell> cells;
    };
    std::vector<PropertyRowGroup> layoutGroups;
    std::vector<std::pair<HWND, int>> propertyRows;
    const auto row = [&](HWND control, int height = 26) {
        if (!control) return;
        propertyRows.emplace_back(control, height);
        layoutGroups.push_back(PropertyRowGroup{height, {PropertyCell{control, 0, propW, 0, height}}});
    };
    const auto labeledRow = [&](HWND label, int labelW, HWND field, int height = 26) {
        if (!label && !field) return;
        PropertyRowGroup grp{height, {}};
        const int gap = 6;
        const int lw = std::min(labelW, std::max(24, propW / 2));
        if (label) {
            propertyRows.emplace_back(label, height);
            grp.cells.push_back(PropertyCell{label, 0, lw, 4, std::max(16, height - 6)});
        }
        if (field) {
            propertyRows.emplace_back(field, height);
            grp.cells.push_back(PropertyCell{field, lw + gap, std::max(36, propW - lw - gap), 0, height});
        }
        layoutGroups.push_back(std::move(grp));
    };
    const auto pairLabeledRow = [&](HWND l1, HWND f1, HWND l2, HWND f2, int labelW = 46, int height = 26) {
        PropertyRowGroup grp{height, {}};
        const int colGap = 8;
        const int innerGap = 4;
        const int colW = std::max(60, (propW - colGap) / 2);
        const int lw = std::min(labelW, std::max(24, colW / 2));
        const int fw = std::max(28, colW - lw - innerGap);
        if (l1) { propertyRows.emplace_back(l1, height); grp.cells.push_back(PropertyCell{l1, 0, lw, 4, std::max(16, height - 6)}); }
        if (f1) { propertyRows.emplace_back(f1, height); grp.cells.push_back(PropertyCell{f1, lw + innerGap, fw, 0, height}); }
        const int x2 = colW + colGap;
        if (l2) { propertyRows.emplace_back(l2, height); grp.cells.push_back(PropertyCell{l2, x2, lw, 4, std::max(16, height - 6)}); }
        if (f2) { propertyRows.emplace_back(f2, height); grp.cells.push_back(PropertyCell{f2, x2 + lw + innerGap, std::max(28, propW - x2 - lw - innerGap), 0, height}); }
        layoutGroups.push_back(std::move(grp));
    };
    const auto pairControlsRow = [&](HWND leftCtl, HWND rightCtl, int height = 28, int leftRatioPct = 50) {
        PropertyRowGroup grp{height, {}};
        const int gap = 8;
        const int w1 = std::max(40, (propW - gap) * leftRatioPct / 100);
        const int w2 = std::max(40, propW - gap - w1);
        if (leftCtl) { propertyRows.emplace_back(leftCtl, height); grp.cells.push_back(PropertyCell{leftCtl, 0, w1, 0, height}); }
        if (rightCtl) { propertyRows.emplace_back(rightCtl, height); grp.cells.push_back(PropertyCell{rightCtl, w1 + gap, w2, 0, height}); }
        layoutGroups.push_back(std::move(grp));
    };
    const auto tripleControlsRow = [&](HWND first, HWND second, HWND third, int height = 28) {
        PropertyRowGroup grp{height, {}};
        const int gap = 6;
        const int cellW = std::max(40, (propW - gap * 2) / 3);
        if (first) { propertyRows.emplace_back(first, height); grp.cells.push_back({first, 0, cellW, 0, height}); }
        if (second) { propertyRows.emplace_back(second, height); grp.cells.push_back({second, cellW + gap, cellW, 0, height}); }
        if (third) { propertyRows.emplace_back(third, height); grp.cells.push_back({third, (cellW + gap) * 2, std::max(40, propW - (cellW + gap) * 2), 0, height}); }
        layoutGroups.push_back(std::move(grp));
    };
    setVisible(g_imagePreviewHint, false);
    setVisible(g_layerAliasEdit, false);
    // Keep the editable PSD layer name at the top of the text inspector. At
    // compact heights, transient preview/status and presentation-alias rows
    // must not push this primary field below the initial viewport.
    if (!batch && g_workspaceTool == PsdWorkspaceTool::Text && g_editorMode == 0) {
        row(g_textNameLabel, 18); row(g_layerNameEdit);
    }
    if (!batch && g_imagePreviewSourceNote.find(L"using PSD embedded JPEG thumbnail fallback") != std::wstring::npos)
        row(g_imagePreviewHint, 40);
    if (!batch && g_infoLabel && GetWindowTextLengthW(g_infoLabel) > 0)
        row(g_infoLabel, measureLabelH(g_infoLabel, 20, 96));
    if (!batch && CurrentUnifiedSelectionRef())
        labeledRow(g_layerAliasLabel, 56, g_layerAliasEdit, 24);
    if (!batch && CurrentSelectionHasClippingChildren())
        tripleControlsRow(g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton, 28);
    if (!batch && g_workspaceTool == PsdWorkspaceTool::Text && g_editorMode == 0) {
        row(g_textFontLabel, 18); row(g_fontCombo, 26);
        {
            PropertyRowGroup grp{26, {}};
            const int lw = 38, btnW = 26, gap = 4;
            const int editW = std::max(48, propW - lw - btnW * 2 - gap * 3);
            if (g_fontSizeLabel) { propertyRows.emplace_back(g_fontSizeLabel, 26); grp.cells.push_back({g_fontSizeLabel, 0, lw, 4, 20}); }
            if (g_fontSizeMinusButton) { propertyRows.emplace_back(g_fontSizeMinusButton, 26); grp.cells.push_back({g_fontSizeMinusButton, lw + gap, btnW, 0, 26}); }
            if (g_fontSizeEdit) { propertyRows.emplace_back(g_fontSizeEdit, 26); grp.cells.push_back({g_fontSizeEdit, lw + gap * 2 + btnW, editW, 0, 26}); }
            if (g_fontSizePlusButton) { propertyRows.emplace_back(g_fontSizePlusButton, 26); grp.cells.push_back({g_fontSizePlusButton, lw + gap * 3 + btnW + editW, btnW, 0, 26}); }
            layoutGroups.push_back(std::move(grp));
        }
        pairControlsRow(g_textColorButton, g_textAlignCombo, 28, 36);
        pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
        pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
        row(g_textContentLabel, measureLabelH(g_textContentLabel, 18, 64)); row(g_textEdit, 76);
        row(g_layerFeatureStatus, measureLabelH(g_layerFeatureStatus, 20, 260));
        row(g_fontStatus, measureLabelH(g_fontStatus, 20, 200));
        // Keep the transaction actions last so the Inspector can always scroll
        // to a reachable Confirm/Cancel pair, even with long status messages.
        pairControlsRow(g_textCancelButton, g_textConfirmButton, 28, 50);
    } else if (!batch && g_workspaceTool == PsdWorkspaceTool::ImageReplace && g_editorMode == 1) {
        labeledRow(g_imageNameLabel, 46, g_imageNameEdit, 26);
        row(g_imageChooseButton, 30);
        labeledRow(g_imageFitLabel, 36, g_imageFitCombo, 26);
        row(g_imageTransformStatus, measureLabelH(g_imageTransformStatus, 18, 48));
        row(g_imageScaleTrack, 28);
        pairLabeledRow(g_imageOffsetXLabel, g_imageOffsetXEdit, g_imageOffsetYLabel, g_imageOffsetYEdit, 44, 26);
        {
            PropertyRowGroup grp{26, {}};
            const int lw = 56, btnW = 58, gap = 6;
            const int editW = std::max(44, propW - lw - btnW - gap * 2);
            if (g_imageRotationLabel) { propertyRows.emplace_back(g_imageRotationLabel, 26); grp.cells.push_back({g_imageRotationLabel, 0, lw, 4, 20}); }
            if (g_imageRotationEdit) { propertyRows.emplace_back(g_imageRotationEdit, 26); grp.cells.push_back({g_imageRotationEdit, lw + gap, editW, 0, 26}); }
            if (g_imageResetButton) { propertyRows.emplace_back(g_imageResetButton, 26); grp.cells.push_back({g_imageResetButton, lw + gap * 2 + editW, btnW, 0, 26}); }
            layoutGroups.push_back(std::move(grp));
        }
        row(g_imageStatus, measureLabelH(g_imageStatus, 24, 320));
    } else if (!batch && g_workspaceTool == PsdWorkspaceTool::Transform && g_editorMode == 1) {
        labeledRow(g_imageNameLabel, 46, g_imageNameEdit, 26);
        pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
        pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
        labeledRow(g_containerRotationLabel, 56, g_containerRotationEdit, 26);
        pairControlsRow(g_containerLockButton, g_containerRestoreButton, 28, 50);
        row(g_imageStatus, measureLabelH(g_imageStatus, 24, 320));
    } else if (!batch) {
        if (g_editorMode == 1) {
            labeledRow(g_imageNameLabel, 46, g_imageNameEdit, 26);
            pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
            pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
            row(g_imageStatus, measureLabelH(g_imageStatus, 24, 320));
        } else {
            if (g_editorMode == 0) {
                pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
                pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
            }
            row(g_layerFeatureStatus, measureLabelH(g_layerFeatureStatus, 24, 260));
        }
    }
    for (HWND control : {g_textNameLabel, g_textFontLabel, g_fontSizeLabel, g_imageNameLabel, g_imageNameEdit,
            g_imageStatus, g_layerFeatureStatus, g_fontStatus, g_imageTransformStatus}) setVisible(control, false);
    const int rowGap = 6;
    int propertyContentHeight = 12;
    for (const auto& grp : layoutGroups) propertyContentHeight += grp.height + rowGap;
    const int propertyViewportHeight = std::max(1, rightBottom - propertiesTop - 12);
    g_propertyScrollMaximum = std::max(0, propertyContentHeight - propertyViewportHeight);
    g_propertyScroll = std::clamp(g_propertyScroll, 0, g_propertyScrollMaximum);
    int propertyY = propertiesTop + 6 - g_propertyScroll;
    for (const auto& grp : layoutGroups) {
        const bool fits = propertyY + grp.height > propertiesTop + 2 && propertyY < rightBottom - 2;
        // Combo drop-down height is execution-local native UI; the closed row
        // participates in the same geometry/scroll/focus decision as other fields.
        for (const auto& cell : grp.cells) {
            const bool combo = cell.control == g_fontCombo || cell.control == g_textAlignCombo || cell.control == g_imageFitCombo;
            move(cell.control, rightX + rp + cell.xOffset, propertyY + cell.yOffset,
                 cell.width, combo ? 220 : cell.height, TRUE);
            setVisible(cell.control, fits);
        }
        propertyY += grp.height + rowGap;
    }
    move(g_propertyScrollBar, rightX + rightW - 22, propertiesTop + 4, 14, propertyViewportHeight, TRUE);
    setVisible(g_propertyScrollBar, !batch && g_propertyScrollMaximum > 0);
    SCROLLINFO propertyScrollInfo{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
    propertyScrollInfo.nMin = 0; propertyScrollInfo.nMax = propertyContentHeight - 1;
    propertyScrollInfo.nPage = propertyViewportHeight; propertyScrollInfo.nPos = g_propertyScroll;
    SetScrollInfo(g_propertyScrollBar, SB_CTL, &propertyScrollInfo, TRUE);
    if (showTop) {
        move(g_batchSearchEdit, topX + 12, topY + 11, std::max(140, topW - 154), 28, TRUE); setVisible(g_batchSearchEdit, true);
        move(g_batchFilterCombo, topX + topW - 132, topY + 11, 120, 180, TRUE); setVisible(g_batchFilterCombo, true);
    }

    // Batch owns the content area while active. Keep its overlay inside the
    // hollow middle above the footer; the right inspector remains a fixed dock
    // even while its layer controls are hidden for batch mode.
    const int batchLeft = canvasLeft + margin;
    const int batchW = std::min(920, std::max(1, canvasRight - batchLeft - margin));
    const int batchX = batchLeft;
    const int batchTop = 72;
    const int batchBottomLimit = std::max(batchTop + 260, bottomY - margin - 12);
    const int batchH = std::min(560, std::max(260, batchBottomLimit - batchTop));
    const int batchY = batchTop;
    g_batchPanelRect = batch ? makeRect(batchX, batchY, batchX + batchW, batchY + batchH) : RECT{};
    for (HWND hnd : {g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                     g_batchCancelButton, g_batchConfirmButton}) if (hnd) setVisible(hnd, batch);
    if (batch) {
        const bool compactBatch = batchW < 500;
        const int actionW = compactBatch ? 72 : 92;
        const int actionGap = 6;
        const int listBottomReserve = compactBatch ? 144 : 112;
        move(g_batchList, batchX + 16, batchY + 16, batchW - 32,
             std::max(80, batchH - listBottomReserve), TRUE);
        if (compactBatch) {
            // Two-row footer keeps every batch action reachable without creating
            // negative edit widths on narrow/DPI-scaled windows.
            move(g_batchNewContentEdit, batchX + 16, batchY + batchH - 116,
                 std::max(80, batchW - 32), 30, TRUE);
            int rowX = batchX + 16;
            move(g_batchChooseImageButton, rowX, batchY + batchH - 80, actionW, 30, TRUE); rowX += actionW + actionGap;
            move(g_batchStageButton, rowX, batchY + batchH - 80, actionW, 30, TRUE);
            move(g_batchCancelButton, batchX + batchW - 16 - actionW * 2 - actionGap,
                 batchY + batchH - 44, actionW, 28, TRUE);
            move(g_batchConfirmButton, batchX + batchW - 16 - actionW,
                 batchY + batchH - 44, actionW, 28, TRUE);
        } else {
            move(g_batchNewContentEdit, batchX + 16, batchY + batchH - 84, batchW - 330, 30, TRUE);
            move(g_batchChooseImageButton, batchX + batchW - 306, batchY + batchH - 86, 92, 32, TRUE);
            move(g_batchStageButton, batchX + batchW - 208, batchY + batchH - 86, 92, 32, TRUE);
            move(g_batchCancelButton, batchX + batchW - 208, batchY + batchH - 46, 92, 30, TRUE);
            move(g_batchConfirmButton, batchX + batchW - 110, batchY + batchH - 46, 94, 30, TRUE);
        }
    }

    g_bottomPanelRect = RECT{};
    for (HWND control : {g_renderToImageButton,g_containerAdjustButton,g_containerRemoveButton,
            g_imageExportButton,g_saveButton,g_saveOriginalButton}) setVisible(control,false);
    if (!g_moreCommandsButton || !IsWindow(g_moreCommandsButton)) {
        g_moreCommandsButton=CreateWindowExW(0,L"BUTTON",L"更多",WS_CHILD|BS_OWNERDRAW,
            0,0,0,0,hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_MORE_COMMANDS)),GetModuleHandleW(nullptr),nullptr);
        TrackOwnerDrawButton(g_moreCommandsButton);
        // This control is created after the full-client preview's initial
        // HWND_BOTTOM pass; place it above that surface once at creation.
        SetWindowPos(g_moreCommandsButton,HWND_TOP,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOREDRAW);
    }
    SendMessageW(g_moreCommandsButton,WM_SETFONT,reinterpret_cast<WPARAM>(g_uiFont),FALSE);
    const HWND actions[]{g_undoButton,g_redoButton,g_moreCommandsButton,g_closeButton};
    int actionY=bottomY-8-4*(toolButtonH+toolGap)+toolGap;
    for (HWND control : actions) {
        move(control,6,actionY,toolW-12,toolButtonH,TRUE);
        setVisible(control,actionY>=ty);
        actionY+=toolButtonH+toolGap;
    }
    // The save actions already communicate whether the document is dirty. Keep
    // the internal status HWND for existing state updates, but do not draw a
    // detached second strip above the session toolbar.
    setVisible(g_dirtyStatus, false);

    if (deferred) EndDeferWindowPos(deferred);
    bool childVisibilityChanged = false;
    for (const auto& [control, visible] : visibilityChanges) {
        // Compare the child's own layout state even when its workspace is
        // deferred/hidden. Ancestor visibility must not leave retired fields
        // visible or focused when the workspace is shown again.
        if (!control || (((GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0) == visible)) continue;
        childVisibilityChanged = true;
        if (!visible && GetFocus() == control) SetFocus(hwnd);
        ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
    }

    // Keep obsolete form controls absent from the unified surface.
    for (HWND obsolete : {g_pathLabel, g_replaceEdit, g_replaceCurrentButton, g_replaceAllButton,
                          g_fontSearchEdit, g_fontAdobeButton,
                          g_fontGoogleButton, g_fontWebButton,
                          g_imageReplaceLabel, g_imagePathEdit}) {
        if (obsolete && IsWindowVisible(obsolete)) ShowWindow(obsolete, SW_HIDE);
    }
    for (HWND hnd : {g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton, g_toolTransformButton,
                     g_toolBatchButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit, g_layerList, g_textContentLabel, g_textEdit, g_textCancelButton,
                     g_textConfirmButton, g_layerNameEdit, g_fontCombo, g_fontSizeEdit, g_textColorButton,
                     g_textAlignCombo, g_imageChooseButton, g_imageFitCombo, g_imageScaleTrack, g_imageResetButton,
                     g_imageOffsetXEdit, g_imageOffsetYEdit, g_imageRotationEdit, g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                     g_containerLockButton, g_containerRestoreButton, g_batchSearchEdit, g_batchFilterCombo,
                     g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                     g_batchCancelButton, g_batchConfirmButton, g_closeButton, g_saveOriginalButton, g_saveButton,
                     g_undoButton, g_redoButton, g_renderToImageButton, g_imageExportButton,
                     g_containerAdjustButton, g_containerRemoveButton, g_moreCommandsButton, g_dirtyStatus}) {
        if (hnd && IsWindowVisible(hnd)) {
            const UINT repaintFlags = (hnd == g_layerList || hnd == g_batchList)
                ? RDW_INVALIDATE | RDW_ERASE | RDW_FRAME : RDW_INVALIDATE | RDW_NOERASE | RDW_FRAME;
            RedrawWindow(hnd, nullptr, nullptr, repaintFlags);
        }
    }
    // Repaint moved native fields and static labels after the common controls,
    // so no-erase chrome invalidation cannot cancel their background refresh.
    for (const auto& [control, rowHeight] : propertyRows) {
        if (control && IsWindowVisible(control))
            RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
    }
    // The preview owns the panel chrome. Repaint it only when its size or panel
    // geometry/visibility changed; ordinary value edits/tool clicks must not
    // trigger an unconditional full-canvas paint.
    const auto rectChanged = [](const RECT& a, const RECT& b) noexcept {
        return a.left != b.left || a.top != b.top || a.right != b.right || a.bottom != b.bottom;
    };
    const bool chromeGeometryChanged =
        rectChanged(oldCanvasRect, g_canvasRect) ||
        rectChanged(oldLeftPanelRect, g_leftPanelRect) ||
        rectChanged(oldTopPanelRect, g_topPanelRect) ||
        rectChanged(oldRightPanelRect, g_rightPanelRect) ||
        rectChanged(oldBottomPanelRect, g_bottomPanelRect) ||
        rectChanged(oldBatchPanelRect, g_batchPanelRect);
    if (g_imagePreview && (previewResized || chromeGeometryChanged || childVisibilityChanged)) {
        InvalidateRect(g_imagePreview, nullptr, FALSE);
    }
    UpdateDirtyStatus();
}

void PreparePsdCloseInteraction(HWND hwnd) {
    g_historyDividerDragging = false;
    FinishPsdImageInteraction();
    if (GetCapture() == g_imagePreview) ReleaseCapture();
    KillImagePreviewSettleTimer(hwnd);
    // This is only the close *request*. Leave exact preview, recovery and
    // font polling alive until the user accepts close; Cancel keeps editing.
}

void DiscardPsdAsyncMessage(UINT msg, LPARAM lParam) noexcept {
    switch (msg) {
        case WM_APP_PSD_OPEN_READY:
            delete reinterpret_cast<PsdOpenAsyncResult*>(lParam);
            break;
        case WM_APP_PSD_PREVIEW_READY:
            delete reinterpret_cast<PsdInitialPreviewAsyncResult*>(lParam);
            break;
        case WM_APP_IMAGE_PREVIEW_READY:
            delete reinterpret_cast<PreviewAsyncResult*>(lParam);
            break;
        case WM_APP_LAYER_THUMB_READY: {
            std::unique_ptr<LayerThumbReady> ready(reinterpret_cast<LayerThumbReady*>(lParam));
            if (ready) {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbPending.erase(ready->key);
            }
            break;
        }
        default:
            break;
    }
}

void DrainPsdAsyncMessages(HWND hwnd) noexcept {
    if (!hwnd) return;
    MSG pending{};
    while (PeekMessageW(&pending, hwnd, WM_APP_IMAGE_PREVIEW_READY,
                        WM_APP_PSD_PREVIEW_READY, PM_REMOVE)) {
        DiscardPsdAsyncMessage(pending.message, pending.lParam);
    }
}

void BeginPsdExitAnimation(HWND hwnd) {
    if (g_closing || !hwnd || !IsWindow(hwnd)) return;
    SaveLayerViewPreferences();
    g_psdReadiness = PsdWorkspaceReadiness::Closing;

    RECT currentPreviewRect{};
    if (g_imagePreview && IsWindow(g_imagePreview))
        currentPreviewRect = ImagePreviewDrawRect(g_imagePreview);
    const bool currentRectValid = currentPreviewRect.right > currentPreviewRect.left &&
        currentPreviewRect.bottom > currentPreviewRect.top;

    g_closing = true;
    CancelPsdOpenWork();
    CancelLayerThumbWork();
    StopPreviewWorker();
    KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
    StopImageScaleFrameTimer();
    KillImagePreviewSettleTimer(hwnd);
    g_entryAnimationStartedAt = 0u;
    if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_ENTRY_ANIMATION);
    g_historyDividerDragging = false;
    g_previewDragging = false;
    g_previewDragFramePending = false;
    StopImageDragFrameTimer(g_imagePreview);
    if (GetCapture() == g_imagePreview) ReleaseCapture();
    EnumChildWindows(hwnd, [](HWND child, LPARAM) -> BOOL {
        if (child != g_imagePreview) ShowWindow(child, SW_HIDE);
        return TRUE;
    }, 0);

    if (!g_closeAnimate || !g_animateEntry || !g_hostImageRectValid || !currentRectValid ||
        !g_imagePreview || !IsWindow(g_imagePreview)) {
        DestroyWindow(hwnd);
        return;
    }

    // The reverse transition is allowed to cross the editor rails and
    // inspector because the host image rectangle belongs to the parent view.
    // Expand the backing surface before the first exit paint; otherwise the
    // static docked frame is painted over the growing image on every frame.
    RECT fullClient{};
    GetClientRect(hwnd, &fullClient);
    g_canvasRect = fullClient;
    g_leftPanelRect = RECT{};
    g_topPanelRect = RECT{};
    g_rightPanelRect = RECT{};
    g_rightLayersRect = RECT{};
    g_rightPropertiesRect = RECT{};
    g_bottomPanelRect = RECT{};
    g_batchPanelRect = RECT{};
    g_inspectorSplit = {};

    g_exitAnimationStartRect = currentPreviewRect;
    g_exitAnimationStartedAt = qiewer::editorshell::MonotonicMillisecondsNow();
    g_exitAnimationActive = true;
    SetFocus(g_imagePreview);
    if (!SetTimer(g_imagePreview, IDT_EDITOR_EXIT_ANIMATION, 16, nullptr)) {
        g_exitAnimationActive = false;
        DestroyWindow(hwnd);
        return;
    }
    InvalidateRect(g_imagePreview, nullptr, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_closing && (msg == WM_APP_IMAGE_PREVIEW_READY ||
                      msg == WM_APP_LAYER_THUMB_READY ||
                      msg == WM_APP_PSD_OPEN_READY ||
                      msg == WM_APP_PSD_PREVIEW_READY)) {
        DiscardPsdAsyncMessage(msg, lParam);
        return 0;
    }
    if (g_closing && msg == WM_DROPFILES) {
        DragFinish(reinterpret_cast<HDROP>(wParam));
        return 0;
    }
    if (g_closing && msg != WM_PAINT && msg != WM_ERASEBKGND && msg != WM_TIMER &&
        msg != WM_CLOSE && msg != WM_DESTROY && msg != WM_NCDESTROY) {
        return 0;
    }
    if (g_closing && msg == WM_TIMER) return 0;
    switch (msg) {
        case WM_ENABLE:
            if (!wParam && !g_closing) {
                if (g_imageInteractionBaseline || g_previewDragging || g_previewFastInteraction)
                    CancelPsdImageInteraction();
                if (g_textEditPending) CancelPendingTextEdit();
            }
            break;
        case WM_SHOWWINDOW:
            if (!wParam && !g_closing) {
                if (g_imageInteractionBaseline || g_previewDragging || g_previewFastInteraction)
                    CancelPsdImageInteraction();
                if (g_textEditPending) CancelPendingTextEdit();
                break;
            }
            if (wParam && !g_closing && g_animateEntry && g_hostImageRectValid &&
                !g_entryAnimationStartedAt && g_imagePreview) {
                g_entryAnimationStartedAt=qiewer::editorshell::MonotonicMillisecondsNow();SetTimer(g_imagePreview,IDT_EDITOR_ENTRY_ANIMATION,16,nullptr);
            }
            break;
        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            HWND child = reinterpret_cast<HWND>(lParam);
            SetTextColor(dc, qiewer::editorshell::kTextColor);
            if (child == g_textContentLabel && g_doc && g_selectedLayer >= 0 &&
                static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
                CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) {
                SetTextColor(dc, qiewer::editorshell::kFeedbackError);
            }
            SetBkMode(dc, TRANSPARENT);
            if (child == g_leftPanelBg || child == g_topPanelBg || child == g_rightPanelBg ||
                child == g_bottomPanelBg || child == g_batchPanelBg) {
                SetBkMode(dc, OPAQUE);
                SetBkColor(dc, qiewer::editorshell::kPanelColor);
                return reinterpret_cast<LRESULT>(g_panelBrush);
            }
            return reinterpret_cast<LRESULT>(g_panelBrush);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, qiewer::editorshell::kTextPrimary);
            SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
            return reinterpret_cast<LRESULT>(g_editBrush);
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis) break;
            if (dis->CtlType == ODT_LISTBOX && dis->CtlID == IDC_LAYER_LIST &&
                dis->itemID != static_cast<UINT>(-1) && dis->itemID < g_unifiedLayers.size()) {
                const auto& ref = g_unifiedLayers[dis->itemID];
                const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                const bool related = !selected && UnifiedLayerRowRelatedToSelection(ref);
                HBRUSH bg = CreateSolidBrush(selected ? qiewer::editorshell::kToolbarSelectedFill :
                    (related ? qiewer::editorshell::kToolbarHoverFill : qiewer::editorshell::kPanelColor));
                FillRect(dis->hDC, &dis->rcItem, bg); DeleteObject(bg);
                if (selected || related) {
                    HBRUSH frame = CreateSolidBrush(qiewer::editorshell::kToolbarSelectedBorder);
                    FrameRect(dis->hDC, &dis->rcItem, frame);
                    DeleteObject(frame);
                }
                const UINT dpi = PsdWorkspaceDpi(g_hwnd);
                const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
                const int indent = static_cast<int>(ref.depth) * px(12);
                RECT thumbRc{dis->rcItem.left + px(10) + indent, dis->rcItem.top + px(5),
                             dis->rcItem.left + px(50) + indent, dis->rcItem.top + px(45)};
                if (ref.kind == UnifiedLayerKind::Other) {
                    RECT selector{dis->rcItem.left + px(4) + indent, dis->rcItem.top + px(5),
                                  dis->rcItem.left + px(14) + indent, dis->rcItem.bottom - px(4)};
                    HBRUSH selectorBrush = CreateSolidBrush(qiewer::editorshell::kBrandAccent);
                    RECT stripe{selector.left + px(2), selector.top + px(8),
                                selector.left + px(4), selector.bottom - px(6)};
                    if (UnifiedLayerIsClippingChild(ref) || selected) FillRect(dis->hDC, &stripe, selectorBrush);
                    DeleteObject(selectorBrush);
                } else if (UnifiedLayerIsClippingChild(ref)) {
                    HBRUSH connector = CreateSolidBrush(qiewer::editorshell::kBrandAccent);
                    RECT line{dis->rcItem.left + indent + px(1), dis->rcItem.top + px(3),
                              dis->rcItem.left + indent + px(3), dis->rcItem.bottom - px(3)};
                    FillRect(dis->hDC, &line, connector);
                    DeleteObject(connector);
                }
                HBRUSH thumbBg = CreateSolidBrush(qiewer::editorshell::kGroupBg);
                FillRect(dis->hDC, &thumbRc, thumbBg);
                DeleteObject(thumbBg);
                if (ref.kind != UnifiedLayerKind::Other) {
                    auto thumb = CachedLayerThumb(ref);
                    if (!thumb) RequestLayerThumbAsync(ref);
                    if (thumb && !thumb->bgra.empty()) {
                        BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
                        bmi.bmiHeader.biWidth=static_cast<LONG>(thumb->width);
                        bmi.bmiHeader.biHeight=-static_cast<LONG>(thumb->height);
                        bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
                        const int tw=thumbRc.right-thumbRc.left, th=thumbRc.bottom-thumbRc.top;
                        StretchDIBits(dis->hDC, thumbRc.left, thumbRc.top, tw, th, 0,0,thumb->width,thumb->height,
                                      thumb->bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                    }
                } else if (ref.group) {
                    SetTextColor(dis->hDC, qiewer::editorshell::kNeutralIcon); SetBkMode(dis->hDC, TRANSPARENT);
                    HFONT oldArrowFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                    DrawTextW(dis->hDC, g_collapsedGroupStackIndices.count(ref.stackIndex) ? L"▸" : L"▾",
                        -1, &thumbRc, DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                    if (oldArrowFont) SelectObject(dis->hDC, oldArrowFont);
                } else {
                    SetBkMode(dis->hDC, TRANSPARENT);
                    SetTextColor(dis->hDC, qiewer::editorshell::kNeutralIcon);
                    HFONT oldTypeFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                    DrawTextW(dis->hDC, L"▧", -1, &thumbRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    if (oldTypeFont) SelectObject(dis->hDC, oldTypeFont);
                }
                // Mask/effect indicators are drawn on the thumbnail corner so
                // they remain readable without allocating fake mask pixels.
                bool hasMask = false;
                if (ref.kind == UnifiedLayerKind::Text) {
                    const auto& li = g_doc->info(ref.sourceIndex);
                    hasMask = li.hasPixelMask || li.hasVectorMask;
                } else if (ref.kind == UnifiedLayerKind::Image) {
                    const auto& ii = g_doc->imageInfo(ref.sourceIndex);
                    hasMask = ii.hasPixelMask || ii.hasVectorMask;
                } else {
                    const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
                    hasMask = raw.has_pixel_mask || raw.has_vector_mask;
                }
                if (hasMask) {
                    RECT maskRc{thumbRc.right - px(16), thumbRc.bottom - px(16), thumbRc.right, thumbRc.bottom};
                    HBRUSH maskBg = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);
                    FillRect(dis->hDC, &maskRc, maskBg);
                    DeleteObject(maskBg);
                    HBRUSH maskBorder = CreateSolidBrush(qiewer::editorshell::kControlBorder);
                    FrameRect(dis->hDC, &maskRc, maskBorder);
                    DeleteObject(maskBorder);
                    SetBkMode(dis->hDC, TRANSPARENT);
                    SetTextColor(dis->hDC, qiewer::editorshell::kNeutralIcon);
                    HFONT oldMaskFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                    DrawTextW(dis->hDC, L"M", -1, &maskRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    if (oldMaskFont) SelectObject(dis->hDC, oldMaskFont);
                }
                const std::wstring primary = UnifiedLayerPrimaryName(ref);
                const std::wstring detail = UnifiedLayerDetailLine(ref);
                RECT primaryRc{thumbRc.right + px(8), dis->rcItem.top + px(2),
                               dis->rcItem.right - px(8), dis->rcItem.top + px(23)};
                RECT detailRc{thumbRc.right + px(8), dis->rcItem.top + px(21),
                              dis->rcItem.right - px(8), dis->rcItem.top + px(43)};
                const bool listDisabled = (dis->itemState & ODS_DISABLED) != 0;
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, listDisabled ? qiewer::editorshell::kTextDisabled :
                    (selected ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kTextPrimary));
                HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                DrawTextW(dis->hDC, primary.c_str(), -1, &primaryRc,
                    DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
                SetTextColor(dis->hDC, listDisabled ? qiewer::editorshell::kTextDisabled :
                    qiewer::editorshell::kTextSecondary);
                DrawTextW(dis->hDC, detail.c_str(), -1, &detailRc,
                    DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
                if (oldFont) SelectObject(dis->hDC, oldFont);
                if (selected && g_doc) {
                    for (const auto& button : BuildPsdLayerRowActionHits(ref, dis->rcItem)) {
                        qiewer::editorshell::ButtonVisual visual{};
                        visual.background = button.enabled ? qiewer::editorshell::kSurfaceCard :
                            qiewer::editorshell::kGroupBg;
                        visual.text = button.enabled ? (button.action == PsdLayerRowAction::EditContent
                            ? qiewer::editorshell::kPrimarySubmit : qiewer::editorshell::kTextPrimary) :
                            qiewer::editorshell::kTextDisabled;
                        visual.border = qiewer::editorshell::kControlBorder;
                        visual.drawSurface = true;
                        visual.drawBorder = true;
                        const int radius = std::max(2, px(5));
                        qiewer::editorshell::DrawButtonFrame(dis->hDC, button.rect, radius, visual);
                        RECT labelRect = button.rect;
                        SetBkMode(dis->hDC, TRANSPARENT);
                        SetTextColor(dis->hDC, visual.text);
                        HFONT buttonFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                        DrawTextW(dis->hDC, button.label.c_str(), -1, &labelRect,
                            DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
                        if (buttonFont) SelectObject(dis->hDC, buttonFont);
                    }
                }
                return TRUE;
            }
            if (dis->CtlType != ODT_BUTTON) break;
            TrackOwnerDrawButton(dis->hwndItem);
            const int id = static_cast<int>(dis->CtlID);
            bool active = false;
            if (id == IDC_TOOL_SELECT_MOVE) active = g_workspaceTool == PsdWorkspaceTool::SelectMove;
            else if (id == IDC_TOOL_TEXT) active = g_workspaceTool == PsdWorkspaceTool::Text;
            else if (id == IDC_TOOL_IMAGE) active = g_workspaceTool == PsdWorkspaceTool::ImageReplace;
            else if (id == IDC_TOOL_TRANSFORM) active = g_workspaceTool == PsdWorkspaceTool::Transform;
            else if (id == IDC_TOOL_BATCH) active = g_workspaceTool == PsdWorkspaceTool::Batch;
            else if (id == IDC_CLIPPING_MOVE_INDEPENDENT) active = g_clippingMoveMode == PsdClippingMoveMode::Independent;
            else if (id == IDC_CLIPPING_MOVE_LINKED) active = g_clippingMoveMode == PsdClippingMoveMode::Linked;
            const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
            const bool hovered = !disabled &&
                (g_hoveredOwnerDrawButton == dis->hwndItem ||
                 (dis->itemState & ODS_HOTLIGHT) != 0 || GetCapture() == dis->hwndItem);
            wchar_t text[128]{};
            GetWindowTextW(dis->hwndItem, text, static_cast<int>(std::size(text)));
            const bool exitAction = wcsncmp(text, L"退出", 2) == 0;
            const auto visual = qiewer::editorshell::ResolveButtonVisual(
                !disabled, pressed, active, hovered, exitAction);
            const int buttonRadius = std::max(4, PsdUiPx(hwnd, 12));
            qiewer::editorshell::DrawButtonFrame(
                dis->hDC, dis->rcItem, buttonRadius, visual);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, visual.text);
            HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
            RECT tr = dis->rcItem;
            qiewer::editorshell::ToolGlyph glyph = qiewer::editorshell::ToolGlyph::Select;
            bool drawGlyph = true;
            if (id == IDC_TOOL_SELECT_MOVE) glyph = qiewer::editorshell::ToolGlyph::Select;
            else if (id == IDC_TOOL_TEXT) glyph = qiewer::editorshell::ToolGlyph::Text;
            else if (id == IDC_TOOL_IMAGE) glyph = qiewer::editorshell::ToolGlyph::Image;
            else if (id == IDC_TOOL_TRANSFORM) glyph = qiewer::editorshell::ToolGlyph::Transform;
            else if (id == IDC_TOOL_BATCH) glyph = qiewer::editorshell::ToolGlyph::Batch;
            else if (id == IDC_UNDO) glyph = qiewer::editorshell::ToolGlyph::Undo;
            else if (id == IDC_REDO) glyph = qiewer::editorshell::ToolGlyph::Redo;
            else if (id == IDC_MORE_COMMANDS) glyph = qiewer::editorshell::ToolGlyph::Menu;
            else if (id == IDC_CLOSE_BUTTON) glyph = qiewer::editorshell::ToolGlyph::Exit;
            else drawGlyph = false;
            if (drawGlyph) {
                const int glyphSize=PsdUiPx(hwnd,qiewer::editorshell::kToolGlyphExtent);
                RECT glyphRect{(tr.left+tr.right-glyphSize)/2,(tr.top+tr.bottom-glyphSize)/2,
                    (tr.left+tr.right+glyphSize)/2,(tr.top+tr.bottom+glyphSize)/2};
                qiewer::editorshell::DrawToolGlyph(dis->hDC,glyphRect,visual.text,glyph);
            }
            if (!drawGlyph) DrawTextW(dis->hDC,text,-1,&tr,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
            if (oldFont) SelectObject(dis->hDC, oldFont);
            return TRUE;
        }

        case WM_CREATE: {
            g_hwnd = hwnd;
            g_propertyScrollBar = nullptr; g_moreCommandsButton = nullptr; g_propertyScroll = 0;
            g_popupToggleGuard.Clear();
            g_imagePreviewZOrderInitialized = false;
            DragAcceptFiles(hwnd, TRUE);

            INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES};
            InitCommonControlsEx(&icc);

            RecreatePsdUiFont(hwnd);
            g_panelBrush = CreateSolidBrush(qiewer::editorshell::kPanelColor);
            g_editBrush = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);

            g_pathLabel = CreateWindowExW(0, L"STATIC", L"把 PSD / PSB 拖进窗口",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PATH_LABEL)), nullptr, nullptr);

            g_infoLabel = CreateWindowExW(0, L"STATIC", L"PSD 编辑 · 左侧实时预览，右侧 Layers",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INFO_LABEL)), nullptr, nullptr);

            g_closeButton = CreateWindowExW(0, L"BUTTON", L"退出", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CLOSE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_closeButton);
            g_layerSearchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_SEARCH_EDIT)), nullptr, nullptr);
            SendMessageW(g_layerSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层名 / 文字内容"));
            g_layerViewFilter = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_VIEW_FILTER)), nullptr, nullptr);
            for (const wchar_t* name : {L"快速编辑", L"完整图层", L"文字", L"图片", L"智能对象", L"高级/受限", L"受保护"})
                SendMessageW(g_layerViewFilter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            SendMessageW(g_layerViewFilter, CB_SETCURSEL, 1, 0);
            g_layerTargetMenu = CreateWindowExW(0, L"BUTTON", L"目标…", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_TARGET_MENU)), nullptr, nullptr);
            g_layerAliasEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_ALIAS_EDIT)), nullptr, nullptr);
            SendMessageW(g_layerAliasEdit, EM_SETLIMITTEXT, 128, 0);
            SendMessageW(g_layerAliasEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"快速编辑别名（不改 PSD）"));
            g_replaceEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_EDIT)), nullptr, nullptr);
            SendMessageW(g_replaceEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"替换为…"));
            g_replaceCurrentButton = CreateWindowExW(0, L"BUTTON", L"替换当前", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_CURRENT_BUTTON)), nullptr, nullptr);
            g_replaceAllButton = CreateWindowExW(0, L"BUTTON", L"全部替换", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_ALL_BUTTON)), nullptr, nullptr);

            // v36: one unified layer panel; the right-side editor follows selection type.

            g_layerList = CreateWindowExW(0, L"LISTBOX", nullptr,
                WS_CHILD | WS_VISIBLE | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_LIST)), nullptr, nullptr);
            SendMessageW(g_layerList, LB_SETITEMHEIGHT, 0, PsdUiPx(hwnd, 78));
            SetWindowSubclass(g_layerList, LayerListSubclassProc, 1, 0);
            g_layerTooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, nullptr, nullptr);
            if (g_layerTooltip) {
                TOOLINFOW toolInfo{};
                toolInfo.cbSize = sizeof(toolInfo);
                toolInfo.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                toolInfo.hwnd = hwnd;
                toolInfo.uId = reinterpret_cast<UINT_PTR>(g_layerList);
                toolInfo.lpszText = LPSTR_TEXTCALLBACKW;
                SendMessageW(g_layerTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&toolInfo));
                SendMessageW(g_layerTooltip, TTM_SETMAXTIPWIDTH, 0, 420);
            }

            g_textNameLabel = CreateWindowExW(0, L"STATIC", L"图层名",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2003)), nullptr, nullptr);

            g_layerNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_NAME_EDIT)), nullptr, nullptr);

            g_textContentLabel = CreateWindowExW(0, L"STATIC", L"文字内容",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2001)), nullptr, nullptr);

            g_textEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                ES_AUTOVSCROLL | ES_WANTRETURN,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_EDIT)), nullptr, nullptr);

            g_textFontLabel = CreateWindowExW(0, L"STATIC", L"字体（仅当前文字层）",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2002)), nullptr, nullptr);

            g_fontSearchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SEARCH_EDIT)), nullptr, nullptr);
            SendMessageW(g_fontSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索本机字体"));

            g_fontCombo = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_COMBO)), nullptr, nullptr);

            g_fontSizeLabel = CreateWindowExW(0, L"STATIC", L"字号", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_fontSizeMinusButton = CreateWindowExW(0, L"BUTTON", L"−", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_MINUS)), nullptr, nullptr);
            g_fontSizeEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_EDIT)), nullptr, nullptr);
            g_fontSizePlusButton = CreateWindowExW(0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_PLUS)), nullptr, nullptr);

            g_fontStatus = CreateWindowExW(0, L"STATIC", L"字体：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_STATUS)), nullptr, nullptr);

            g_layerFeatureStatus = CreateWindowExW(0, L"STATIC", L"图层特性：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_FEATURE_STATUS)), nullptr, nullptr);

            g_fontAdobeButton = CreateWindowExW(0, L"BUTTON", L"Adobe Fonts",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_ADOBE_BUTTON)), nullptr, nullptr);
            g_fontGoogleButton = CreateWindowExW(0, L"BUTTON", L"Google Fonts",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_GOOGLE_BUTTON)), nullptr, nullptr);
            g_fontWebButton = CreateWindowExW(0, L"BUTTON", L"搜索字体下载",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_WEB_BUTTON)), nullptr, nullptr);

            g_imageNameLabel = CreateWindowExW(0, L"STATIC", L"图层名",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imageNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_NAME_EDIT)), nullptr, nullptr);
            g_imageReplaceLabel = CreateWindowExW(0, L"STATIC", L"替换图片",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imagePathEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PATH_EDIT)), nullptr, nullptr);
            g_imageChooseButton = CreateWindowExW(0, L"BUTTON", L"选择图片…",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_CHOOSE_BUTTON)), nullptr, nullptr);
            g_imageFitLabel = CreateWindowExW(0, L"STATIC", L"适配",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imageFitCombo = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_FIT_COMBO)), nullptr, nullptr);
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"适应（完整显示）"));
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"填满（等比裁切）"));
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"拉伸到原图层"));
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"居中（原始尺寸）"));
            SendMessageW(g_imageFitCombo, CB_SETCURSEL, 0, 0);
            g_imageStatus = CreateWindowExW(0, L"STATIC", L"图像图层：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_STATUS)), nullptr, nullptr);

            g_imagePreview = CreateWindowExW(0, L"STATIC", nullptr,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | SS_NOTIFY,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PREVIEW)), nullptr, nullptr);
            if (!g_imagePreview ||
                !SetWindowSubclass(g_imagePreview, ImagePreviewSubclassProc, 1, 0)) {
                MessageBoxW(hwnd,
                    L"图像预览画布创建失败。图像替换仍可保存，但实时预览不可用。",
                    L"图像预览", MB_OK | MB_ICONERROR);
            }
            g_imagePreviewHint = CreateWindowExW(0, L"STATIC",
                L"预览：黄框=原图层容器 · 左键拖动位置 · 滚轮缩放画布 · 图层缩放用属性/滑轨 · 方向键微调",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PREVIEW_HINT)), nullptr, nullptr);
            g_imageScaleTrack = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_SCALE_TRACK)), nullptr, nullptr);
            if (g_imageScaleTrack)
                SetWindowSubclass(g_imageScaleTrack, ImageScaleTrackSubclassProc, 1, 0);
            SendMessageW(g_imageScaleTrack, TBM_SETRANGE, TRUE, MAKELPARAM(25, 400));
            SendMessageW(g_imageScaleTrack, TBM_SETTICFREQ, 25, 0);
            SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
            g_imageTransformStatus = CreateWindowExW(0, L"STATIC", L"缩放/位置：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_TRANSFORM_STATUS)), nullptr, nullptr);
            g_imageResetButton = CreateWindowExW(0, L"BUTTON", L"复位",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_RESET_BUTTON)), nullptr, nullptr);
            g_imageExportButton = CreateWindowExW(0, L"BUTTON", L"导出",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_EXPORT_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageExportButton);

            g_dirtyStatus = CreateWindowExW(0, L"STATIC", L"未修改", WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DIRTY_STATUS)), nullptr, nullptr);
            g_saveOriginalButton = CreateWindowExW(0, L"BUTTON", L"保存PSD",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SAVE_ORIGINAL_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_saveOriginalButton);
            g_saveButton = CreateWindowExW(0, L"BUTTON", L"保存副本",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SAVE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_saveButton);

            // Floating chrome backgrounds. They are siblings of the full-canvas
            // preview and use rounded window regions, so PSD editing never paints
            // a full-page sidebar/background over the Qiewer canvas.
            auto createPanel = [&](HWND& out) {
                out = CreateWindowExW(0, L"STATIC", nullptr,
                    WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                    0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            };
            createPanel(g_leftPanelBg);
            createPanel(g_topPanelBg);
            createPanel(g_rightPanelBg);
            createPanel(g_bottomPanelBg);
            createPanel(g_batchPanelBg);

            auto createToolButton = [&](HWND& out, int id, const wchar_t* text) {
                out = CreateWindowExW(0, L"BUTTON", text,
                    WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                    0, 0, 0, 0, hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                TrackOwnerDrawButton(out);
            };
            createToolButton(g_toolSelectMoveButton, IDC_TOOL_SELECT_MOVE, L"选择/移动");
            createToolButton(g_toolTextButton, IDC_TOOL_TEXT, L"文字");
            createToolButton(g_toolImageButton, IDC_TOOL_IMAGE, L"图片替换");
            createToolButton(g_toolTransformButton, IDC_TOOL_TRANSFORM, L"变换");
            createToolButton(g_toolBatchButton, IDC_TOOL_BATCH, L"批量修改");
            SetWindowTextW(g_toolSelectMoveButton, L"选择");
            SetWindowTextW(g_toolImageButton, L"图片");
            SetWindowTextW(g_toolBatchButton, L"批量");
            createToolButton(g_textCancelButton, IDC_TEXT_CANCEL, L"取消");
            createToolButton(g_textConfirmButton, IDC_TEXT_CONFIRM, L"确定");
            createToolButton(g_undoButton, IDC_UNDO, L"撤回");
            createToolButton(g_redoButton, IDC_REDO, L"重做");
            createToolButton(g_renderToImageButton, IDC_RENDER_TO_IMAGE, L"渲染为图片并编辑");
            createToolButton(g_containerAdjustButton, IDC_CONTAINER_ADJUST, L"调整容器");
            createToolButton(g_containerRemoveButton, IDC_CONTAINER_REMOVE, L"移除容器");
            createToolButton(g_containerRestoreButton, IDC_CONTAINER_RESTORE, L"恢复原容器");
            createToolButton(g_containerLockButton, IDC_CONTAINER_LOCK, L"锁定比例");
            createToolButton(g_clippingIndependentButton, IDC_CLIPPING_MOVE_INDEPENDENT, L"独立移动");
            createToolButton(g_clippingLinkedButton, IDC_CLIPPING_MOVE_LINKED, L"关联移动");
            createToolButton(g_clippingCancelButton, IDC_CLIPPING_MOVE_CANCEL, L"取消");
            createToolButton(g_textColorButton, IDC_TEXT_COLOR, L"颜色");

            auto createCompactEdit = [&](HWND& out, int id, const wchar_t* cue) {
                out = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                    WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                if (out && cue) SendMessageW(out, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
            };
            auto createFieldLabel = [&](HWND& out, const wchar_t* text) {
                out = CreateWindowExW(0, L"STATIC", text,
                    WS_CHILD | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            };
            createFieldLabel(g_layerAliasLabel, L"快速别名");
            createFieldLabel(g_imageOffsetXLabel, L"X 偏移");
            createFieldLabel(g_imageOffsetYLabel, L"Y 偏移");
            createFieldLabel(g_imageRotationLabel, L"旋转 (°)");
            createFieldLabel(g_containerXLabel, L"X 位置");
            createFieldLabel(g_containerYLabel, L"Y 位置");
            createFieldLabel(g_containerWLabel, L"宽度 W");
            createFieldLabel(g_containerHLabel, L"高度 H");
            createFieldLabel(g_containerRotationLabel, L"旋转 (°)");
            createCompactEdit(g_containerXEdit, IDC_CONTAINER_X, L"X");
            createCompactEdit(g_containerYEdit, IDC_CONTAINER_Y, L"Y");
            createCompactEdit(g_containerWEdit, IDC_CONTAINER_W, L"W");
            createCompactEdit(g_containerHEdit, IDC_CONTAINER_H, L"H");
            createCompactEdit(g_containerRotationEdit, IDC_CONTAINER_ROTATION, L"旋转");
            createCompactEdit(g_imageOffsetXEdit, IDC_IMAGE_OFFSET_X, L"X");
            createCompactEdit(g_imageOffsetYEdit, IDC_IMAGE_OFFSET_Y, L"Y");
            createCompactEdit(g_imageRotationEdit, IDC_IMAGE_ROTATION, L"旋转");
            AttachPsdNumericScrubControls();

            g_textAlignCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_ALIGN)), nullptr, nullptr);
            for (const wchar_t* item : {L"左对齐", L"居中", L"右对齐"})
                SendMessageW(g_textAlignCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));

            g_batchSearchEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_SEARCH)), nullptr, nullptr);
            SendMessageW(g_batchSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层"));
            g_batchFilterCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_FILTER)), nullptr, nullptr);
            for (const wchar_t* item : {L"全部", L"T文字", L"图片"})
                SendMessageW(g_batchFilterCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
            SendMessageW(g_batchFilterCombo, CB_SETCURSEL, 0, 0);
            g_batchList = CreateWindowExW(0, WC_LISTVIEWW, nullptr,
                WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_LIST)), nullptr, nullptr);
            ListView_SetExtendedListViewStyle(g_batchList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            ListView_SetBkColor(g_batchList, qiewer::editorshell::kSurfaceCard);
            ListView_SetTextBkColor(g_batchList, qiewer::editorshell::kSurfaceCard);
            ListView_SetTextColor(g_batchList, qiewer::editorshell::kTextPrimary);
            g_batchRowImageList = ImageList_Create(48, 48, ILC_COLOR32 | ILC_MASK, 1, 1);
            if (g_batchRowImageList) {
                HBITMAP blank = CreateBitmap(48, 48, 1, 1, nullptr);
                ImageList_AddMasked(g_batchRowImageList, blank, RGB(0,0,0));
                DeleteObject(blank);
                ListView_SetImageList(g_batchList, g_batchRowImageList, LVSIL_SMALL);
            }
            const wchar_t* cols[] = {L"编号", L"缩略图", L"图层名", L"当前内容", L"新内容"};
            const int widths[] = {54, 72, 180, 260, 260};
            for (int ci = 0; ci < 5; ++ci) {
                LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH; col.pszText = const_cast<wchar_t*>(cols[ci]); col.cx = widths[ci];
                ListView_InsertColumn(g_batchList, ci, &col);
            }
            createCompactEdit(g_batchNewContentEdit, IDC_BATCH_NEW_CONTENT, L"当前行的新内容 / 图片路径");
            createToolButton(g_batchChooseImageButton, IDC_BATCH_CHOOSE_IMAGE, L"选择图片");
            createToolButton(g_batchStageButton, IDC_BATCH_STAGE, L"写入当前行");
            createToolButton(g_batchCancelButton, IDC_BATCH_CANCEL, L"取消批量");
            createToolButton(g_batchConfirmButton, IDC_BATCH_CONFIRM, L"确认批量修改");

            // Old form-only helpers are retained internally for parser/backend
            // compatibility but are not part of the unified workspace surface.
            for (HWND obsolete : {g_pathLabel, g_replaceEdit, g_replaceCurrentButton,
                                  g_replaceAllButton, g_fontSearchEdit, g_fontAdobeButton,
                                  g_fontGoogleButton, g_fontWebButton, g_imagePreviewHint}) {
                if (obsolete) ShowWindow(obsolete, SW_HIDE);
            }

            for (HWND c : {g_pathLabel, g_infoLabel, g_closeButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit, g_replaceEdit,
                           g_replaceCurrentButton, g_replaceAllButton, g_layerList, g_textNameLabel, g_layerNameEdit,
                           g_textContentLabel, g_textEdit, g_textFontLabel, g_fontSearchEdit, g_fontCombo,
                           g_fontSizeLabel, g_fontSizeMinusButton, g_fontSizeEdit, g_fontSizePlusButton, g_fontStatus,
                           g_layerFeatureStatus, g_fontAdobeButton, g_fontGoogleButton, g_fontWebButton,
                           g_imageNameLabel, g_imageNameEdit, g_imageReplaceLabel,
                           g_imagePathEdit, g_imageChooseButton, g_imageFitLabel, g_imageFitCombo,
                           g_imageStatus, g_imagePreviewHint, g_imageScaleTrack, g_imageTransformStatus,
                           g_imageResetButton, g_imageExportButton, g_dirtyStatus, g_saveOriginalButton, g_saveButton,
                           g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton, g_toolTransformButton,
                           g_toolBatchButton, g_textCancelButton, g_textConfirmButton, g_undoButton, g_redoButton,
                           g_renderToImageButton, g_containerAdjustButton, g_containerRemoveButton, g_containerRestoreButton,
                           g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                           g_imageOffsetXEdit, g_imageOffsetYEdit, g_imageRotationEdit,
                           g_imageOffsetXLabel, g_imageOffsetYLabel, g_imageRotationLabel,
                           g_containerXLabel, g_containerYLabel, g_containerWLabel, g_containerHLabel,
                           g_containerRotationLabel, g_layerAliasLabel,
                           g_containerLockButton, g_textColorButton, g_textAlignCombo, g_batchSearchEdit, g_batchFilterCombo,
                           g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton,
                           g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                           g_batchCancelButton, g_batchConfirmButton}) {
                SetUiFont(c);
            }

            // Font enumeration can be surprisingly expensive; start a background
            // task before the user selects a text layer. Reuse the process cache.
            g_fontCatalogFailed = false;
            if (g_fontCatalogReady || PollFontCatalog()) PopulateFontCombo();
            if (!g_fontCatalogReady) StartFontCatalogLoad(hwnd);

            ClearDocumentUi();
            SetEditorMode(0);
            return 0;
        }

        case WM_SIZE:
            Layout(hwnd);
            return 0;
#ifdef WM_DPICHANGED_AFTERPARENT
        case WM_DPICHANGED_AFTERPARENT:
            RecreatePsdUiFont(hwnd);
            // Layout() repositions/redraws visible controls and invalidates the
            // backing preview when DPI changes its panel geometry. Avoid a second
            // full workspace erase/repaint here.
            Layout(hwnd);
            return 0;
#endif

        case WM_APP_PSD_OPEN_READY: {
            std::unique_ptr<PsdOpenAsyncResult> result(
                reinterpret_cast<PsdOpenAsyncResult*>(lParam));
            if (!result) return 0;
            const auto metricsContext = PsdMetricsContext(
                result->sessionGeneration,
                result->documentGeneration,
                result->requestGeneration,
                result->layer,
                result->revision);
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_psdOpenGeneration.load(std::memory_order_relaxed)) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"stale");
                return 0;
            }

            g_psdOpenBusy = false;
            if (!result->error.empty() || !result->document) {
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                g_psdDocumentViewportReady = false;
                g_psdReadiness = PsdWorkspaceReadiness::Failed;
                g_psdWorkspaceReadyInfoText.clear();
                ClearHostEntryPreview();
                UpdatePsdWorkspaceReadinessUiState();
                const std::wstring message = result->error.empty()
                    ? L"PSD 文档解析失败" : (L"打开失败：" + result->error);
                SetPsdDynamicLabelText(g_infoLabel, message);
                if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                NotifyHostPsdReady(false);
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"failed");
                return 0;
            }

            if (!PsdSourceStillAtVersion(result->path, result->sourceVersion) ||
                !fasticc::SameFileIdentity(
                    result->openedIdentity,
                    fasticc::QueryFileIdentity(result->path, false))) {
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                g_psdDocumentViewportReady = false;
                g_psdReadiness = PsdWorkspaceReadiness::Failed;
                g_psdWorkspaceReadyInfoText.clear();
                ClearHostEntryPreview();
                UpdatePsdWorkspaceReadinessUiState();
                SetPsdDynamicLabelText(g_infoLabel, L"PSD 在解析后已被外部修改，请重新打开。");
                NotifyHostPsdReady(false);
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"source_changed");
                return 0;
            }
            g_doc = std::move(result->document);
            g_openPath = result->path;
            g_openIdentity = result->openedIdentity;
            g_openVersion = result->sourceVersion;
            g_undoHistory.clear();
            g_redoHistory.clear();
            g_currentRevision = 0;
            g_savedRevision = 0;
            g_pendingTextBaseline.reset();
            g_textEditPending = false;
            g_imageInteractionBaseline.reset();
            g_imageInteractionLayer = -1;
            g_workspaceTool = PsdWorkspaceTool::SelectMove;
            g_canvasZoom = 1.0;
            g_clippingMoveMode = PsdClippingMoveMode::Independent;
            g_collapsedGroupStackIndices.clear();
            {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbCache.clear();
                g_layerThumbPending.clear();
            }

            // Keep showing the host viewer's already-decoded PSD frame while
            // the low-priority merged-preview stage is still running. Do not clear
            // that usable frame or synchronously rebuild pixels on the UI thread.
            g_imageNativeBasePreview = {};
            g_imageBasePreview = {};
            g_imageCompositedPreview = {};
            g_imagePreviewBgra.clear();
            g_imagePreviewSourceNote = L"正在生成 PSD 编辑预览…";
            g_psdDocumentViewportReady = false;
            g_psdReadiness = PsdWorkspaceReadiness::ModelReady;
            g_psdReadiness = PsdWorkspaceReadiness::PreviewPending;
            InvalidateFastInteractionBackdrop();
            UpdateImagePreviewHint();

            SetWindowTextW(g_pathLabel, g_openPath.c_str());
            // Font catalog loading is independent of document-open completion.
            // Selection and layer browsing remain available while it runs.
            g_allUnifiedLayers = std::move(result->unifiedLayers);
            LoadLayerViewPreferences();
            ApplyLayerFilterPreserveSelection(false);
            const size_t editableCount = static_cast<size_t>(std::count_if(
                g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
                [](const UnifiedLayerRef& ref) { return ref.kind != UnifiedLayerKind::Other; }));
            const PsdHeader h{result->version, result->depth, result->colorMode};
            std::wstring info = HeaderDescription(h) + L" · 可编辑图层 " +
                                std::to_wstring(editableCount) + L" 个 · PSD 编辑工作区";
            g_psdWorkspaceReadyInfoText = info;
            const std::wstring pendingInfo = info + L" · 正在生成编辑预览…";
            SetPsdDynamicLabelText(g_infoLabel, pendingInfo);
            UpdateDirtyStatus();
            Layout(hwnd);
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            // The editor shell/layer index is ready; the exact merged
            // preview can replace the bounded host frame asynchronously.
            UpdatePsdWorkspaceReadinessUiState();
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd)) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"stale");
                return 0;
            }
            NotifyHostPsdReady(true);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"received");
            return 0;
        }

        case WM_APP_PSD_PREVIEW_READY: {
            std::unique_ptr<PsdInitialPreviewAsyncResult> result(
                reinterpret_cast<PsdInitialPreviewAsyncResult*>(lParam));
            if (!result) return 0;
            const auto metricsContext = PsdMetricsContext(
                result->sessionGeneration,
                result->documentGeneration,
                result->requestGeneration,
                result->layer,
                result->revision);
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_psdOpenGeneration.load(std::memory_order_relaxed) ||
                result->revision != g_currentRevision ||
                !g_doc || _wcsicmp(result->path.c_str(), g_openPath.c_str()) != 0) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
                return 0;
            }
            if (!g_readyNotificationPending && !g_previewAsyncPending && !g_psdOpenBusy)
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
            const bool previewReady =
                !result->preview.rgb.empty() && result->preview.width && result->preview.height;
            if (previewReady) {
                g_imageBasePreview = std::move(result->preview);
                if (g_imageBasePreview.width == g_doc->documentWidth() &&
                    g_imageBasePreview.height == g_doc->documentHeight()) {
                    g_imageNativeBasePreview =
                        std::make_shared<const psdtext::RgbRaster>(g_imageBasePreview);
                }
                g_imagePreviewSourceNote = std::move(result->previewNote);
                InvalidateFastInteractionBackdrop();
                UpdateImagePreviewHint();
                RebuildImagePreviewCache();
                g_psdDocumentViewportReady = !g_imageCompositedPreview.rgb.empty() &&
                    g_imageCompositedPreview.width > 0 && g_imageCompositedPreview.height > 0;
                if (g_psdDocumentViewportReady) {
                    ClearHostEntryPreview();
                }
            } else {
                g_imagePreviewSourceNote = result->previewNote.empty()
                    ? L"PSD 编辑预览生成失败，继续使用进入编辑前的预览"
                    : std::move(result->previewNote);
                UpdateImagePreviewHint();
            }
            if (!g_psdWorkspaceReadyInfoText.empty() && g_infoLabel) {
                SetPsdDynamicLabelText(g_infoLabel, g_psdWorkspaceReadyInfoText);
                InvalidateRect(g_infoLabel, nullptr, FALSE);
            }
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_psdOpenGeneration.load(std::memory_order_relaxed) ||
                result->revision != g_currentRevision ||
                !g_doc || _wcsicmp(result->path.c_str(), g_openPath.c_str()) != 0) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
                return 0;
            }
            g_psdReadiness = (previewReady && g_psdDocumentViewportReady)
                ? PsdWorkspaceReadiness::PreviewReady
                : PsdWorkspaceReadiness::PreviewDegraded;
            if (PsdCanMutate()) {
                if (g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
                else if (g_selectedImageLayer >= 0) LoadImageLayerIntoUi(g_selectedImageLayer);
                if (g_workspaceTool == PsdWorkspaceTool::Batch) {
                    PopulateBatchList();
                    for (HWND control : {g_batchSearchEdit, g_batchFilterCombo,
                                         g_batchNewContentEdit, g_batchStageButton,
                                         g_batchCancelButton, g_batchConfirmButton,
                                         g_batchList}) {
                        if (control) EnableWindow(control, TRUE);
                    }
                    if (g_batchChooseImageButton) {
                        const auto selectedBatch = SelectedBatchRef();
                        EnableWindow(g_batchChooseImageButton,
                            selectedBatch && selectedBatch->first == UnifiedLayerKind::Image);
                    }
                }
            }
            UpdatePsdWorkspaceReadinessUiState();
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            // Even when the bounded composite could not be generated, the parsed
            // document and complete editor shell are now in a stable state. Reveal
            // once and let the editor show its explicit preview error instead of
            // leaving the Viewer loading overlay up forever.
            NotifyHostPsdReady(true);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview,
                metricsContext,
                previewReady ? L"received" : L"failed");
            return 0;
        }

        case WM_APP_LAYER_THUMB_READY: {
            std::unique_ptr<LayerThumbReady> ready(reinterpret_cast<LayerThumbReady*>(lParam));
            if (!ready) return 0;

            // A text-move proxy is prepared from immutable source glyph and
            // background pixels. Other document revisions do not invalidate
            // that proof; only session/document ownership does. Ordinary image
            // previews remain revision-bound so stale pixels cannot appear.
            const bool stale =
                ready->sessionGeneration != g_sessionGeneration ||
                ready->documentGeneration != g_documentGeneration ||
                (!ready->textMoveProxyOnly && ready->revision != g_currentRevision);
            {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbPending.erase(ready->key);
                if (!stale && !ready->interactionSourceOnly && ready->bitmap)
                    g_layerThumbCache[ready->key] = ready->bitmap;
                if (g_layerThumbCache.size() > 256) g_layerThumbCache.clear();
            }
            if (stale) return 0;
            if (ready->textMoveProxyOnly) {
                // The source is immutable for this document generation. Only
                // the selected text target may replace its bounded cache.
                if (g_doc && g_selectedLayer >= 0 &&
                    ready->sourceIndex == static_cast<size_t>(g_selectedLayer)) {
                    if (!ready->textMoveProxy &&
                        TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) &&
                        g_textMoveProxy) {
                        return 0;
                    }
                    g_textMoveProxyDocument = g_documentGeneration;
                    g_textMoveProxyLayer = g_selectedLayer;
                    g_textMoveProxy = std::move(ready->textMoveProxy);
                    g_textMoveBackgroundBitmap.Reset();
                    g_textMoveGlyphBitmap.Reset();
                    if (!g_textEditPending && !g_imageInteractionBaseline) LoadLayerIntoUi(g_selectedLayer);
                    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                }
                return 0;
            }
            if (ready->interactionSourceOnly) {
                if (g_doc && ready->sourceIndex < g_doc->imageLayerCount() && ready->interactionSource) {
                    bool keepSource = g_selectedImageLayer == static_cast<int>(ready->sourceIndex);
                    size_t cachedOverlappingSources = 0;
                    if (!keepSource && g_selectedImageLayer >= 0 &&
                        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                        const auto& selected = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                        const double roiLeft = std::min(selected.originalContainer.x, static_cast<double>(selected.left));
                        const double roiTop = std::min(selected.originalContainer.y, static_cast<double>(selected.top));
                        const double roiRight = std::max(
                            selected.originalContainer.x + selected.originalContainer.width, static_cast<double>(selected.right));
                        const double roiBottom = std::max(
                            selected.originalContainer.y + selected.originalContainer.height, static_cast<double>(selected.bottom));
                        const auto& candidate = g_doc->imageInfo(ready->sourceIndex);
                        keepSource = candidate.visible && candidate.right > roiLeft && candidate.left < roiRight &&
                            candidate.bottom > roiTop && candidate.top < roiBottom;
                        if (keepSource) {
                            for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
                                if (i == static_cast<size_t>(g_selectedImageLayer)) continue;
                                const auto& image = g_doc->imageInfo(i);
                                if (image.visible && image.right > roiLeft && image.left < roiRight &&
                                    image.bottom > roiTop && image.top < roiBottom && image.interactionSourcePreview)
                                    ++cachedOverlappingSources;
                            }
                            if (cachedOverlappingSources >= 8) keepSource = false;
                        }
                    }
                    if (keepSource) {
                        auto& image = g_doc->imageInfo(ready->sourceIndex);
                        image.interactionSourcePreview = std::move(ready->interactionSource);
                        InvalidateFastInteractionBackdrop();
                        if (g_selectedImageLayer == static_cast<int>(ready->sourceIndex)) {
                            if (!image.sourceImage) {
                                g_previewSourceBitmapDirty = true;
                                g_previewD2dSourceBitmap.Reset();
                            }
                            LoadImageLayerIntoUi(g_selectedImageLayer);
                            SetPsdOperationStatus(L"图层交互预览已准备完成。");
                        }
                    }
                } else if (g_selectedImageLayer == static_cast<int>(ready->sourceIndex)) {
                    SetPsdOperationStatus(L"无法准备图层交互预览；该图层的变换操作暂时不可用。");
                }
                return 0;
            }

            if (g_layerList) InvalidateRect(g_layerList, nullptr, FALSE);
            if (g_batchList && IsWindowVisible(g_batchList)) InvalidateRect(g_batchList, nullptr, FALSE);
            return 0;
        }

        case WM_APP_IMAGE_PREVIEW_READY: {
            std::unique_ptr<PreviewAsyncResult> result(
                reinterpret_cast<PreviewAsyncResult*>(lParam));
            if (!result) return 0;
            const auto metricsContext = PsdMetricsContext(
                result->sessionGeneration,
                result->documentGeneration,
                result->requestGeneration,
                result->layer,
                result->revision);
            const bool currentPreviewGeneration =
                result->generation == g_previewGeneration.load(std::memory_order_relaxed);
            if (currentPreviewGeneration) g_previewAsyncPending = false;
            if (!currentPreviewGeneration ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_previewGeneration.load(std::memory_order_relaxed) ||
                result->revision != g_currentRevision || !g_doc ||
                result->operationKind != DescribePreviewOperation(*g_doc).kind) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
                if (!g_readyNotificationPending && !g_psdOpenBusy && !PsdPreviewPending() &&
                    !g_previewAsyncPending)
                    KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                return 0;
            }
            if (!g_readyNotificationPending && !g_psdOpenBusy && !PsdPreviewPending())
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);


            g_textMoveProxyLive = false;
            if (result->nativeBase) {
                g_imageNativeBasePreview = std::move(result->nativeBase);
            }
            if (result->exactReady) {
                g_imageCompositedPreview = std::move(result->exactPreview);
                g_imagePreviewBgra = std::move(result->exactBgra);
                g_imageStackApproxNote = std::move(result->exactNote);
                g_textOverflowWarnings = std::move(result->overflowWarnings);
                g_textOverflowGeneration = result->generation;
                g_textOverflowSession = result->sessionGeneration;
                g_textOverflowDocument = result->documentGeneration;
                g_textOverflowRevision = result->revision;
                RefreshTextOverflowWarningUi();
                g_previewExactBitmapDirty = true;
                g_previewD2dExactBitmap.Reset();
                g_previewGpuLive = false;
                UpdateImagePreviewHint();
            }
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview,
                metricsContext,
                result->exactReady ? L"received" : L"failed");
            return 0;
        }

        case WM_TIMER:
            if (wParam == IDT_PSD_FONT_CATALOG) {
                const bool completed = PollFontCatalog();
                if (completed || !g_fontCatalogTask.valid()) {
                    KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
                    if (g_fontCatalogReady) PopulateFontCombo();
                    if (g_doc && g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
                }
                return 0;
            }
            if (wParam == IDT_PSD_ASYNC_RECOVERY) {
                HandlePsdAsyncDeliveryRecovery();
                return 0;
            }
            if (g_imagePreviewSettleTimerId && wParam == g_imagePreviewSettleTimerId) {
                KillImagePreviewSettleTimer(hwnd);
                if (g_imageInteractionBaseline && !g_previewDragging &&
                    !g_previewScaleFramePending) {
                    CommitImageInteractionUiFeedback();
                    EndFastImageInteraction(g_previewFastInteraction);
                }
                return 0;
            }
            if (wParam == IDT_IMAGE_EXACT_PREVIEW_QUEUE) {
                KillTimer(hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
                if (!g_previewFastInteraction && g_doc &&
                    (HasPendingImagePreviewEdit() || g_doc->hasVisualTextEdit())) {
                    QueueExactPreviewAsync();
                }
                return 0;
            }
            if (wParam == IDT_IMAGE_SCALE_FRAME) {
                StopImageScaleFrameTimer();
                ApplyPendingImageScaleFrame(true);
                return 0;
            }
            break;

        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            if (PsdPreviewPending()) {
                DragFinish(drop);
                return 0;
            }
            wchar_t path[32768]{};
            if (DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path))) > 0) {
                std::filesystem::path p(path);
                auto ext = Lower(p.extension().wstring());
                if (PsdCanMutate() && g_workspaceTool == PsdWorkspaceTool::Batch &&
                    (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" || ext == L".tif" || ext == L".tiff")) {
                    const auto selected = SelectedBatchRef();
                    if (selected && selected->first == UnifiedLayerKind::Image) {
                        SetWindowTextW(g_batchNewContentEdit, path);
                        StageBatchCurrentRow();
                    }
                } else if (ext == L".psd" || ext == L".psb") {
                    OpenPsd(path);
                } else if (PsdCanMutate() && g_editorMode == 1 && g_doc && g_selectedImageLayer >= 0 &&
                           (ext == L".png" || ext == L".jpg" || ext == L".jpeg" ||
                            ext == L".bmp" || ext == L".tif" || ext == L".tiff")) {
                    PrepareReplacementForCurrentImage(path);
                } else {
                    MessageBoxW(hwnd,
                        L"请拖入 PSD/PSB；选中左侧可替换图像/智能对象后，也可以直接拖入 JPG/PNG/BMP/TIFF。",
                        L"PSD 编辑 Demo", MB_OK | MB_ICONINFORMATION);
                }
            }
            DragFinish(drop);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            // The preview owns Inspector, History and canvas wheel behavior.
            // A focused tool button can receive WM_MOUSEWHEEL first; once it
            // bubbles here, route it through the same preview transaction path.
            if (ScrollPropertyWheel(wParam, lParam)) return 0;
            if (g_imagePreview && IsWindow(g_imagePreview)) {
                SendMessageW(g_imagePreview, WM_MOUSEWHEEL, wParam, lParam);
                return 0;
            }
            break;
        }
        case WM_VSCROLL: {
            if (!PsdCanBrowse()) return 0;
            if (reinterpret_cast<HWND>(lParam) != g_propertyScrollBar) break;
            const int code = LOWORD(wParam);
            SCROLLINFO info{sizeof(SCROLLINFO), SIF_TRACKPOS}; GetScrollInfo(g_propertyScrollBar, SB_CTL, &info);
            if (code == SB_THUMBTRACK || code == SB_THUMBPOSITION) g_propertyScroll = info.nTrackPos;
            else if (code == SB_LINEUP) g_propertyScroll -= 36;
            else if (code == SB_LINEDOWN) g_propertyScroll += 36;
            else if (code == SB_PAGEUP) g_propertyScroll -= 120;
            else if (code == SB_PAGEDOWN) g_propertyScroll += 120;
            else if (code == SB_TOP) g_propertyScroll = 0;
            else if (code == SB_BOTTOM) g_propertyScroll = g_propertyScrollMaximum;
            Layout(hwnd); return 0;
        }
        case WM_HSCROLL: {
            if (!PsdCanMutate()) return 0;
            if (reinterpret_cast<HWND>(lParam) == g_imageScaleTrack && !g_loadingUi &&
                g_doc && g_selectedImageLayer >= 0) {
                const size_t imageIndex = static_cast<size_t>(g_selectedImageLayer);
                const bool imageOwnsContainer =
                    g_doc->imageInfo(imageIndex).containerMode == ContainerMode::Removed;
                if (g_doc->imageContentTransformCapability(imageIndex) ||
                    (imageOwnsContainer && g_doc->imageContainerTransformCapability(imageIndex))) {
                    const int scrollCode = LOWORD(wParam);
                    BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer)
                        return 0;
                    g_previewScaleLatestPos = static_cast<int>(
                        SendMessageW(g_imageScaleTrack, TBM_GETPOS, 0, 0));
                    g_previewScaleFramePending = true;

                    const bool thumbGesture =
                        scrollCode == TB_THUMBTRACK || scrollCode == TB_THUMBPOSITION;
                    if (g_previewFastInteraction) {
                        if (scrollCode == TB_ENDTRACK || !thumbGesture) {
                            // Flush the final thumb position before committing the
                            // single gesture. Line/page clicks are discrete operations.
                            StopImageScaleFrameTimer();
                            ApplyPendingImageScaleFrame();
                            CommitImageInteractionUiFeedback();
                            EndFastImageInteraction(true);
                        } else {
                            // Latest-only thumb tracking: a dense stream of HSCROLL
                            // messages collapses to one transform/GPU invalidation per
                            // 8ms frame instead of propagating every intermediate value.
                            if (!ScheduleImageScaleFrame()) ApplyPendingImageScaleFrame(true);
                        }
                    } else {
                        StopImageScaleFrameTimer();
                        ApplyPendingImageScaleFrame(true);
                        if (!thumbGesture || scrollCode == TB_ENDTRACK)
                            EndFastImageInteraction(false);
                    }
                }
                return 0;
            }
            break;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            const bool browseCommand = id == IDC_CLOSE_BUTTON ||
                id == IDC_LAYER_SEARCH_EDIT || id == IDC_LAYER_LIST ||
                id == IDC_LAYER_VIEW_FILTER || id == IDC_LAYER_TARGET_MENU || id == IDC_LAYER_ALIAS_EDIT ||
                id == IDC_TOOL_SELECT_MOVE || id == IDC_TOOL_TEXT ||
                id == IDC_TOOL_IMAGE || id == IDC_TOOL_TRANSFORM ||
                id == IDC_TOOL_BATCH;
            const bool recoveryCommand = (id == IDC_UNDO && CanRecoverFailedPreview()) ||
                (id == IDC_TEXT_CANCEL && CanCancelFailedTextEdit());
            if (!PsdCanMutate() && !browseCommand && !recoveryCommand) return 0;

            if (id==IDC_MORE_COMMANDS && code==BN_CLICKED) {
                HMENU menu=CreatePopupMenu(),file=CreatePopupMenu(),edit=CreatePopupMenu();
                if (!menu||!file||!edit) {for (HMENU m : {menu,file,edit}) if (m) DestroyMenu(m);return 0;}
                const auto add=[](HMENU m,HWND control) {
                    wchar_t caption[128]{};GetWindowTextW(control,caption,128);
                    AppendMenuW(m,MF_STRING|(IsWindowEnabled(control)?0:MF_GRAYED),GetDlgCtrlID(control),caption);
                };
                for (HWND h : {g_saveOriginalButton,g_saveButton,g_imageExportButton}) add(file,h);
                AppendMenuW(file,MF_SEPARATOR,0,nullptr);add(file,g_closeButton);
                for (HWND h : {g_undoButton,g_redoButton}) add(edit,h);
                AppendMenuW(edit,MF_SEPARATOR,0,nullptr);
                for (HWND h : {g_renderToImageButton,g_containerAdjustButton,g_containerRemoveButton}) add(edit,h);
                AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(file),L"文件");
                AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(edit),L"编辑");
                RECT r{};GetWindowRect(g_moreCommandsButton,&r);
                const UINT command=fasticc::TrackTogglePopupMenuEx(
                    menu, 0u, r.right, r.top, hwnd, g_moreCommandsButton, g_popupToggleGuard);
                DestroyMenu(menu);if (command) SendMessageW(hwnd,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);return 0;
            }

            if (code == BN_CLICKED) {
                if (id == IDC_TOOL_SELECT_MOVE) { SetWorkspaceTool(PsdWorkspaceTool::SelectMove); return 0; }
                if (id == IDC_TOOL_TEXT) { SetWorkspaceTool(PsdWorkspaceTool::Text); return 0; }
                if (id == IDC_TOOL_IMAGE) { SetWorkspaceTool(PsdWorkspaceTool::ImageReplace); return 0; }
                if (id == IDC_TOOL_TRANSFORM) { SetWorkspaceTool(PsdWorkspaceTool::Transform); return 0; }
                if (id == IDC_TOOL_BATCH) { SetWorkspaceTool(PsdWorkspaceTool::Batch); return 0; }
                if (id == IDC_CLIPPING_MOVE_INDEPENDENT || id == IDC_CLIPPING_MOVE_LINKED) {
                    if (id == IDC_CLIPPING_MOVE_LINKED && g_doc) {
                        const auto ref = CurrentUnifiedSelectionRef();
                        size_t stackIndex = 0;
                        bool isBase = false;
                        if (ref && ref->kind == UnifiedLayerKind::Text &&
                            ref->sourceIndex < g_doc->layerCount()) {
                            const auto& li = g_doc->info(ref->sourceIndex);
                            stackIndex = li.stackIndex;
                            isBase = li.clipping == 0;
                        } else if (ref && ref->kind == UnifiedLayerKind::Image &&
                                   ref->sourceIndex < g_doc->imageLayerCount()) {
                            const auto& ii = g_doc->imageInfo(ref->sourceIndex);
                            stackIndex = ii.stackIndex;
                            isBase = ii.clipping == 0;
                        }
                        if (!isBase || !HasDeclaredAttachedChildren(*g_doc, stackIndex)) {
                            SetPsdOperationStatus(L"请选择一个带剪贴子图层的基底图层来启用关联移动。");
                            return 0;
                        }
                        std::wstring reason;
                        if (!AttachedChildrenCanTransform(*g_doc, stackIndex, &reason)) {
                            SetPsdOperationStatus(reason);
                            return 0;
                        }
                    }
                    g_clippingMoveMode = id == IDC_CLIPPING_MOVE_LINKED
                        ? PsdClippingMoveMode::Linked : PsdClippingMoveMode::Independent;
                    SetPsdOperationStatus(g_clippingMoveMode == PsdClippingMoveMode::Linked
                        ? L"关联移动已启用：移动剪贴基底时，可变换的剪贴子图层会一起移动，并共用一条历史记录。"
                        : L"独立移动已启用：只移动当前图层，剪贴子图层保留自己的坐标。");
                    InvalidateOwnerDrawButton(g_clippingIndependentButton);
                    InvalidateOwnerDrawButton(g_clippingLinkedButton);
                    return 0;
                }
                if (id == IDC_CLIPPING_MOVE_CANCEL) {
                    if (g_imageInteractionBaseline || g_previewDragging || g_previewFastInteraction)
                        CancelPsdImageInteraction();
                    g_clippingMoveMode = PsdClippingMoveMode::Independent;
                    SetPsdOperationStatus(L"已取消当前移动并恢复独立移动。");
                    InvalidateOwnerDrawButton(g_clippingIndependentButton);
                    InvalidateOwnerDrawButton(g_clippingLinkedButton);
                    return 0;
                }
                if (id == IDC_TEXT_CANCEL) { CancelPendingTextEdit(); return 0; }
                if (id == IDC_TEXT_CONFIRM) { ConfirmPendingTextEdit(); return 0; }
                if (id == IDC_UNDO) { UndoPsdOperation(); return 0; }
                if (id == IDC_REDO) { RedoPsdOperation(); return 0; }
                if (id == IDC_RENDER_TO_IMAGE) { RenderAsImageAndEdit(); return 0; }
                if (id == IDC_CONTAINER_ADJUST) { SetWorkspaceTool(PsdWorkspaceTool::Transform); LoadContainerControls(); return 0; }
                if (id == IDC_CONTAINER_REMOVE) { RemoveCurrentContainer(); Layout(hwnd); return 0; }
                if (id == IDC_CONTAINER_RESTORE) { RestoreCurrentContainer(); Layout(hwnd); return 0; }
                if (id == IDC_CONTAINER_LOCK && g_doc && g_selectedImageLayer >= 0) {
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    ii.containerAspectLocked = !ii.containerAspectLocked;
                    SetWindowTextW(g_containerLockButton, ii.containerAspectLocked ? L"锁定比例" : L"自由比例");
                    InvalidateRect(g_containerLockButton, nullptr, TRUE);
                    return 0;
                }
                if (id == IDC_TEXT_COLOR && g_doc && g_selectedLayer >= 0) {
                    CHOOSECOLORW cc{};
                    static COLORREF custom[16]{};
                    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    const COLORREF initial = RGB(
                        static_cast<BYTE>(std::clamp(li.editedFillR, 0.0, 1.0) * 255.0),
                        static_cast<BYTE>(std::clamp(li.editedFillG, 0.0, 1.0) * 255.0),
                        static_cast<BYTE>(std::clamp(li.editedFillB, 0.0, 1.0) * 255.0));
                    cc.lStructSize = sizeof(cc); cc.hwndOwner = hwnd; cc.rgbResult = initial;
                    cc.lpCustColors = custom; cc.Flags = CC_FULLOPEN | CC_RGBINIT;
                    if (ChooseColorW(&cc)) {
                        if (!BeginPendingTextEdit()) return 0;
                        auto& editable = g_doc->info(static_cast<size_t>(g_selectedLayer));
                        editable.editedFillR = GetRValue(cc.rgbResult) / 255.0;
                        editable.editedFillG = GetGValue(cc.rgbResult) / 255.0;
                        editable.editedFillB = GetBValue(cc.rgbResult) / 255.0;
                        RecomputeTextLayerDirty(editable);
                        RefreshTextOverflowWarningUi();
                        ScheduleExactPreviewAsync();
                        UpdateDirtyStatus();
                    }
                    return 0;
                }
            }

            if (id == IDC_BATCH_SEARCH && code == EN_CHANGE && !g_loadingUi) { PopulateBatchList(); return 0; }
            if (id == IDC_BATCH_FILTER && code == CBN_SELCHANGE && !g_loadingUi) { PopulateBatchList(); return 0; }
            if (id == IDC_BATCH_CHOOSE_IMAGE && code == BN_CLICKED) { ChooseBatchImage(); return 0; }
            if (id == IDC_BATCH_STAGE && code == BN_CLICKED) { StageBatchCurrentRow(); return 0; }
            if (id == IDC_BATCH_CANCEL && code == BN_CLICKED) {
                g_batchPending.clear(); SetWindowTextW(g_batchNewContentEdit, L""); PopulateBatchList();
                SetWorkspaceTool(PsdWorkspaceTool::SelectMove); return 0;
            }
            if (id == IDC_BATCH_CONFIRM && code == BN_CLICKED) { ConfirmBatchEdits(); return 0; }

            if (id == IDC_CLOSE_BUTTON && code == BN_CLICKED) {
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (id == IDC_LAYER_SEARCH_EDIT && code == EN_CHANGE && !g_loadingUi) {
                g_revealedLayerStack.reset();
                ApplyLayerFilterPreserveSelection(true);
                return 0;
            }
            if (id == IDC_LAYER_VIEW_FILTER && code == CBN_SELCHANGE && !g_loadingUi) {
                const int selected = static_cast<int>(SendMessageW(g_layerViewFilter, CB_GETCURSEL, 0, 0));
                if (selected >= 0 && selected <= static_cast<int>(LayerViewFilter::Protected)) {
                    g_layerView = static_cast<LayerViewFilter>(selected);
                    g_revealedLayerStack.reset();
                    ApplyLayerFilterPreserveSelection(true);
                }
                return 0;
            }
            if (id == IDC_LAYER_TARGET_MENU && code == BN_CLICKED && PsdCanBrowse()) {
                const auto ref = CurrentUnifiedSelectionRef();
                if (!ref || g_textEditPending) return 0;
                const auto documentGeneration = g_documentGeneration;
                const auto sessionGeneration = g_sessionGeneration;
                HMENU menu = CreatePopupMenu();
                if (!menu) return 0;
                AppendMenuW(menu, MF_STRING, 1, L"加入快速编辑目标 / 常用");
                AppendMenuW(menu, MF_STRING, 2, L"从快速编辑目标排除");
                AppendMenuW(menu, MF_STRING, 3, L"恢复自动分类");
                RECT r{}; GetWindowRect(g_layerTargetMenu, &r);
                const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN,
                    r.left, r.bottom, 0, hwnd, nullptr);
                DestroyMenu(menu);
                if (cmd && PsdCanBrowse() && !g_textEditPending &&
                    documentGeneration == g_documentGeneration && sessionGeneration == g_sessionGeneration)
                    SetQuickLayerTarget(*ref, cmd == 3 ? std::nullopt : std::optional<bool>(cmd == 1));
                return 0;
            }
            if (id == IDC_LAYER_ALIAS_EDIT && code == EN_CHANGE && !g_loadingUi && PsdCanBrowse()) {
                const auto ref = CurrentUnifiedSelectionRef();
                if (ref) {
                    const auto alias = GetWindowTextString(g_layerAliasEdit);
                    if (alias.empty()) g_layerAliases.erase(ref->stackIndex);
                    else g_layerAliases[ref->stackIndex] = alias;
                    g_layerViewPreferencesDirty = true;
                    RefreshUnifiedLayerRow(ref->kind, ref->sourceIndex);
                }
                return 0;
            }
            if (id == IDC_LAYER_ALIAS_EDIT && code == EN_KILLFOCUS && !g_loadingUi) {
                SaveLayerViewPreferences();
                return 0;
            }
            if (id == IDC_REPLACE_CURRENT_BUTTON && code == BN_CLICKED) {
                ReplaceTextFromSearch(false);
                return 0;
            }
            if (id == IDC_REPLACE_ALL_BUTTON && code == BN_CLICKED) {
                ReplaceTextFromSearch(true);
                return 0;
            }
            if (id == IDC_FONT_SEARCH_EDIT && code == EN_CHANGE && !g_loadingUi) {
                PopulateFontComboFiltered(GetWindowTextString(g_fontSearchEdit));
                return 0;
            }

            if (id == IDC_LAYER_LIST && code == LBN_DBLCLK) {
                const int row = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
                if (row >= 0 && static_cast<size_t>(row) < g_unifiedLayers.size()) {
                    const auto ref = g_unifiedLayers[static_cast<size_t>(row)];
                    if (ref.group && g_layerView == LayerViewFilter::All && !g_textEditPending &&
                        GetWindowTextString(g_layerSearchEdit).empty()) {
                        if (!g_collapsedGroupStackIndices.erase(ref.stackIndex))
                            g_collapsedGroupStackIndices.insert(ref.stackIndex);
                        ApplyLayerFilterPreserveSelection(false);
                    }
                }
                return 0;
            }

            if (id == IDC_LAYER_LIST && code == LBN_SELCHANGE) {
                if (g_textEditPending) {
                    for (size_t i = 0; i < g_unifiedLayers.size(); ++i) {
                        if (g_unifiedLayers[i].kind == UnifiedLayerKind::Text &&
                            g_unifiedLayers[i].sourceIndex == g_pendingTextLayerIndex) {
                            SendMessageW(g_layerList, LB_SETCURSEL, static_cast<WPARAM>(i), 0);
                            break;
                        }
                    }
                    SetFocus(g_textEdit);
                    return 0;
                }
                if (const auto ref = CurrentUnifiedSelectionRef()) SelectUnifiedLayerByRef(*ref);
                return 0;
            }

            if (id == IDC_LAYER_NAME_EDIT && code == EN_CHANGE && !g_loadingUi) {
                if (g_doc && g_selectedLayer >= 0) {
                    fasticc::ScopedPerformanceStage timing(
                        fasticc::PerformanceStage::PsdTextInput,
                        CurrentPsdMetricsContext(
                            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                    if (!BeginPendingTextEdit(false)) return 0;
                    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    li.editedName = GetWindowTextString(g_layerNameEdit);
                    li.nameChanged = li.editedName != li.originalName;
                    RecomputeTextLayerDirty(li);
                    RefreshUnifiedLayerRow(
                        UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
                    UpdateDirtyStatus();
                }
                return 0;
            }

            if (id == IDC_TEXT_EDIT && code == EN_CHANGE && !g_loadingUi) {
                if (g_doc && g_selectedLayer >= 0) {
                    fasticc::ScopedPerformanceStage timing(
                        fasticc::PerformanceStage::PsdTextInput,
                        CurrentPsdMetricsContext(
                            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                    if (!BeginPendingTextEdit()) return 0;
                    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    li.editedText = EditControlToPsdText(GetWindowTextString(g_textEdit));
                    RecomputeTextLayerDirty(li);
                    RefreshUnifiedLayerRow(
                        UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
                    UpdateFontStatusForLayer(li);
                    UpdateDirtyStatus();
                    RefreshTextOverflowWarningUi();
                    ScheduleExactPreviewAsync();
                }
                return 0;
            }

            if (id == IDC_FONT_SIZE_EDIT && code == EN_CHANGE && !g_loadingUi) {
                double value = 0.0;
                if (ParseFontSizeText(GetWindowTextString(g_fontSizeEdit), value)) {
                    ApplySelectedFontSize(value, false);
                }
                return 0;
            }
            if ((id == IDC_FONT_SIZE_MINUS || id == IDC_FONT_SIZE_PLUS) && code == BN_CLICKED) {
                if (g_doc && g_selectedLayer >= 0) {
                    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    const double step = (GetKeyState(VK_SHIFT) & 0x8000) ? 5.0 : 1.0;
                    ApplySelectedFontSize(li.editedFontSize + (id == IDC_FONT_SIZE_PLUS ? step : -step), true);
                }
                return 0;
            }

            if (id == IDC_FONT_COMBO && code == CBN_SELCHANGE) {
                OnFontSelectionChanged();
                return 0;
            }
            if (id == IDC_TEXT_ALIGN && code == CBN_SELCHANGE && !g_loadingUi && g_doc && g_selectedLayer >= 0) {
                fasticc::ScopedPerformanceStage timing(
                    fasticc::PerformanceStage::PsdTextInput,
                    CurrentPsdMetricsContext(
                        g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                if (!BeginPendingTextEdit()) return 0;
                const int sel = static_cast<int>(SendMessageW(g_textAlignCombo, CB_GETCURSEL, 0, 0));
                auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                li.editedJustification = sel == 2 ? 1 : (sel == 1 ? 2 : 0);
                RecomputeTextLayerDirty(li);
                RefreshTextOverflowWarningUi();
                ScheduleExactPreviewAsync();
                UpdateDirtyStatus();
                return 0;
            }

            if ((id == IDC_FONT_ADOBE_BUTTON || id == IDC_FONT_GOOGLE_BUTTON ||
                 id == IDC_FONT_WEB_BUTTON) && code == BN_CLICKED) {
                if (!g_fontSearchName.empty()) {
                    const std::string q = UrlEncodeUtf8(g_fontSearchName);
                    std::wstring url;
                    if (id == IDC_FONT_ADOBE_BUTTON) {
                        url = Utf8ToWide("https://fonts.adobe.com/search?query=" + q);
                    } else if (id == IDC_FONT_GOOGLE_BUTTON) {
                        url = Utf8ToWide("https://fonts.google.com/?query=" + q);
                    } else {
                        url = Utf8ToWide("https://www.bing.com/search?q=" + q + "+font+download");
                    }
                    OpenUrl(url);
                }
                return 0;
            }

            if (id == IDC_IMAGE_NAME_EDIT && code == EN_SETFOCUS && !g_loadingUi && g_doc) {
                g_imageNameBaseline = SnapshotPsdDocument(g_selectedImageLayer);
                if (!g_imageNameBaseline) SetPsdOperationStatus(L"无法创建图层名称撤销快照。");
                return 0;
            }
            if (id == IDC_IMAGE_NAME_EDIT && code == EN_KILLFOCUS && g_imageNameBaseline) {
                auto baseline = std::move(g_imageNameBaseline);
                CommitOperationFromBaseline(std::move(baseline), L"修改图层名");
                return 0;
            }
            if (id == IDC_IMAGE_NAME_EDIT && code == EN_CHANGE && !g_loadingUi) {
                if (g_doc && g_selectedImageLayer >= 0) {
                    if (!g_imageNameBaseline) {
                        g_imageNameBaseline = SnapshotPsdDocument(g_selectedImageLayer);
                        if (!g_imageNameBaseline) return 0;
                    }
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    ii.editedName = GetWindowTextString(g_imageNameEdit);
                    ii.nameChanged = ii.editedName != ii.originalName;
                    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr ||
                               ImageContentTransformChanged(ii) || ImageContainerChanged(ii);
                    RefreshUnifiedLayerRow(
                        UnifiedLayerKind::Image, static_cast<size_t>(g_selectedImageLayer));
                    UpdateDirtyStatus();
                }
                return 0;
            }

            if ((id == IDC_IMAGE_OFFSET_X || id == IDC_IMAGE_OFFSET_Y || id == IDC_IMAGE_ROTATION) &&
                code == EN_KILLFOCUS && !g_loadingUi && g_doc && g_selectedImageLayer >= 0) {
                double x=0.0, y=0.0, rotation=0.0;
                if (ParseDoubleControl(g_imageOffsetXEdit, x) && ParseDoubleControl(g_imageOffsetYEdit, y) &&
                    ParseDoubleControl(g_imageRotationEdit, rotation)) {
                    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
                    if (!baseline) return 0;
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const bool imageOwnsContainer = ii.containerMode == ContainerMode::Removed;
                    if (imageOwnsContainer && !g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) return 0;
                    if (!imageOwnsContainer && !g_doc->imageContentTransformCapability(static_cast<size_t>(g_selectedImageLayer))) return 0;
                    const bool changed = imageOwnsContainer
                        ? (std::fabs(ii.currentContainer.x - x) > 1e-6 ||
                           std::fabs(ii.currentContainer.y - y) > 1e-6 ||
                           std::fabs(ii.currentContainer.rotation - rotation) > 1e-6)
                        : (std::fabs(ii.offsetX - x) > 1e-6 ||
                           std::fabs(ii.offsetY - y) > 1e-6 ||
                           std::fabs(ii.imageRotation - rotation) > 1e-6);
                    if (changed) {
                        if (imageOwnsContainer) {
                            ii.currentContainer.x = x;
                            ii.currentContainer.y = y;
                            ii.currentContainer.rotation = rotation;
                            SyncImageBoundsFromContainer(ii);
                        } else {
                            ii.offsetX = x; ii.offsetY = y; ii.imageRotation = rotation;
                        }
                        ii.pendingRaster.reset();
                        ii.dirty = true;
                        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty())
                            PropagateSharedSmartObjectEditState(static_cast<size_t>(g_selectedImageLayer), false);
                        CommitOperationFromBaseline(std::move(baseline), L"调整图片变换");
                        RebuildImagePreviewCache();
                        UpdateImageTransformUi();
                    }
                }
                return 0;
            }

            if ((id == IDC_CONTAINER_X || id == IDC_CONTAINER_Y || id == IDC_CONTAINER_W ||
                 id == IDC_CONTAINER_H || id == IDC_CONTAINER_ROTATION) && code == EN_KILLFOCUS && !g_loadingUi) {
                ApplyContainerControlsAsOperation();
                return 0;
            }

            if (id == IDC_IMAGE_CHOOSE_BUTTON && code == BN_CLICKED) {
                ChooseReplacementImage();
                return 0;
            }

            if (id == IDC_IMAGE_FIT_COMBO && code == CBN_SELCHANGE && !g_loadingUi) {
                if (g_doc && g_selectedImageLayer >= 0) {
                    const bool fast = BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline) return 0;
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const int mode = static_cast<int>(SendMessageW(g_imageFitCombo, CB_GETCURSEL, 0, 0));
                    if (mode >= 0 && mode <= static_cast<int>(ImageFitMode::Center)) ii.fitMode = static_cast<ImageFitMode>(mode);
                    ii.userScale = 1.0;
                    ii.offsetX = ii.offsetY = 0.0;
                    ii.imageRotation = 0.0;
                    ii.pendingRaster.reset();
                    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii);
                    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
                        PropagateSharedSmartObjectEditState(
                            static_cast<size_t>(g_selectedImageLayer), false);
                    }
                    UpdateImageTransformUi();
                    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
                    if (fast) EndFastImageInteraction(true);
                    else { RebuildImagePreviewCache(); EndFastImageInteraction(false); }
                    UpdateDirtyStatus();
                }
                return 0;
            }

            if (id == IDC_IMAGE_RESET_BUTTON && code == BN_CLICKED) {
                ResetCurrentImageTransform();
                return 0;
            }

            if (id == IDC_IMAGE_EXPORT_BUTTON && code == BN_CLICKED) {
                ExportImageModulePreview();
                return 0;
            }

            if (id == IDC_SAVE_ORIGINAL_BUTTON && code == BN_CLICKED) {
                SaveOriginalDocument();
                return 0;
            }
            if (id == IDC_SAVE_BUTTON && code == BN_CLICKED) {
                SaveDocument();
                return 0;
            }
            break;
        }

        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (hdr && hdr->hwndFrom == g_layerTooltip && hdr->code == TTN_NEEDTEXTW) {
                auto* display = reinterpret_cast<NMTTDISPINFOW*>(lParam);
                g_layerTooltipText.clear();
                if (g_layerList && g_doc) {
                    POINT point{};
                    GetCursorPos(&point);
                    ScreenToClient(g_layerList, &point);
                    const LRESULT hit = SendMessageW(g_layerList, LB_ITEMFROMPOINT, 0,
                        MAKELPARAM(point.x, point.y));
                    const int row = HIWORD(hit) ? -1 : static_cast<int>(LOWORD(hit));
                    if (row >= 0 && static_cast<size_t>(row) < g_unifiedLayers.size()) {
                        const auto& ref = g_unifiedLayers[static_cast<size_t>(row)];
                        g_layerTooltipText = UnifiedLayerPrimaryName(ref) + L"\n" +
                            UnifiedLayerDetailLine(ref);
                    }
                }
                display->lpszText = g_layerTooltipText.empty()
                    ? const_cast<LPWSTR>(L"") : g_layerTooltipText.data();
                return 0;
            }
            if (hdr && hdr->hwndFrom == g_batchList && hdr->code == NM_CUSTOMDRAW) {
                auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM) && cd->iSubItem == 1) {
                    const int row = static_cast<int>(cd->nmcd.dwItemSpec);
                    LVITEMW item{}; item.mask = LVIF_PARAM; item.iItem = row;
                    if (ListView_GetItem(g_batchList, &item)) {
                        UnifiedLayerKind kind{}; size_t index=0;
                        if (DecodeBatchKey(static_cast<size_t>(item.lParam), kind, index)) {
                            UnifiedLayerRef ref{}; ref.kind=kind; ref.sourceIndex=index;
                            if (kind == UnifiedLayerKind::Text && index < g_doc->layerCount()) ref.stackIndex=g_doc->info(index).stackIndex;
                            else if (kind == UnifiedLayerKind::Image && index < g_doc->imageLayerCount()) ref.stackIndex=g_doc->imageInfo(index).stackIndex;
                            auto thumb = CachedLayerThumb(ref);
                            if (!thumb) RequestLayerThumbAsync(ref);
                            RECT cell{}; ListView_GetSubItemRect(g_batchList, row, 1, LVIR_BOUNDS, &cell);
                            HBRUSH bg = CreateSolidBrush((cd->nmcd.uItemState & CDIS_SELECTED) ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kSurfaceCard);
                            FillRect(cd->nmcd.hdc, &cell, bg); DeleteObject(bg);
                            if (thumb && thumb->width && thumb->height && !thumb->bgra.empty()) {
                                const int cellHeight = static_cast<int>(cell.bottom - cell.top);
                                const int cellWidth = static_cast<int>(cell.right - cell.left);
                                const int maxSide = std::max(16, std::min(cellHeight - 6, cellWidth - 8));
                                const double scale = std::min(static_cast<double>(maxSide)/thumb->width, static_cast<double>(maxSide)/thumb->height);
                                const int dw = std::max(1, static_cast<int>(std::lround(thumb->width*scale)));
                                const int dh = std::max(1, static_cast<int>(std::lround(thumb->height*scale)));
                                const int dx = cell.left + (cell.right-cell.left-dw)/2;
                                const int dy = cell.top + (cell.bottom-cell.top-dh)/2;
                                BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
                                bmi.bmiHeader.biWidth=static_cast<LONG>(thumb->width); bmi.bmiHeader.biHeight=-static_cast<LONG>(thumb->height);
                                bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
                                SetStretchBltMode(cd->nmcd.hdc, HALFTONE);
                                StretchDIBits(cd->nmcd.hdc, dx,dy,dw,dh, 0,0,thumb->width,thumb->height, thumb->bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                            }
                            return CDRF_SKIPDEFAULT;
                        }
                    }
                }
            }
            if (hdr && hdr->hwndFrom == g_batchList && hdr->code == LVN_ITEMCHANGED) {
                const auto selected = SelectedBatchRef();
                if (selected) {
                    const size_t key = BatchKey(selected->first, selected->second);
                    const auto it = g_batchPending.find(key);
                    const std::wstring value = it == g_batchPending.end() ? L"" : it->second.newContent;
                    g_loadingUi = true;
                    SetWindowTextW(g_batchNewContentEdit, value.c_str());
                    g_loadingUi = false;
                    EnableWindow(g_batchChooseImageButton, selected->first == UnifiedLayerKind::Image ? TRUE : FALSE);
                }
                return 0;
            }
            break;
        }

        case WM_KEYDOWN: {
            if (!PsdCanMutate() && wParam != VK_ESCAPE && wParam != VK_F1 &&
                !(wParam == 'Z' && CanRecoverFailedPreview()))
                return 0;
            const bool ctrl = g_controlledSaveSequenceActive && PsdControlledGuiValidationMode()
                ? g_controlledSaveCtrl : (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = g_controlledSaveSequenceActive && PsdControlledGuiValidationMode()
                ? g_controlledSaveShift : (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_F1 && !ctrl && GetFocus() == hwnd && !GetCapture()) {
                MessageBoxW(hwnd,
                    L"PSD 编辑\n左侧选择工具，右侧查看图层与属性；历史面板撤销或重做。\nCtrl+Z 撤销；Ctrl+Y 或 Ctrl+Shift+Z 重做。\n使用文件菜单保存、保存副本或导出。Esc/关闭会保护尚未保存的修改；文本编辑请先完成或取消当前输入。",
                    L"PSD 帮助", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (g_previewDragging || g_imageInteractionBaseline || g_previewFastInteraction) {
                    CancelPsdImageInteraction();
                    return 0;
                }
                if (CanCancelFailedTextEdit()) { CancelPendingTextEdit(); return 0; }
                if (g_textEditPending) { CancelPendingTextEdit(); return 0; }
                if (g_workspaceTool == PsdWorkspaceTool::Batch) {
                    g_batchPending.clear();
                    if (g_batchNewContentEdit) SetWindowTextW(g_batchNewContentEdit, L"");
                    PopulateBatchList();
                    SetWorkspaceTool(PsdWorkspaceTool::SelectMove);
                    return 0;
                }
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (ctrl && ((shift && wParam == 'Z') || wParam == 'Y')) {
                RedoPsdOperation();
                return 0;
            }
            if (ctrl && wParam == 'Z') {
                UndoPsdOperation();
                return 0;
            }
            if (ctrl && wParam == 'S') {
                if (!g_textEditPending) {
                    if (shift) SaveDocument();
                    else SaveOriginalDocument();
                }
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            if (g_forceClose) {
                if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_EXIT_ANIMATION);
                g_exitAnimationActive = false;
                DestroyWindow(hwnd);
                return 0;
            }
            if (g_closing) return 0;
            if (!PsdCanMutate()) {
                // An exact-preview failure can leave a dirty, read-only
                // workspace. Never bypass the save gate and never trap the user.
                if (SessionDirty()) {
                    const int answer = PsdSaveMessageBox(hwnd,
                        L"当前 PSD 预览不可用，无法安全保存。\n\n确定 = 放弃未保存修改并退出\n取消 = 保留当前工作区",
                        L"退出 PSD 编辑", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
                    if (answer != IDOK) return 0;
                }
                BeginPsdExitAnimation(hwnd);
                return 0;
            }
            PreparePsdCloseInteraction(hwnd);
            StoreCurrentLayerEdits();
            StoreCurrentImageEdits();
            if (g_textEditPending) {
                SetFocus(g_textEdit);
                PsdSaveMessageBox(hwnd, L"当前文字修改还没有确定。请先点“确定”或“取消”。",
                            L"PSD 编辑", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (SessionDirty()) {
                const int answer = PsdSaveMessageBox(hwnd,
                    L"PSD 有未保存修改。\n\n是 = 保存并退出\n否 = 放弃并退出\n取消 = 继续编辑",
                    L"退出 PSD 编辑", MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
                if (answer == IDCANCEL) return 0;
                if (answer == IDYES) {
                    SaveOriginalDocument();
                    if (SessionDirty()) return 0;
                }
            }
            BeginPsdExitAnimation(hwnd);
            return 0;

        case WM_DESTROY: {
            SaveLayerViewPreferences();
            KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
            g_psdReadiness = PsdWorkspaceReadiness::Closing;
            CancelPsdImageInteraction();
            const std::uint64_t closingGeneration = g_sessionGeneration;
            const auto closeContext = CurrentPsdMetricsContext(
                g_psdOpenGeneration.load(std::memory_order_relaxed));
            {
                std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
                g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed);
                g_psdOpenPendingJob.reset();
            }
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, closeContext, L"close");
            g_psdOpenBusy = false;
            CancelLayerThumbWork();
            KillImagePreviewSettleTimer(hwnd);
            if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_ENTRY_ANIMATION);
            if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_EXIT_ANIMATION);
            StopImageScaleFrameTimer();
            StopPreviewWorker();
            DrainPsdAsyncMessages(hwnd);
            ReleasePreviewD2DTarget();
            g_previewD2dFactory.Reset();
            g_doc.reset();
            g_openPath.clear();
            g_openIdentity = {};
            g_openVersion = {};
            g_deferShowUntilReady = false;
            g_psdWorkspaceReadyInfoText.clear();
            g_readyNotified = false;
            g_readyNotificationPending = false;
            g_readyNotificationSuccess = true;
            ClearHostEntryPreview();
            if (g_uiFont) {
                DeleteObject(g_uiFont);
                g_uiFont = nullptr;
            }
            if (g_batchRowImageList) { ImageList_Destroy(g_batchRowImageList); g_batchRowImageList = nullptr; }
            if (g_panelBrush) { DeleteObject(g_panelBrush); g_panelBrush = nullptr; }
            if (g_editBrush) { DeleteObject(g_editBrush); g_editBrush = nullptr; }
            g_hwnd = nullptr;
            g_closing = false;
            g_closeAnimate = true;
            g_exitAnimationActive = false;
            g_exitAnimationStartRect = RECT{};
            g_exitAnimationStartedAt = 0u;
            g_hoveredOwnerDrawButton = nullptr;
            g_forceClose = false;
            if (g_parentHwnd && IsWindow(g_parentHwnd)) {
                PostMessageW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditClosed,
                             static_cast<WPARAM>(closingGeneration), 0);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Heavy PSD workers are process-lifetime services. Workspace close only cancels
// generations/queues and therefore never blocks the UI on join(). The same
// public shutdown API is used by Viewer teardown and this finalizer fallback.
struct PsdBackgroundWorkerFinalizer {
    ~PsdBackgroundWorkerFinalizer() {
        qiewer::psdedit::ShutdownNativeExecution();
    }
};
PsdBackgroundWorkerFinalizer g_psdBackgroundWorkerFinalizer;

} // namespace

namespace qiewer::psdedit {
namespace {
constexpr wchar_t kWorkspaceClassName[] = L"QiewerPsdQuickEditWorkspace";

bool EnsureWorkspaceClass(HINSTANCE instance) {
    WNDCLASSEXW existing{sizeof(existing)};
    if (GetClassInfoExW(instance, kWorkspaceClassName, &existing)) return true;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kWorkspaceClassName;
    if (RegisterClassExW(&wc)) return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}
} // namespace

HWND Open(const OpenOptions& options) {
    if (!options.parent || !IsWindow(options.parent) || options.path.empty()) return nullptr;
    if (g_hwnd && IsWindow(g_hwnd)) {
        if (!RequestClose(g_hwnd, true)) return nullptr;
        if (g_hwnd && IsWindow(g_hwnd)) return nullptr;
    }
    const HINSTANCE instance = options.instance ? options.instance :
        reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(options.parent, GWLP_HINSTANCE));
    if (!instance || !EnsureWorkspaceClass(instance)) return nullptr;

    g_parentHwnd = options.parent;
    g_instance = instance;
    g_sessionGeneration = options.generation;
    g_forceClose = false;
    g_closeAnimate = true;
    g_closing = false;
    g_exitAnimationActive = false;
    g_exitAnimationStartRect = RECT{};
    g_exitAnimationStartedAt = 0u;
    g_hoveredOwnerDrawButton = nullptr;
    g_entryAnimationStartedAt=0u;g_animateEntry=options.animateEntry;
    g_historyHeight=qiewer::editorshell::kHistoryHeight;g_historyScroll=0;g_historyCollapsed=false;g_historyDividerDragging=false;
    g_psdDocumentViewportReady = false;
    g_psdReadiness = PsdWorkspaceReadiness::Parsing;
    g_psdWorkspaceReadyInfoText.clear();
    g_deferShowUntilReady = options.deferShowUntilReady;
    g_compositePreviewDecoder = options.compositePreviewDecoder;
    g_readyNotified = false;
    g_readyNotificationPending = false;
    g_readyNotificationSuccess = true;
    g_hostImageRect = options.hostImageRect;
    g_hostImageRectValid = options.hostImageRectValid &&
        g_hostImageRect.right > g_hostImageRect.left &&
        g_hostImageRect.bottom > g_hostImageRect.top;
    ClearHostEntryPreview();
    const bool hostPreviewDimensionsValid =
        options.hostPreviewWidth != 0u && options.hostPreviewHeight != 0u &&
        options.hostPreviewWidth <= kHostPreviewMaxEdge &&
        options.hostPreviewHeight <= kHostPreviewMaxEdge;
    const std::size_t expectedHostPreviewBytes = hostPreviewDimensionsValid
        ? static_cast<std::size_t>(options.hostPreviewWidth) *
            static_cast<std::size_t>(options.hostPreviewHeight) * 4u
        : 0u;
    if (options.hostPreviewBgra && hostPreviewDimensionsValid &&
        expectedHostPreviewBytes != 0u && options.hostPreviewBytes >= expectedHostPreviewBytes) {
        g_hostEntryPreviewBgra.assign(
            options.hostPreviewBgra, options.hostPreviewBgra + expectedHostPreviewBytes);
        g_hostEntryPreviewWidth = options.hostPreviewWidth;
        g_hostEntryPreviewHeight = options.hostPreviewHeight;
        CompositePremultipliedBgraOverCheckerboard(
            g_hostEntryPreviewBgra, g_hostEntryPreviewWidth, g_hostEntryPreviewHeight);
    }

    RECT rc{};
    GetClientRect(options.parent, &rc);
    const DWORD workspaceStyle = WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS |
        (options.deferShowUntilReady ? 0u : WS_VISIBLE);
    HWND workspace = CreateWindowExW(
        WS_EX_CONTROLPARENT, kWorkspaceClassName, L"PSD 编辑",
        workspaceStyle,
        rc.left, rc.top, std::max<LONG>(1, rc.right - rc.left),
        std::max<LONG>(1, rc.bottom - rc.top),
        options.parent, nullptr, instance, nullptr);
    if (!workspace) return nullptr;

    OpenPsd(options.path, true);
    SetWindowPos(workspace, HWND_TOP, rc.left, rc.top,
                 std::max<LONG>(1, rc.right - rc.left),
                 std::max<LONG>(1, rc.bottom - rc.top),
                 options.deferShowUntilReady ? SWP_NOACTIVATE : SWP_SHOWWINDOW);
    if (!options.deferShowUntilReady) SetFocus(workspace);
    return workspace;
}

void Resize(HWND workspace, const RECT& parentClientRect) {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return;
    MoveWindow(workspace, parentClientRect.left, parentClientRect.top,
               std::max<LONG>(1, parentClientRect.right - parentClientRect.left),
               std::max<LONG>(1, parentClientRect.bottom - parentClientRect.top), TRUE);
    SetWindowPos(workspace, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void SetHostImageRect(HWND workspace, const RECT& imageRect) {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return;
    const bool valid = imageRect.right > imageRect.left && imageRect.bottom > imageRect.top;
    if (g_hostImageRectValid == valid && (!valid || EqualRect(&g_hostImageRect, &imageRect))) return;
    g_hostImageRect = imageRect;
    g_hostImageRectValid = valid;
    if (!g_psdDocumentViewportReady && g_imagePreview && IsWindow(g_imagePreview))
        InvalidateRect(g_imagePreview, nullptr, FALSE);
}

bool RequestClose(HWND workspace, bool animate) {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return true;
    if (g_closing) {
        if (animate) return true;
        g_forceClose = true;
        SendMessageW(workspace, WM_CLOSE, 0, 0);
        return !IsWindow(workspace);
    }
    g_closeAnimate = animate;
    SendMessageW(workspace, WM_CLOSE, 0, 0);
    return !IsWindow(workspace) || (animate && g_closing);
}

void ForceClose(HWND workspace) {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return;
    g_forceClose = true;
    SendMessageW(workspace, WM_CLOSE, 0, 0);
}

void ShutdownNativeExecution() noexcept {
    // Catalog work never owns a window; normal workspace close does not join.
    // Process shutdown does wait for the bounded, one-shot task to retire.
    if (g_fontCatalogTask.valid()) g_fontCatalogTask.wait();
    ShutdownLayerThumbWorkers();
    ShutdownPreviewWorker();
    ShutdownPsdOpenWorker();
}

bool SetControlledPreviewPostPause(bool enabled) noexcept {
    if (enabled && !PsdControlledGuiValidationMode()) return false;
    if (enabled) {
        g_controlledPreviewPostAccepted.store(false, std::memory_order_release);
        g_controlledPreviewPostPaused.store(false, std::memory_order_release);
    }
    g_controlledPreviewPostPause.store(enabled, std::memory_order_release);
    return true;
}

bool ControlledPreviewPostPaused() noexcept {
    return g_controlledPreviewPostPaused.load(std::memory_order_acquire);
}

bool ConsumeControlledPreviewPostAccepted() noexcept {
    return g_controlledPreviewPostAccepted.exchange(false, std::memory_order_acq_rel);
}

bool IsWorkspace(HWND hwnd) noexcept {
    return hwnd && hwnd == g_hwnd && IsWindow(hwnd);
}

bool IsClosing(HWND workspace) noexcept {
    return IsWorkspace(workspace) && g_closing;
}

bool IsDirty(HWND workspace) noexcept {
    return workspace && workspace == g_hwnd && IsWindow(workspace) && SessionDirty();
}

double CanvasZoomScale(HWND workspace) noexcept {
    return workspace && workspace == g_hwnd && IsWindow(workspace) ? g_canvasZoom : 0.0;
}

std::uint64_t Generation(HWND workspace) noexcept {
    return workspace && workspace == g_hwnd && IsWindow(workspace) ? g_sessionGeneration : 0;
}

#if defined(QIEWER_ENABLE_TEST_HOOKS)
static bool AwaitControlledFontCatalog(HWND workspace) {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace) || !PsdControlledGuiValidationMode()) return false;
    if (!g_fontCatalogReady && g_fontCatalogTask.valid()) {
        if (g_fontCatalogTask.wait_for(std::chrono::seconds(15)) != std::future_status::ready) return false;
        PollFontCatalog();
        if (g_fontCatalogReady) {
            KillTimer(workspace, IDT_PSD_FONT_CATALOG);
            PopulateFontCombo();
            if (g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
        }
    }
    return g_fontCatalogReady;
}

LRESULT RunControlledTextEditSequence(HWND workspace) {
    constexpr std::size_t kLongChars = 1024;
    int failures = 0;
    bool originalRestored = false;

    const auto emitComplete = [&](int resultFailures, bool restored) noexcept {
        try {
            auto context = CurrentPsdMetricsContext(
                g_previewGeneration.load(std::memory_order_relaxed), 0);
            if (!context.empty()) context += L" ";
            context += L"failures=" + std::to_wstring(resultFailures) +
                L" original_restored=" + std::to_wstring(restored ? 1 : 0) +
                L" long_chars=" + std::to_wstring(kLongChars);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdTextInput,
                context,
                L"controlled_sequence_complete");
        } catch (...) {
            // Diagnostic context must not change the controlled editor result.
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdTextInput,
                {},
                L"controlled_sequence_complete");
        }
    };

    wchar_t controlledValue[8]{};
    const DWORD controlledLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST", controlledValue,
        static_cast<DWORD>(std::size(controlledValue)));
    if (controlledLength != 1 || controlledValue[0] != L'1') {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    wchar_t rootText[32768]{};
    const DWORD rootLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
        static_cast<DWORD>(std::size(rootText)));
    if (!rootLength || rootLength >= std::size(rootText) || g_openPath.empty()) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    try {
        const auto sourceParent =
            std::filesystem::path(g_openPath).parent_path().lexically_normal();
        const auto controlledRoot =
            std::filesystem::path(rootText).lexically_normal();
        if (sourceParent.empty() || controlledRoot.empty() ||
            _wcsicmp(sourceParent.c_str(), controlledRoot.c_str()) != 0) {
            emitComplete(1, false);
            return static_cast<LRESULT>(-1);
        }
    } catch (...) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    if (!workspace || workspace != g_hwnd || !IsWindow(workspace) ||
        !g_doc || !g_readyNotified || g_psdOpenBusy || !g_textEdit ||
        !IsWindow(g_textEdit) || g_doc->layerCount() == 0 ||
        g_textEditPending || SessionDirty() || !AwaitControlledFontCatalog(workspace)) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    // Every visual-only property must reach the same preview/save predicate.
    LayerInfo visualCheck;
    visualCheck.nameChanged = true;
    if (HasVisualTextChange(visualCheck)) ++failures;
    visualCheck.fontSizeChanged = true;
    if (!HasVisualTextChange(visualCheck)) ++failures;
    visualCheck.fontSizeChanged = false;
    visualCheck.colorChanged = true;
    if (!HasVisualTextChange(visualCheck)) ++failures;
    visualCheck.colorChanged = false;
    visualCheck.alignmentChanged = true;
    if (!HasVisualTextChange(visualCheck)) ++failures;

    std::shared_ptr<ITextDocument> initialDocument;
    std::vector<PsdHistoryNode> initialUndoHistory;
    std::vector<PsdHistoryNode> initialRedoHistory;
    std::wstring initialTextZero;
    std::uint64_t initialRevision = g_currentRevision;
    std::uint64_t initialSavedRevision = g_savedRevision;
    int initialSelectedLayer = g_selectedLayer;
    int initialSelectedImageLayer = g_selectedImageLayer;
    int initialEditorMode = g_editorMode;
    bool stateCaptured = false;

    const auto sendCommand = [&](int id, HWND control) noexcept {
        if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return false;
        SendMessageW(
            workspace,
            WM_COMMAND,
            MAKEWPARAM(id, BN_CLICKED),
            reinterpret_cast<LPARAM>(control));
        return true;
    };

    const auto restoreState = [&]() noexcept {
        if (!stateCaptured) return;
        try {
            if (g_textEditPending) {
                sendCommand(IDC_TEXT_CANCEL, g_textCancelButton);
            }
        } catch (...) {
        }
        try {
            // These are local snapshots used only to return the controlled copy
            // to its entry state; the production editor keeps its existing
            // document/history owners and save path untouched.
            g_doc = initialDocument;
            g_undoHistory = initialUndoHistory;
            g_redoHistory = initialRedoHistory;
            g_currentRevision = initialRevision;
            g_savedRevision = initialSavedRevision;
            g_pendingTextBaseline.reset();
            g_textEditPending = false;
            g_selectedLayer = initialSelectedLayer;
            g_selectedImageLayer = initialSelectedImageLayer;
            g_editorMode = initialEditorMode;
            g_historyRestoreInProgress = false;
            if (g_doc) {
                ReloadWorkspaceAfterSnapshot(
                    initialEditorMode,
                    initialSelectedLayer,
                    initialSelectedImageLayer);
                SetEditorMode(initialEditorMode);
            }
            UpdateDirtyStatus();
        } catch (...) {
        }
    };

    try {
        initialDocument = g_doc->snapshot();
        initialUndoHistory = g_undoHistory;
        initialRedoHistory = g_redoHistory;
        initialTextZero = g_doc->info(0).editedText;
        stateCaptured = static_cast<bool>(initialDocument);
        if (!stateCaptured) {
            ++failures;
        }

        std::optional<UnifiedLayerRef> textZeroRef;
        for (const auto& ref : g_unifiedLayers) {
            if (ref.kind == UnifiedLayerKind::Text && ref.sourceIndex == 0) {
                textZeroRef = ref;
                break;
            }
        }
        if (!textZeroRef) {
            for (const auto& ref : g_allUnifiedLayers) {
                if (ref.kind == UnifiedLayerKind::Text && ref.sourceIndex == 0) {
                    textZeroRef = ref;
                    break;
                }
            }
        }
        if (!textZeroRef || !stateCaptured) {
            ++failures;
        } else {
            SelectUnifiedLayerByRef(*textZeroRef);
            if (g_selectedLayer != 0 || g_editorMode != 0 ||
                g_textEditPending || g_doc->info(0).editedText != initialTextZero) {
                ++failures;
            } else {
                // Phase 3: the real filter/search/alias controls operate only on
                // the derived list, and canvas lookup is independent of it.
                const auto viewBefore = g_layerView;
                const auto queryBefore = GetWindowTextString(g_layerSearchEdit);
                const auto aliasesBefore = g_layerAliases;
                const auto overridesBefore = g_quickTargetOverrides;
                const auto revealBefore = g_revealedLayerStack;
                const auto collapsedBefore = g_collapsedGroupStackIndices;
                const auto setView = [&](LayerViewFilter view) {
                    SendMessageW(g_layerViewFilter, CB_SETCURSEL, static_cast<WPARAM>(view), 0);
                    SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(IDC_LAYER_VIEW_FILTER, CBN_SELCHANGE),
                        reinterpret_cast<LPARAM>(g_layerViewFilter));
                };
                const auto setQuery = [&](const std::wstring& query) {
                    SetWindowTextW(g_layerSearchEdit, query.c_str());
                    // EN_CHANGE is normally delivered synchronously by the edit.
                    SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(IDC_LAYER_SEARCH_EDIT, EN_CHANGE),
                        reinterpret_cast<LPARAM>(g_layerSearchEdit));
                };
                g_collapsedGroupStackIndices.clear();
                setQuery(L""); setView(LayerViewFilter::All);
                if (g_unifiedLayers.size() != g_allUnifiedLayers.size()) ++failures;
                setView(LayerViewFilter::Text);
                if (std::any_of(g_unifiedLayers.begin(), g_unifiedLayers.end(), [](const UnifiedLayerRef& r) {
                    return r.kind != UnifiedLayerKind::Text;
                })) ++failures;
                SelectUnifiedLayerByRef(*textZeroRef);
                std::wstring actualText = g_doc->info(0).editedText;
                const auto newline = actualText.find_first_of(L"\r\n");
                if (newline != std::wstring::npos) actualText.resize(newline);
                if (actualText.size() > 48) actualText.resize(48);
                if (!actualText.empty()) {
                    setQuery(actualText);
                    const auto selected = CurrentUnifiedSelectionRef();
                    if (!selected || !SameUnifiedLayer(*selected, *textZeroRef)) ++failures;
                }
                setQuery(L"__Qiewer_Phase3_NoMatch_4e10f9__");
                if (!g_unifiedLayers.empty() || g_selectedLayer >= 0 || g_selectedImageLayer >= 0) ++failures;
                SelectUnifiedLayerByRef(*textZeroRef);
                const auto revealed = CurrentUnifiedSelectionRef();
                if (!revealed || !SameUnifiedLayer(*revealed, *textZeroRef) || g_selectedLayer != 0) ++failures;
                const std::wstring alias = L"Qiewer_Phase3_Alias_4e10f9";
                SetWindowTextW(g_layerAliasEdit, alias.c_str());
                SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(IDC_LAYER_ALIAS_EDIT, EN_CHANGE),
                    reinterpret_cast<LPARAM>(g_layerAliasEdit));
                setQuery(alias);
                if (g_unifiedLayers.size() != 1 || !SameUnifiedLayer(g_unifiedLayers.front(), *textZeroRef)) ++failures;
                setQuery(L""); setView(LayerViewFilter::Quick);
                SetQuickLayerTarget(*textZeroRef, true);
                if (!UnifiedLayerMatchesView(*textZeroRef)) ++failures;
                SetQuickLayerTarget(*textZeroRef, false);
                if (UnifiedLayerMatchesView(*textZeroRef) || std::any_of(g_unifiedLayers.begin(), g_unifiedLayers.end(),
                    [&](const UnifiedLayerRef& r) { return SameUnifiedLayer(r, *textZeroRef); })) ++failures;
                setView(LayerViewFilter::All);
                if (g_unifiedLayers.size() != g_allUnifiedLayers.size()) ++failures;
                if (SessionDirty() || g_currentRevision != initialRevision || g_savedRevision != initialSavedRevision ||
                    g_undoHistory.size() != initialUndoHistory.size() || g_redoHistory.size() != initialRedoHistory.size() ||
                    g_doc->info(0).editedText != initialTextZero ||
                    g_doc->info(0).editedName != initialDocument->info(0).editedName) ++failures;
                g_layerAliases = aliasesBefore;
                g_quickTargetOverrides = overridesBefore;
                g_collapsedGroupStackIndices = collapsedBefore;
                setQuery(queryBefore); setView(viewBefore);
                g_revealedLayerStack = revealBefore;
                ApplyLayerFilterPreserveSelection(false);
                SelectUnifiedLayerByRef(*textZeroRef);
                const std::wstring original = GetWindowTextString(g_textEdit);
                if (original != initialTextZero) {
                    ++failures;
                }

                std::wstring edited = L"QiewerControlled";
                if (edited == original) edited += L"X";
                // WM_SETTEXT does not notify EN_CHANGE for ES_MULTILINE.
                // Replace a selected range to exercise the real edit handler.
                SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
                SendMessageW(g_textEdit, EM_REPLACESEL, TRUE,
                    reinterpret_cast<LPARAM>(edited.c_str()));
                const bool setShortText = GetWindowTextString(g_textEdit) == edited;
                const bool shortChanged =
                    setShortText && g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == edited &&
                    GetWindowTextString(g_textEdit) == edited;
                if (!shortChanged) ++failures;
                // Search must not detach a pending text transaction from its layer.
                setQuery(L"__Qiewer_Phase3_Pending_NoMatch__");
                const auto pendingSelection = CurrentUnifiedSelectionRef();
                if (!g_textEditPending || !pendingSelection || !SameUnifiedLayer(*pendingSelection, *textZeroRef) ||
                    g_selectedLayer != 0 || g_doc->info(0).editedText != edited) ++failures;
                setQuery(queryBefore);

                const auto injectCurrentPreviewFailure = [&]() {
                    // Retire real async work, then exercise the production
                    // identity-checked failure consumer with a current failure.
                    CancelExactPreviewWork();
                    PreviewAsyncJob failed;
                    failed.generation = g_previewGeneration.load(std::memory_order_relaxed);
                    failed.sessionGeneration = g_sessionGeneration;
                    failed.documentGeneration = g_documentGeneration;
                    failed.requestGeneration = failed.generation;
                    failed.revision = g_currentRevision;
                    failed.layer = g_selectedLayer;
                    RecordPreviewDeliveryFailure(failed, L"Controlled PSD preview failure");
                    HandlePsdAsyncDeliveryRecovery();
                };

                sendCommand(IDC_TEXT_CONFIRM, g_textConfirmButton);
                const bool confirmed =
                    !g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == edited;
                if (!confirmed) ++failures;

                injectCurrentPreviewFailure();
                if (PsdCanMutate() || !IsWindowEnabled(g_undoButton) || IsWindowEnabled(g_saveButton)) ++failures;
                sendCommand(IDC_UNDO, g_undoButton);
                const bool undoRestored =
                    !g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == original &&
                    GetWindowTextString(g_textEdit) == original &&
                    g_currentRevision == initialRevision;
                if (!undoRestored) ++failures;

                sendCommand(IDC_REDO, g_redoButton);
                const bool redoRestored =
                    !g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == edited &&
                    GetWindowTextString(g_textEdit) == edited;
                if (!redoRestored) ++failures;

                // Model the successful-save marker without writing the test
                // source, then branch through the real UI/history handlers.
                const std::uint64_t savedNodeA = g_currentRevision;
                g_savedRevision = savedNodeA;
                if (SessionDirty()) ++failures;
                sendCommand(IDC_UNDO, g_undoButton);
                if (!SessionDirty()) ++failures;
                const std::wstring branchText = edited + L"BranchB";
                SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
                SendMessageW(g_textEdit, EM_REPLACESEL, TRUE,
                    reinterpret_cast<LPARAM>(branchText.c_str()));
                sendCommand(IDC_TEXT_CONFIRM, g_textConfirmButton);
                const std::uint64_t branchNodeB = g_currentRevision;
                if (!SessionDirty() || branchNodeB == savedNodeA || !g_redoHistory.empty() ||
                    g_doc->info(0).editedText != branchText) ++failures;
                sendCommand(IDC_UNDO, g_undoButton);
                if (!SessionDirty() || g_doc->info(0).editedText != original) ++failures;
                sendCommand(IDC_REDO, g_redoButton);
                if (!SessionDirty() || g_currentRevision != branchNodeB ||
                    g_doc->info(0).editedText != branchText) ++failures;
                // Restore only the simulated marker. The ordinary final Undo
                // below still has to restore the actual document and controls.
                g_savedRevision = initialSavedRevision;

                sendCommand(IDC_UNDO, g_undoButton);
                const bool undoAgainRestored =
                    !g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == original &&
                    GetWindowTextString(g_textEdit) == original &&
                    g_currentRevision == initialRevision;
                if (!undoAgainRestored) ++failures;

                std::wstring longText = original;
                longText.append(kLongChars, L'A');
                SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
                SendMessageW(g_textEdit, EM_REPLACESEL, TRUE,
                    reinterpret_cast<LPARAM>(longText.c_str()));
                const bool setLongText = GetWindowTextString(g_textEdit) == longText;
                const bool longChanged =
                    setLongText && g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == longText &&
                    GetWindowTextString(g_textEdit).size() == longText.size();
                if (!longChanged) ++failures;

                injectCurrentPreviewFailure();
                if (PsdCanMutate() || !IsWindowEnabled(g_textCancelButton) ||
                    IsWindowEnabled(g_textConfirmButton) || IsWindowEnabled(g_saveButton)) ++failures;
                sendCommand(IDC_TEXT_CANCEL, g_textCancelButton);
                const bool cancelRestored =
                    !g_textEditPending && g_doc &&
                    g_doc->info(0).editedText == original &&
                    GetWindowTextString(g_textEdit) == original &&
                    !SessionDirty() &&
                    g_currentRevision == initialRevision &&
                    g_savedRevision == initialSavedRevision;
                if (!cancelRestored) ++failures;
                originalRestored = undoAgainRestored && cancelRestored;
            }
        }
    } catch (...) {
        ++failures;
        try {
            if (g_textEditPending) sendCommand(IDC_TEXT_CANCEL, g_textCancelButton);
        } catch (...) {
        }
    }

    const bool sequenceCleanBeforeRestore =
        stateCaptured && g_doc && !g_textEditPending && !SessionDirty() &&
        g_currentRevision == initialRevision &&
        g_savedRevision == initialSavedRevision &&
        g_doc->info(0).editedText == initialTextZero;
    if (!sequenceCleanBeforeRestore) {
        ++failures;
        originalRestored = false;
    }

    // Assertions above describe the real Confirm/Undo/Redo/Cancel sequence.
    // Restore only the controlled run's local history/document snapshots after
    // those assertions, then leave the normal final preview scheduling intact.
    restoreState();
    const bool cleanupSucceeded =
        stateCaptured && g_doc && !g_textEditPending && !SessionDirty() &&
        g_currentRevision == initialRevision &&
        g_savedRevision == initialSavedRevision &&
        g_doc->info(0).editedText == initialTextZero;
    if (!cleanupSucceeded) ++failures;
    emitComplete(failures, originalRestored);
    return static_cast<LRESULT>(failures);
}

LRESULT RunControlledSaveSequence(HWND workspace) {
    int failures = 0;
    const auto recordFailure = [&](int line) {
        ++failures;
        fasticc::AppendDiagnosticLog(L"PSD_SAVE_SEQUENCE", L"FAIL line=" + std::to_wstring(line));
    };
    bool closedAfterExitSave = false;
    bool reopenedSaveAs = false;
    std::filesystem::path sourcePath;
    std::filesystem::path controlledRoot;
    std::filesystem::path aliasPath;
    std::filesystem::path saveAsPath;
    std::filesystem::path externalPath;
    std::filesystem::path renderExportPath;
    std::wstring initialText;
    std::wstring firstSavedText;
    std::wstring saveAsText;
    std::wstring finalText;
    std::wstring initialLayerName;
    std::wstring firstSavedLayerName;
    std::wstring saveAsLayerName;
    std::wstring finalLayerName;
    bool sourceIsCmyk = false;
    bool cmykTextRefused = false;
    std::wstring editKind = L"text";

    const auto emitComplete = [&](int resultFailures, bool closed) noexcept {
        try {
            auto context = CurrentPsdMetricsContext(
                g_previewGeneration.load(std::memory_order_relaxed), 0);
            if (!context.empty()) context += L" ";
            context += L"failures=" + std::to_wstring(resultFailures) +
                L" exit_saved_closed=" + std::to_wstring(closed ? 1 : 0) +
                L" reopened_save_as=" + std::to_wstring(reopenedSaveAs ? 1 : 0) +
                L" edit_kind=" + editKind +
                L" cmyk_text_refused=" + std::to_wstring(cmykTextRefused ? 1 : 0);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdSaveTotal,
                context,
                L"controlled_save_sequence_complete");
        } catch (...) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdSaveTotal,
                {},
                L"controlled_save_sequence_complete");
        }
    };

    const auto controlledEnabled = [&]() noexcept {
        return PsdControlledGuiValidationMode();
    };
    wchar_t rootText[32768]{};
    const DWORD rootLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
        static_cast<DWORD>(std::size(rootText)));
    if (!controlledEnabled() || rootLength == 0u ||
        rootLength >= std::size(rootText) || !workspace || workspace != g_hwnd ||
        !IsWindow(workspace) || !g_doc || !g_readyNotified || g_psdOpenBusy ||
        !g_textEdit || !IsWindow(g_textEdit) || g_doc->layerCount() == 0 ||
        g_textEditPending || SessionDirty() || g_openPath.empty() || !AwaitControlledFontCatalog(workspace)) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    try {
        controlledRoot = std::filesystem::path(rootText).lexically_normal();
        sourcePath = std::filesystem::path(g_openPath).lexically_normal();
        if (controlledRoot.empty() || sourcePath.empty() ||
            !PsdControlledPathInRoot(sourcePath, controlledRoot) ||
            _wcsicmp(sourcePath.parent_path().c_str(), controlledRoot.c_str()) != 0) {
            emitComplete(1, false);
            return static_cast<LRESULT>(-1);
        }
        const auto sourceExtension = Lower(sourcePath.extension().wstring());
        if (sourceExtension != L".psd" && sourceExtension != L".psb") {
            emitComplete(1, false);
            return static_cast<LRESULT>(-1);
        }
    } catch (...) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    std::shared_ptr<ITextDocument> initialDocument;
    std::vector<PsdHistoryNode> initialUndoHistory;
    std::vector<PsdHistoryNode> initialRedoHistory;
    const auto initialOpenVersion = g_openVersion;
    const std::uint64_t initialRevision = g_currentRevision;
    const std::uint64_t initialSavedRevision = g_savedRevision;
    const int initialSelectedLayer = g_selectedLayer;
    const int initialSelectedImageLayer = g_selectedImageLayer;
    const int initialEditorMode = g_editorMode;

    std::optional<UnifiedLayerRef> textRef;
    for (const auto& ref : g_unifiedLayers) {
        if (ref.kind == UnifiedLayerKind::Text) {
            textRef = ref;
            break;
        }
    }
    if (!textRef) {
        for (const auto& ref : g_allUnifiedLayers) {
            if (ref.kind == UnifiedLayerKind::Text) {
                textRef = ref;
                break;
            }
        }
    }
    if (!textRef || textRef->sourceIndex >= g_doc->layerCount()) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    const auto pathAvailable = [](const std::filesystem::path& path) noexcept {
        return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetLastError() == ERROR_FILE_NOT_FOUND;
    };
    const auto makePath = [&](const wchar_t* suffix) {
        return controlledRoot /
            (L"qiewer-controlled-" + std::to_wstring(GetCurrentProcessId()) +
             L"-" + std::to_wstring(GetTickCount64()) + L"-" + suffix +
             sourcePath.extension().wstring());
    };
    aliasPath = makePath(L"alias");
    saveAsPath = makePath(L"save-as");
    externalPath = makePath(L"external");
    renderExportPath = controlledRoot /
        (L"qiewer-controlled-" + std::to_wstring(GetCurrentProcessId()) +
         L"-" + std::to_wstring(GetTickCount64()) + L"-render.png");
    if (!pathAvailable(aliasPath) || !pathAvailable(saveAsPath) ||
        !pathAvailable(externalPath) || !pathAvailable(renderExportPath)) {
        emitComplete(1, false);
        return static_cast<LRESULT>(-1);
    }

    // Save/close dialogs are captured with their original text and response
    // while this flag is armed. The production transaction still runs in full.
    std::wstring priorSaveAsTarget;
    const bool hadPriorSaveAsTarget = ReadPsdControlledEnvironment(
        L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", priorSaveAsTarget);
    g_controlledSaveSequenceActive = true;
    const auto clearControlledSaveMode = [&]() noexcept {
        g_controlledSaveSequenceActive = false;
        SetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH",
            hadPriorSaveAsTarget ? priorSaveAsTarget.c_str() : nullptr);
    };
    const auto pumpUntil = [&](const std::function<bool()>& done, DWORD timeoutMs) {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (GetTickCount64() < deadline) {
            if (done()) return true;
            MSG pending{};
            while (PeekMessageW(&pending, nullptr, 0, 0, PM_REMOVE)) {
                if (pending.message == WM_QUIT) {
                    PostQuitMessage(static_cast<int>(pending.wParam));
                    return false;
                }
                TranslateMessage(&pending);
                DispatchMessageW(&pending);
            }
            Sleep(8);
        }
        return done();
    };
    const auto sendCtrlS = [&](bool shift) {
        if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return false;
        g_controlledSaveCtrl = true;
        g_controlledSaveShift = shift;
        SendMessageW(workspace, WM_KEYDOWN, 'S', 0x001F0001u);
        SendMessageW(workspace, WM_KEYUP, 'S', 0xC01F0001u);
        g_controlledSaveCtrl = false;
        g_controlledSaveShift = false;
        return true;
    };
    const auto setSaveAsTargetAndSend = [&](const std::filesystem::path& target) {
        if (!SetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", target.c_str())) return false;
        const bool sent = sendCtrlS(true);
        SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", nullptr);
        return sent;
    };
    const auto sendSaveAsCancel = [&]() {
        if (!SetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", L"1")) return false;
        const bool sent = sendCtrlS(true);
        SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", nullptr);
        return sent;
    };
    const auto sendCommand = [&](int id, HWND control) {
        if (!workspace || workspace != g_hwnd || !IsWindow(workspace)) return false;
        SendMessageW(
            workspace,
            WM_COMMAND,
            MAKEWPARAM(id, BN_CLICKED),
            reinterpret_cast<LPARAM>(control));
        return true;
    };
    const auto sendRenderExport = [&]() {
        if (!SetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", renderExportPath.c_str())) {
            return false;
        }
        const bool sent = sendCommand(IDC_IMAGE_EXPORT_BUTTON, g_imageExportButton);
        SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", nullptr);
        return sent;
    };
    const auto editAndConfirm = [&](const std::wstring& text) {
        if (!g_textEdit || !IsWindow(g_textEdit) || !g_textConfirmButton ||
            !g_doc || g_selectedLayer < 0) return false;
        SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
        SendMessageW(g_textEdit, EM_REPLACESEL, TRUE,
                     reinterpret_cast<LPARAM>(text.c_str()));
        if (GetWindowTextString(g_textEdit) != text || !g_textEditPending ||
            g_doc->info(static_cast<size_t>(g_selectedLayer)).editedText != text) {
            return false;
        }
        SendMessageW(
            workspace,
            WM_COMMAND,
            MAKEWPARAM(IDC_TEXT_CONFIRM, BN_CLICKED),
            reinterpret_cast<LPARAM>(g_textConfirmButton));
        return !g_textEditPending && g_doc &&
            g_doc->info(static_cast<size_t>(g_selectedLayer)).editedText == text;
    };
    const auto editLayerNameAndConfirm = [&](const std::wstring& name) {
        if (!g_layerNameEdit || !IsWindow(g_layerNameEdit) || !g_textConfirmButton ||
            !g_doc || g_selectedLayer < 0) return false;
        SetWindowTextW(g_layerNameEdit, name.c_str());
        if (GetWindowTextString(g_layerNameEdit) != name || !g_textEditPending ||
            g_doc->info(static_cast<size_t>(g_selectedLayer)).editedName != name) {
            return false;
        }
        SendMessageW(
            workspace,
            WM_COMMAND,
            MAKEWPARAM(IDC_TEXT_CONFIRM, BN_CLICKED),
            reinterpret_cast<LPARAM>(g_textConfirmButton));
        return !g_textEditPending && g_doc &&
            g_doc->info(static_cast<size_t>(g_selectedLayer)).editedName == name;
    };
    uint32_t expectedWidth = 0u, expectedHeight = 0u;
    std::size_t expectedTextLayers = 0u, expectedLayerRecords = 0u;
    std::vector<psdtext::ImageLayerInfo> expectedImageLayers;
    std::vector<psdtext::LayerRecordInfo> expectedLayerRecordInfo;
    std::optional<std::size_t> unchangedRasterIndex;
    std::optional<psdtext::ImageRaster> unchangedRaster;
    fasticc::FileIdentityRecord sourceIdentityBefore{};
    try {
        const auto original = psdtext::Document::load(sourcePath);
        expectedWidth = original.width(); expectedHeight = original.height();
        expectedTextLayers = original.textLayerCount(); expectedLayerRecords = original.layerRecordCount();
        sourceIsCmyk = original.colorMode() == 4u;
        if (sourceIsCmyk) editKind = L"layer_name";
        if (textRef->sourceIndex >= original.textLayerCount()) throw std::runtime_error("Text layer index is not present in native PSD document.");
        initialLayerName = Utf8ToWide(original.textLayer(textRef->sourceIndex).name_utf8);
        sourceIdentityBefore = fasticc::QueryFileIdentity(sourcePath.wstring());
        if (!sourceIdentityBefore.valid) throw std::runtime_error("Cannot capture controlled PSD source identity.");
        for (std::size_t index = 0u; index < original.layerRecordCount(); ++index) {
            expectedLayerRecordInfo.push_back(original.layerRecordInfo(index));
        }
        for (std::size_t index = 0u; index < original.imageLayerCount(); ++index) {
            const auto& info = original.imageLayer(index);
            expectedImageLayers.push_back(info);
            const auto width = static_cast<std::int64_t>(info.right) - info.left;
            const auto height = static_cast<std::int64_t>(info.bottom) - info.top;
            if (!unchangedRaster && width > 0 && height > 0 && width <= 4ll * 1024ll * 1024ll &&
                height <= 4ll * 1024ll * 1024ll && width * height <= 4ll * 1024ll * 1024ll) {
                unchangedRaster = original.imageLayerRaster(index);
                if (unchangedRaster) unchangedRasterIndex = index;
            }
        }
    } catch (...) { emitComplete(1, false); return -1; }
    const auto verifyTextOnDisk = [&](const std::filesystem::path& path,
                                      const std::wstring& expected,
                                      const std::optional<std::wstring>& expectedName = std::nullopt) {
        try {
            const auto reopened = psdtext::Document::load(path);
            if (reopened.width() != expectedWidth || reopened.height() != expectedHeight ||
                reopened.textLayerCount() != expectedTextLayers || reopened.layerRecordCount() != expectedLayerRecords ||
                reopened.imageLayerCount() != expectedImageLayers.size() ||
                textRef->sourceIndex >= reopened.textLayerCount()) return false;
            if (expectedName) {
                if (expectedLayerRecordInfo.size() != reopened.layerRecordCount()) return false;
                for (std::size_t index = 0u; index < expectedLayerRecordInfo.size(); ++index) {
                    const auto& before = expectedLayerRecordInfo[index];
                    const auto after = reopened.layerRecordInfo(index);
                    std::string expectedRecordName = before.name_utf8;
                    if (before.text_index && *before.text_index == textRef->sourceIndex) {
                        expectedRecordName = WideToUtf8(*expectedName);
                    }
                    if (after.name_utf8 != expectedRecordName ||
                        after.stack_index != before.stack_index ||
                        after.visible != before.visible ||
                        after.section_type != before.section_type ||
                        after.text_index != before.text_index ||
                        after.image_index != before.image_index ||
                        after.adjustment_or_fill != before.adjustment_or_fill ||
                        after.smart_object != before.smart_object ||
                        after.image_replace_supported != before.image_replace_supported ||
                        after.protection_flags != before.protection_flags) return false;
                }
            }
            for (std::size_t index = 0u; index < expectedImageLayers.size(); ++index) {
                const auto& before = expectedImageLayers[index]; const auto& after = reopened.imageLayer(index);
                if (before.name_utf8 != after.name_utf8 || before.top != after.top || before.left != after.left ||
                    before.bottom != after.bottom || before.right != after.right || before.visible != after.visible ||
                    before.opacity != after.opacity || before.blend_mode != after.blend_mode ||
                    before.smart_object_id != after.smart_object_id) return false;
            }
            if (unchangedRasterIndex && unchangedRaster) {
                const auto after = reopened.imageLayerRaster(*unchangedRasterIndex);
                if (!after || after->width != unchangedRaster->width || after->height != unchangedRaster->height ||
                    after->rgba != unchangedRaster->rgba) return false;
            }
            const auto& reopenedText = reopened.textLayer(textRef->sourceIndex);
            if (expectedName && Utf8ToWide(reopenedText.name_utf8) != *expectedName) return false;
            return Utf8ToWide(reopenedText.text_utf8) == expected;
        } catch (...) {
            return false;
        }
    };

    bool openedReplacementDocument = false;
    try {
        initialDocument = g_doc->snapshot();
        initialUndoHistory = g_undoHistory;
        initialRedoHistory = g_redoHistory;
        initialText = g_doc->info(textRef->sourceIndex).editedText;
        const double initialFontSize = g_doc->info(textRef->sourceIndex).editedFontSize;
        const auto cmykFontSizeUnchanged = [&]() {
            if (!g_doc || textRef->sourceIndex >= g_doc->layerCount()) return false;
            const auto& layer = g_doc->info(textRef->sourceIndex);
            return layer.editedFontSize == initialFontSize && !layer.fontSizeChanged;
        };
        SelectUnifiedLayerByRef(*textRef);
        if (!g_doc || g_selectedLayer != static_cast<int>(textRef->sourceIndex) ||
            GetWindowTextString(g_textEdit) != initialText ||
            GetWindowTextString(g_layerNameEdit) != initialLayerName ||
            (sourceIsCmyk && !cmykFontSizeUnchanged())) {
            recordFailure(__LINE__);
        }

        if (sourceIsCmyk) {
            // The native inspector now refuses CMYK visual edits before opening
            // a history transaction. A synthetic invalid property-only candidate
            // then exercises the independent production save guard.
            const auto identityBeforeRefusal = fasticc::QueryFileIdentity(sourcePath.wstring());
            const std::wstring refusedText = L"QiewerControlledCmykRefused_" +
                std::to_wstring(GetCurrentProcessId());
            if (IsWindowEnabled(g_textEdit) || IsWindowEnabled(g_fontSizeEdit) ||
                !IsWindowEnabled(g_layerNameEdit)) recordFailure(__LINE__);
            SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
            SendMessageW(g_textEdit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(refusedText.c_str()));
            if (g_textEditPending || SessionDirty() || g_doc->info(textRef->sourceIndex).editedText != initialText ||
                g_undoHistory.size() != initialUndoHistory.size() || g_currentRevision != initialRevision)
                recordFailure(__LINE__);
            LoadLayerIntoUi(static_cast<int>(textRef->sourceIndex));
            auto invalidBaseline = SnapshotPsdDocument();
            if (!invalidBaseline) {
                recordFailure(__LINE__);
            } else {
                auto& invalid = g_doc->info(textRef->sourceIndex);
                invalid.editedFontSize = invalid.originalFontSize + 1.0;
                RecomputeTextLayerDirty(invalid);
                const bool committed = CommitOperationFromBaseline(std::move(invalidBaseline), L"测试：不支持的字号修改");
                const auto historyAfterEdit = g_undoHistory.size();
                const auto revisionAfterEdit = g_currentRevision;
                if (!committed || !sendCtrlS(false) || !SessionDirty() ||
                    !g_doc->info(textRef->sourceIndex).fontSizeChanged ||
                    g_undoHistory.size() != historyAfterEdit || g_currentRevision != revisionAfterEdit)
                    recordFailure(__LINE__);
                const auto identityAfterRefusal = fasticc::QueryFileIdentity(sourcePath.wstring());
                if (!identityBeforeRefusal.valid || !identityAfterRefusal.valid ||
                    !fasticc::SameFileIdentity(identityBeforeRefusal, identityAfterRefusal) ||
                    identityBeforeRefusal.fileSize != identityAfterRefusal.fileSize)
                    recordFailure(__LINE__);
                cmykTextRefused = SessionDirty() && g_doc->info(textRef->sourceIndex).fontSizeChanged;
                if (!sendCommand(IDC_UNDO, g_undoButton) || g_textEditPending || SessionDirty() ||
                    !cmykFontSizeUnchanged() || g_currentRevision != initialRevision ||
                    g_undoHistory.size() != initialUndoHistory.size()) recordFailure(__LINE__);
            }
            firstSavedLayerName = L"QiewerControlledCmykFirstLayer_" +
                std::to_wstring(GetCurrentProcessId());
            if (firstSavedLayerName == initialLayerName ||
                !editLayerNameAndConfirm(firstSavedLayerName)) {
                recordFailure(__LINE__);
            }
            if (!cmykFontSizeUnchanged()) recordFailure(__LINE__);
        } else {
            firstSavedText = L"QiewerControlledSaveFirst_" +
                std::to_wstring(GetCurrentProcessId());
            if (firstSavedText == initialText) firstSavedText += L"X";
            if (!editAndConfirm(firstSavedText)) recordFailure(__LINE__);
        }

        // Enter the native PSD render-export command with the real dirty
        // document. The controlled destination only replaces the file-picker
        // result; the production renderer, staged publish and WIC reopen all
        // remain in the path under test.
        if (!sendRenderExport()) recordFailure(__LINE__);
        std::error_code renderSizeError;
        const auto renderBytes = std::filesystem::file_size(renderExportPath, renderSizeError);
        if (renderSizeError || renderBytes == 0u) recordFailure(__LINE__);
        if (GetWindowTextString(g_infoLabel).find(renderExportPath.wstring()) == std::wstring::npos) {
            recordFailure(__LINE__);
        }

        // The first two operations exercise the production Ctrl+S path against
        // the controlled source copy and use the committed creator identity on
        // both calls.
        if (!sendCtrlS(false) || SessionDirty()) recordFailure(__LINE__);
        if (!sendCtrlS(false) || SessionDirty()) recordFailure(__LINE__);
        if (sourceIsCmyk) {
            if (!verifyTextOnDisk(
                    sourcePath, initialText,
                    std::optional<std::wstring>(firstSavedLayerName))) {
                recordFailure(__LINE__);
            }
        } else if (!verifyTextOnDisk(sourcePath, firstSavedText)) {
            recordFailure(__LINE__);
        }

        if (sourceIsCmyk) {
            saveAsLayerName = L"QiewerControlledCmykSaveCopy_" +
                std::to_wstring(GetCurrentProcessId());
            if (saveAsLayerName == firstSavedLayerName ||
                !editLayerNameAndConfirm(saveAsLayerName)) {
                recordFailure(__LINE__);
            }
            if (!cmykFontSizeUnchanged()) recordFailure(__LINE__);
        } else {
            saveAsText = L"QiewerControlledSaveCopy_" +
                std::to_wstring(GetCurrentProcessId());
            if (saveAsText == firstSavedText) saveAsText += L"X";
            if (!editAndConfirm(saveAsText)) recordFailure(__LINE__);
        }
        if (!SessionDirty()) recordFailure(__LINE__);

        // Exercise the Save Copy cancellation result through the production
        // Ctrl+Shift+S route. Cancellation must leave the pending edit, source
        // identity and destination path untouched.
        const auto sourceBeforeCancel = fasticc::QueryFileIdentity(sourcePath.wstring());
        if (!sendSaveAsCancel()) recordFailure(__LINE__);
        const auto sourceAfterCancel = fasticc::QueryFileIdentity(sourcePath.wstring());
        if (!SessionDirty() || !sourceBeforeCancel.valid || !sourceAfterCancel.valid ||
            !fasticc::SameFileIdentity(sourceBeforeCancel, sourceAfterCancel) ||
            !pathAvailable(saveAsPath)) {
            recordFailure(__LINE__);
        }

        // Existing original and hard-link alias are both rejected by Save Copy;
        // the edit must remain dirty after each captured conflict dialog.
        if (!setSaveAsTargetAndSend(sourcePath) || !SessionDirty()) recordFailure(__LINE__);
        if (!CreateHardLinkW(aliasPath.c_str(), sourcePath.c_str(), nullptr)) {
            recordFailure(__LINE__);
        } else if (!setSaveAsTargetAndSend(aliasPath) || !SessionDirty()) {
            recordFailure(__LINE__);
        }

        const std::wstring& expectedSaveAsText = sourceIsCmyk ? initialText : saveAsText;
        const std::optional<std::wstring> expectedSaveAsLayerName = sourceIsCmyk
            ? std::optional<std::wstring>(saveAsLayerName) : std::nullopt;
        if (!setSaveAsTargetAndSend(saveAsPath) ||
            !verifyTextOnDisk(saveAsPath, expectedSaveAsText, expectedSaveAsLayerName)) {
            recordFailure(__LINE__);
        }
        if (!SessionDirty()) recordFailure(__LINE__); // Save Copy intentionally does not checkpoint the source session.

        // Replace the controlled source through another valid PSD/PSB object.
        // Ctrl+S must reject this external identity/content change and retain
        // the pending in-memory edit.
        try {
            auto external = psdtext::Document::load(saveAsPath);
            std::wstring externalText;
            std::wstring externalLayerName;
            if (sourceIsCmyk) {
                externalLayerName = L"QiewerControlledExternalLayer_" +
                    std::to_wstring(GetCurrentProcessId());
                external.setLayerName(textRef->sourceIndex, WideToUtf8(externalLayerName));
            } else {
                externalText = L"QiewerControlledExternal_" +
                    std::to_wstring(GetCurrentProcessId());
                external.setText(textRef->sourceIndex, WideToUtf8(externalText));
            }
            external.saveAs(externalPath, psdtext::JpegEncoder{}, true);
            if (!MoveFileExW(externalPath.c_str(), sourcePath.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) recordFailure(__LINE__);
            if (sourceIsCmyk &&
                !verifyTextOnDisk(
                    sourcePath, initialText,
                    std::optional<std::wstring>(externalLayerName))) {
                recordFailure(__LINE__);
            }
        } catch (...) {
            recordFailure(__LINE__);
        }
        if (!sendCtrlS(false) || !SessionDirty() ||
            !g_doc ||
            g_doc->info(textRef->sourceIndex).editedText != expectedSaveAsText ||
            (sourceIsCmyk &&
             g_doc->info(textRef->sourceIndex).editedName != saveAsLayerName)) {
            recordFailure(__LINE__);
        }

        // Re-open the saved copy through the production PSD open worker before
        // exercising exit-save. This keeps the exit test independent of the
        // deliberately conflicted original source copy.
        OpenPsd(saveAsPath.wstring());
        reopenedSaveAs = pumpUntil([&]() {
            return g_doc && !g_psdOpenBusy && g_readyNotified &&
                _wcsicmp(g_openPath.c_str(), saveAsPath.c_str()) == 0;
        }, 20000u);
        if (!reopenedSaveAs || !g_doc) {
            recordFailure(__LINE__);
        } else {
            openedReplacementDocument = true;
            std::optional<UnifiedLayerRef> reopenedText;
            for (const auto& ref : g_allUnifiedLayers) {
                if (ref.kind == UnifiedLayerKind::Text) {
                    reopenedText = ref;
                    break;
                }
            }
            if (!reopenedText) {
                recordFailure(__LINE__);
            } else {
                SelectUnifiedLayerByRef(*reopenedText);
                if (sourceIsCmyk) {
                    finalLayerName = L"QiewerControlledCmykExitLayer_" +
                        std::to_wstring(GetCurrentProcessId());
                    if (finalLayerName == saveAsLayerName ||
                        !editLayerNameAndConfirm(finalLayerName)) {
                        recordFailure(__LINE__);
                    }
                    if (!cmykFontSizeUnchanged()) recordFailure(__LINE__);
                } else {
                    finalText = L"QiewerControlledExit_" +
                        std::to_wstring(GetCurrentProcessId());
                    if (finalText == saveAsText) finalText += L"X";
                    if (!editAndConfirm(finalText)) recordFailure(__LINE__);
                }
                if (!SessionDirty()) recordFailure(__LINE__);

                // WM_CLOSE selects “保存并退出” through the exact captured
                // prompt, then SaveOriginalDocument performs the real staged
                // PSD/PSB replacement before the close animation destroys the
                // workspace.
                SendMessageW(workspace, WM_CLOSE, 0, 0);
                closedAfterExitSave = pumpUntil([&]() {
                    return !IsWindow(workspace);
                }, 20000u);
                const std::wstring& expectedFinalText = sourceIsCmyk ? initialText : finalText;
                const std::optional<std::wstring> expectedFinalLayerName = sourceIsCmyk
                    ? std::optional<std::wstring>(finalLayerName) : std::nullopt;
                if (!closedAfterExitSave ||
                    !verifyTextOnDisk(saveAsPath, expectedFinalText, expectedFinalLayerName)) {
                    recordFailure(__LINE__);
                }
            }
        }
    } catch (...) {
        recordFailure(__LINE__);
    }

    if (!openedReplacementDocument && initialDocument && g_doc &&
        g_hwnd == workspace && IsWindow(workspace)) {
        try {
            g_doc = initialDocument;
            g_undoHistory = std::move(initialUndoHistory);
            g_redoHistory = std::move(initialRedoHistory);
            g_currentRevision = initialRevision;
            g_savedRevision = initialSavedRevision;
            g_openVersion = initialOpenVersion;
            g_openPath = sourcePath.wstring();
            g_pendingTextBaseline.reset();
            g_textEditPending = false;
            g_selectedLayer = initialSelectedLayer;
            g_selectedImageLayer = initialSelectedImageLayer;
            g_editorMode = initialEditorMode;
            g_historyRestoreInProgress = false;
            ReloadWorkspaceAfterSnapshot(
                initialEditorMode,
                initialSelectedLayer,
                initialSelectedImageLayer);
            SetEditorMode(initialEditorMode);
            UpdateDirtyStatus();
        } catch (...) {
            recordFailure(__LINE__);
        }
    }

    clearControlledSaveMode();
    emitComplete(failures, closedAfterExitSave);
    return static_cast<LRESULT>(failures);
}

LRESULT RunControlledExportFeedback(HWND workspace) {
    int failures = 0;
    bool renderReopened = false;
    bool copyReopened = false;
    bool sourceIdentityPreserved = false;
    bool sourcePathPreserved = false;
    bool transformDirtyPreserved = false;
    std::filesystem::path controlledRoot;
    std::filesystem::path sourcePath;
    std::filesystem::path renderPath;
    std::filesystem::path copyPath;

    const auto recordFailure = [&](int line) {
        ++failures;
        fasticc::AppendDiagnosticLog(
            L"PSD_EXPORT_FEEDBACK", L"FAIL line=" + std::to_wstring(line));
    };
    const auto emitComplete = [&](int resultFailures) noexcept {
        try {
            auto context = CurrentPsdMetricsContext(
                g_previewGeneration.load(std::memory_order_relaxed), 0);
            if (!context.empty()) context += L" ";
            context += L"failures=" + std::to_wstring(resultFailures) +
                L" transform_dirty_preserved=" + std::to_wstring(transformDirtyPreserved ? 1 : 0) +
                L" render_reopened=" + std::to_wstring(renderReopened ? 1 : 0) +
                L" copy_reopened=" + std::to_wstring(copyReopened ? 1 : 0) +
                L" source_identity_preserved=" +
                    std::to_wstring(sourceIdentityPreserved ? 1 : 0) +
                L" source_path_preserved=" +
                    std::to_wstring(sourcePathPreserved ? 1 : 0);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdSaveTotal,
                context,
                L"controlled_export_feedback_complete");
        } catch (...) {
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdSaveTotal,
                {},
                L"controlled_export_feedback_complete");
        }
    };
    const auto pathAvailable = [](const std::filesystem::path& path) noexcept {
        return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetLastError() == ERROR_FILE_NOT_FOUND;
    };

    wchar_t rootText[32768]{};
    const DWORD rootLength = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
        static_cast<DWORD>(std::size(rootText)));
    if (!PsdControlledGuiValidationMode() || rootLength == 0u ||
        rootLength >= std::size(rootText) || !workspace || workspace != g_hwnd ||
        !IsWindow(workspace) || !g_doc || !g_readyNotified || g_psdOpenBusy ||
        g_textEditPending || SessionDirty() || g_openPath.empty() ||
        g_controlledSaveSequenceActive) {
        emitComplete(1);
        return static_cast<LRESULT>(-1);
    }

    uint32_t expectedWidth = 0u;
    uint32_t expectedHeight = 0u;
    std::size_t expectedLayerRecords = 0u;
    std::size_t expectedTextLayers = 0u;
    std::size_t expectedImageLayers = 0u;
    fasticc::FileIdentityRecord sourceIdentityBefore{};
    try {
        controlledRoot = std::filesystem::path(rootText).lexically_normal();
        sourcePath = std::filesystem::path(g_openPath).lexically_normal();
        const auto extension = Lower(sourcePath.extension().wstring());
        if (controlledRoot.empty() || sourcePath.empty() ||
            !PsdControlledPathInRoot(sourcePath, controlledRoot) ||
            _wcsicmp(sourcePath.parent_path().c_str(), controlledRoot.c_str()) != 0 ||
            (extension != L".psd" && extension != L".psb")) {
            emitComplete(1);
            return static_cast<LRESULT>(-1);
        }

        const auto source = psdtext::Document::load(sourcePath);
        expectedWidth = source.width();
        expectedHeight = source.height();
        expectedLayerRecords = source.layerRecordCount();
        expectedTextLayers = source.textLayerCount();
        expectedImageLayers = source.imageLayerCount();
        sourceIdentityBefore = fasticc::QueryFileIdentity(sourcePath.wstring(), false);
        if (!sourceIdentityBefore.valid) {
            emitComplete(1);
            return static_cast<LRESULT>(-1);
        }

        const auto stem = L"qiewer-controlled-" +
            std::to_wstring(GetCurrentProcessId()) + L"-" +
            std::to_wstring(GetTickCount64());
        renderPath = controlledRoot / (stem + L"-render.png");
        copyPath = controlledRoot / (stem + L"-copy" + sourcePath.extension().wstring());
        if (!pathAvailable(renderPath) || !pathAvailable(copyPath)) {
            emitComplete(1);
            return static_cast<LRESULT>(-1);
        }
    } catch (...) {
        emitComplete(1);
        return static_cast<LRESULT>(-1);
    }

    std::wstring priorRenderPath;
    std::wstring priorSaveAsPath;
    std::wstring priorSaveAsCancel;
    const bool hadPriorRenderPath = ReadPsdControlledEnvironment(
        L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", priorRenderPath);
    const bool hadPriorSaveAsPath = ReadPsdControlledEnvironment(
        L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", priorSaveAsPath);
    const bool hadPriorSaveAsCancel = ReadPsdControlledEnvironment(
        L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", priorSaveAsCancel);

    g_controlledSaveSequenceActive = true;
    const auto restoreControlledEnvironment = [&]() noexcept {
        g_controlledSaveSequenceActive = false;
        SetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH",
            hadPriorRenderPath ? priorRenderPath.c_str() : nullptr);
        SetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH",
            hadPriorSaveAsPath ? priorSaveAsPath.c_str() : nullptr);
        SetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL",
            hadPriorSaveAsCancel ? priorSaveAsCancel.c_str() : nullptr);
    };

    try {
        if (!SetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH",
                renderPath.c_str()) ||
            !SetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH",
                copyPath.c_str()) ||
            !SetEnvironmentVariableW(
                L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_CANCEL", nullptr)) {
            recordFailure(__LINE__);
        } else {
            // Exercise a real transform through the production slider route,
            // including the UI synchronizer that previously cleared its dirty bit.
            int imageIndex = -1;
            for (size_t i = 0; i < g_doc->imageLayerCount(); ++i)
                if (g_doc->imageContentTransformCapability(i)) {
                    if (imageIndex < 0) imageIndex = static_cast<int>(i);
                    if (g_doc->imageInfo(i).hasAlpha) { imageIndex = static_cast<int>(i); break; }
                }
            if (imageIndex < 0) {
                recordFailure(__LINE__);
            } else {
                SetEditorMode(1);
                LoadImageLayerIntoUi(imageIndex);
                // Shrinking an opaque background would correctly hit the existing
                // no-alpha save refusal; enlarge that case instead of weakening it.
                SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE,
                    g_doc->imageInfo(static_cast<size_t>(imageIndex)).hasAlpha ? 90 : 110);
                SendMessageW(workspace, WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(g_imageScaleTrack));
                StoreCurrentImageEdits();
                const auto& transformed = g_doc->imageInfo(static_cast<size_t>(imageIndex));
                transformDirtyPreserved = SessionDirty() && transformed.dirty && ImageContentTransformChanged(transformed);
                if (!transformDirtyPreserved) recordFailure(__LINE__);
            }
            // The render command is still the production image-export button;
            // the controlled destination only replaces its native picker.
            SendMessageW(
                workspace,
                WM_COMMAND,
                MAKEWPARAM(IDC_IMAGE_EXPORT_BUTTON, BN_CLICKED),
                reinterpret_cast<LPARAM>(g_imageExportButton));

            try {
                const auto rendered = LoadReplacementImageWic(renderPath);
                std::error_code renderSizeError;
                const auto renderBytes = std::filesystem::file_size(
                    renderPath, renderSizeError);
                if (renderSizeError || renderBytes == 0u || rendered.width == 0u ||
                    rendered.height == 0u || rendered.rgba.size() !=
                        static_cast<std::size_t>(rendered.width) * rendered.height * 4u) {
                    recordFailure(__LINE__);
                } else {
                    renderReopened = true;
                }
            } catch (...) {
                recordFailure(__LINE__);
            }
            if (!g_infoLabel || GetWindowTextString(g_infoLabel).find(
                    renderPath.wstring()) == std::wstring::npos) {
                recordFailure(__LINE__);
            }

            // SaveDocument is reached through the native Save Copy button and
            // performs its normal PSD/PSB stage, structural reopen and publish.
            SendMessageW(
                workspace,
                WM_COMMAND,
                MAKEWPARAM(IDC_SAVE_BUTTON, BN_CLICKED),
                reinterpret_cast<LPARAM>(g_saveButton));
            try {
                const auto reopened = psdtext::Document::load(copyPath);
                if (reopened.width() != expectedWidth ||
                    reopened.height() != expectedHeight ||
                    reopened.layerRecordCount() != expectedLayerRecords ||
                    reopened.textLayerCount() != expectedTextLayers ||
                    reopened.imageLayerCount() != expectedImageLayers) {
                    recordFailure(__LINE__);
                } else {
                    copyReopened = true;
                }
            } catch (...) {
                recordFailure(__LINE__);
            }

            const auto sourceIdentityAfter = fasticc::QueryFileIdentity(
                sourcePath.wstring(), false);
            sourceIdentityPreserved = sourceIdentityBefore.valid &&
                sourceIdentityAfter.valid &&
                fasticc::SameFileIdentity(sourceIdentityBefore, sourceIdentityAfter) &&
                sourceIdentityAfter.fileSize == sourceIdentityBefore.fileSize;
            if (!sourceIdentityPreserved) recordFailure(__LINE__);
            sourcePathPreserved = !g_openPath.empty() &&
                _wcsicmp(g_openPath.c_str(), sourcePath.c_str()) == 0 &&
                g_openIdentity.valid &&
                fasticc::SameFileIdentity(g_openIdentity, sourceIdentityAfter);
            if (!sourcePathPreserved) recordFailure(__LINE__);
            if (!SessionDirty()) recordFailure(__LINE__); // A copy cannot checkpoint the source.
            SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(IDC_UNDO, BN_CLICKED), reinterpret_cast<LPARAM>(g_undoButton));
            if (SessionDirty()) recordFailure(__LINE__);
        }
    } catch (...) {
        recordFailure(__LINE__);
    }

    restoreControlledEnvironment();
    emitComplete(failures);
    return static_cast<LRESULT>(failures);
}

#endif // QIEWER_ENABLE_TEST_HOOKS

} // namespace qiewer::psdedit
