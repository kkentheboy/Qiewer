#include "test_hooks.h"

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <commctrl.h>
#include <imm.h>
#include <dwrite.h>
#include <dwrite_1.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dxgi.h>
#include <wrl/client.h>

#include "../../../src/editor_shell_theme.h"
#include "../../../src/edit_control_centering.h"
#include "../../../src/performance_metrics.h"
#include "psd_output_stage.h"
#include "../../../src/file_commit_transaction.h"
#include "../../../src/diagnostics.h"
#include "../../../src/ui/popup_toggle_guard.h"
#include "../../../src/ui/numeric_scrub_edit.h"
#include "../../../src/ui/hsl_color_picker_popup.h"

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
#include "psd_viewport_compositor.h"
#include "text_rasterizer_win.h"
#include "thumbnail_encoder_win.h"
#include "image_replace_win.h"
#include "psd_batch_package.h"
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
constexpr int IDC_IMAGE_EXPORT_BITMAP_BUTTON = 1113;
constexpr int IDC_IMAGE_CHOOSE_FRAME_BUTTON = 1114;
constexpr int IDC_IMAGE_BOUNDARY_FREE = 1115;
constexpr int IDC_IMAGE_BOUNDARY_FRAME = 1116;
constexpr int IDC_IMAGE_FIT_OPT_0 = 1117;
constexpr int IDC_IMAGE_FIT_OPT_1 = 1118;
constexpr int IDC_IMAGE_FIT_OPT_2 = 1119;
constexpr int IDC_LAYER_SEARCH_EDIT = 1201;
constexpr int IDC_LAYER_VIEW_FILTER = 1212;
constexpr int IDC_LAYER_TARGET_MENU = 1213;
constexpr int IDC_LAYER_FILTER_BUTTON = 1216;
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
constexpr int IDC_FONT_SIZE_TRACK = 1215;
// Unified PSD Edit Workspace controls. These live inside the same Qiewer client
// surface; the workspace is a visual overlay, not a second top-level editor.
constexpr int IDC_TOOL_SELECT_MOVE = 1301;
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
constexpr int IDC_TEXT_ALIGN_LEFT = 1332;
constexpr int IDC_TEXT_ALIGN_CENTER = 1333;
constexpr int IDC_TEXT_ALIGN_RIGHT = 1334;
constexpr int IDC_BATCH_LIST = 1340;
constexpr int IDC_BATCH_SEARCH = 1341;
constexpr int IDC_BATCH_FILTER = 1342;
constexpr int IDC_BATCH_NEW_CONTENT = 1343;
constexpr int IDC_BATCH_CHOOSE_IMAGE = 1344;
constexpr int IDC_BATCH_STAGE = 1345;
constexpr int IDC_BATCH_CANCEL = 1346;
constexpr int IDC_BATCH_CONFIRM = 1347;
constexpr int IDC_BATCH_PACKAGE_MENU = 1370;
constexpr int IDC_BATCH_COMPARE_BEFORE = 1371;
constexpr int IDC_BATCH_COMPARE_AFTER = 1372;
constexpr int IDC_BATCH_TYPE_TEXT = 1373;
constexpr int IDC_BATCH_TYPE_IMAGE = 1374;
constexpr int IDC_BATCH_TYPE_ALL = 1375;
constexpr int IDC_BATCH_REVIEW_FILTER = 1376;
constexpr int IDC_BATCH_SHOW_ISSUES = 1377;
constexpr int IDC_BATCH_NEXT_ISSUE = 1378;
constexpr int IDC_BATCH_PROP_TOGGLE = 1379;
constexpr int IDC_BATCH_PROP_RESET_ROW = 1380;
constexpr int IDC_BATCH_FONT_SIZE = 1381;
constexpr int IDC_BATCH_AUTOFIT = 1382;
constexpr int IDC_BATCH_MIN_FONT_SIZE = 1383;
constexpr int IDC_BATCH_IMG_FIT = 1384;
constexpr int IDC_BATCH_IMG_SCALE_TRACK = 1385;
constexpr int IDC_BATCH_IMG_SCALE_EDIT = 1386;
constexpr int IDC_BATCH_IMG_OFFSET_X = 1387;
constexpr int IDC_BATCH_IMG_OFFSET_Y = 1388;
constexpr int IDC_BATCH_IMG_ROTATION = 1389;
constexpr int IDC_BATCH_IMG_RESET_FRAME = 1390;
constexpr int IDC_BATCH_CANCEL_IMPORT = 1391;
constexpr int IDC_BATCH_LOCATE_LAYER = 1392;
constexpr int IDC_BATCH_SORT_MODE = 1393;
constexpr int IDC_BATCH_FIT_CANVAS = 1394;
constexpr int IDC_BATCH_AUTO_CLAMP_CANVAS = 1395;
constexpr int IDC_BATCH_IMG_BOUNDARY_FREE = 1396;
constexpr int IDC_BATCH_IMG_BOUNDARY_FRAME = 1397;
constexpr int IDC_BATCH_IMG_FIT_OPT_0 = 1398;
constexpr int IDC_BATCH_IMG_FIT_OPT_1 = 1399;
constexpr int IDC_BATCH_IMG_FIT_OPT_2 = 1400;
constexpr int IDC_TEXT_AUTOFIT_CHECK = 1401;
constexpr int IDC_TEXT_AUTOFIT_MIN_EDIT = 1402;
constexpr UINT_PTR IDT_BATCH_TRIAL_DEBOUNCE = 2110;
constexpr UINT BATCH_TRIAL_DEBOUNCE_MS = 150;
constexpr UINT_PTR IDT_BATCH_MODE_TOAST = 2112;
constexpr UINT BATCH_MODE_TOAST_HOLD_MS = 5000;
constexpr UINT BATCH_MODE_TOAST_FADE_MS = 600;
constexpr UINT WM_APP_PSD_BATCH_IMPORT_READY = WM_USER + 41;
constexpr UINT WM_APP_PSD_BATCH_EDITOR_BLUR = WM_USER + 42;
constexpr int IDC_IMAGE_OFFSET_X = 1350;
constexpr int IDC_IMAGE_OFFSET_Y = 1351;
constexpr int IDC_IMAGE_ROTATION = 1352;
constexpr int IDC_IMAGE_SCALE_EDIT = 1353;
constexpr int IDC_IMAGE_ROTATION_TRACK = 1354;
constexpr int IDC_CONTAINER_ROTATION_TRACK = 1355;
constexpr int IDC_CLIPPING_MOVE_INDEPENDENT = 1360;
constexpr int IDC_CLIPPING_MOVE_LINKED = 1361;
constexpr int IDC_CLIPPING_MOVE_CANCEL = 1362;
constexpr UINT_PTR IDT_IMAGE_PREVIEW_SETTLE_BASE = 0x40000000u;
constexpr UINT_PTR IDT_IMAGE_EXACT_PREVIEW_QUEUE = 2102;
constexpr UINT_PTR IDT_IMAGE_SCALE_FRAME = 2104;
constexpr UINT_PTR IDT_PSD_ASYNC_RECOVERY = 2105;
constexpr UINT_PTR IDT_PSD_FONT_CATALOG = 2106;
constexpr UINT_PTR IDT_PSD_TEXT_FONT_STATUS = 2107;
constexpr UINT IMAGE_PREVIEW_SETTLE_MS = 90;
constexpr UINT IMAGE_SCALE_FRAME_MS = 8;
constexpr UINT IMAGE_EXACT_PREVIEW_DEBOUNCE_MS = 140;
constexpr UINT PSD_TEXT_FONT_STATUS_DEBOUNCE_MS = 150;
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
HWND g_layerFilterButton = nullptr;
HWND g_layerAliasEdit = nullptr;
HWND g_replaceEdit = nullptr;
HWND g_replaceCurrentButton = nullptr;
HWND g_replaceAllButton = nullptr;
HWND g_fontSearchEdit = nullptr;
HWND g_fontSizeLabel = nullptr;
HWND g_fontSizeEdit = nullptr;
HWND g_fontSizeTrack = nullptr;
HWND g_fontSizeMinusButton = nullptr;
HWND g_fontSizePlusButton = nullptr;
HWND g_saveOriginalButton = nullptr;
HWND g_closeButton = nullptr;
HWND g_dirtyStatus = nullptr;
HWND g_layerList = nullptr;
HWND g_layerTooltip = nullptr;
std::wstring g_layerTooltipText;
int g_layerHoverRow = -1;
int g_layerHoverActionIndex = -1;
int g_layerHoverEyeRow = -1;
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
HWND g_imageExportBitmapButton = nullptr;
HWND g_imageChooseFrameButton = nullptr;
HWND g_imageBoundaryFreeButton = nullptr;
HWND g_imageBoundaryFrameButton = nullptr;
HWND g_imageFitOpt0Button = nullptr;
HWND g_imageFitOpt1Button = nullptr;
HWND g_imageFitOpt2Button = nullptr;
HWND g_imageFitLabel = nullptr;
HWND g_imageFitCombo = nullptr;
HWND g_imageStatus = nullptr;
HWND g_imagePreview = nullptr;
bool g_imagePreviewZOrderInitialized = false;
HWND g_imageScaleTrack = nullptr;
HWND g_imageScaleEdit = nullptr;
HWND g_imageRotationTrack = nullptr;
HWND g_containerRotationTrack = nullptr;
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
HFONT g_uiBoldFont = nullptr;
HFONT g_uiSmallFont = nullptr;
HFONT g_uiSmallBoldFont = nullptr;
HFONT g_uiItalicFont = nullptr;
HFONT g_monoFont = nullptr;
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
HWND g_hoveredOwnerDrawCombo = nullptr;
constexpr UINT_PTR kOwnerDrawComboSubclassId = 3;
constexpr UINT_PTR kMultilineTextEditSubclassId = 4;
qiewer::editorshell::InspectorSplit g_inspectorSplit{};
int g_historyHeight = qiewer::editorshell::kHistoryHeight;
int g_historyScroll = 0;
bool g_historyCollapsed = true;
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
bool g_previewDeviceRecovering = false;
unsigned g_previewDeviceRecoveryAttempts = 0;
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
HWND g_textAlignLeftButton = nullptr;
HWND g_textAlignCenterButton = nullptr;
HWND g_textAlignRightButton = nullptr;
HWND g_textAutoFitCheck = nullptr;
HWND g_textAutoFitMinLabel = nullptr;
HWND g_textAutoFitMinEdit = nullptr;
HWND g_textAutoFitMinUnitLabel = nullptr;
HWND g_batchList = nullptr;
HWND g_batchSearchEdit = nullptr;
HWND g_batchFilterCombo = nullptr;
HWND g_batchNewContentEdit = nullptr;
HWND g_batchChooseImageButton = nullptr;
HWND g_batchStageButton = nullptr;
HWND g_batchCancelButton = nullptr;
HWND g_batchConfirmButton = nullptr;
HWND g_batchPackageButton = nullptr;
HWND g_batchCancelImportButton = nullptr;
HWND g_batchCompareBeforeButton = nullptr;
HWND g_batchCompareAfterButton = nullptr;
HWND g_batchTypeTextButton = nullptr;
HWND g_batchTypeImageButton = nullptr;
HWND g_batchTypeAllButton = nullptr;
HWND g_batchReviewFilterCombo = nullptr;
HWND g_batchShowIssuesButton = nullptr;
HWND g_batchNextIssueButton = nullptr;
HWND g_batchPropToggleButton = nullptr;
HWND g_batchPropResetRowButton = nullptr;
HWND g_batchLocateButton = nullptr;
HWND g_batchFitCanvasButton = nullptr;
HWND g_batchAutoClampCheck = nullptr;
HWND g_batchFontSizeEdit = nullptr;
HWND g_batchFontSizeLabel = nullptr;
HWND g_batchFontSizeUnitLabel = nullptr;
HWND g_batchAutoFitCheck = nullptr;
HWND g_batchMinFontSizeLabel = nullptr;
HWND g_batchMinFontSizeEdit = nullptr;
HWND g_batchMinFontSizeUnitLabel = nullptr;
HWND g_batchAutoFitHintLabel = nullptr;
HWND g_batchSortButton = nullptr;
HWND g_batchImgFitCombo = nullptr;
HWND g_batchImgBoundaryFreeButton = nullptr;
HWND g_batchImgBoundaryFrameButton = nullptr;
HWND g_batchImgFitOpt0Button = nullptr;
HWND g_batchImgFitOpt1Button = nullptr;
HWND g_batchImgFitOpt2Button = nullptr;
HWND g_batchImgScaleTrack = nullptr;
HWND g_batchImgScaleEdit = nullptr;
HWND g_batchImgOffsetXEdit = nullptr;
HWND g_batchImgOffsetYEdit = nullptr;
HWND g_batchImgRotationEdit = nullptr;
HWND g_batchImgResetFrameButton = nullptr;
HWND g_batchPropScrollBar = nullptr;
HIMAGELIST g_batchRowImageList = nullptr;
IDropTarget* g_batchDropTarget = nullptr;
bool g_batchOleInitialized = false;
HWND g_batchTooltip = nullptr;

RECT g_leftPanelRect{};
int g_leftRailDividerY = 0;
RECT g_topPanelRect{};
RECT g_rightPanelRect{};
RECT g_inspectorHeaderRect{};
RECT g_rightLayersRect{};
RECT g_rightPropertiesRect{};
RECT g_inspectorMetaRect{};
RECT g_propertyCardRect{};
RECT g_propertyCardInnerRect{};
RECT g_inspectorStatusRect{};
RECT g_propertyCardFontSearchLinkRect{};
RECT g_propertyCardStatusClickRect{};
enum class PsdInspectorState : uint8_t {
    NoSelection = 0,
    TextLayer,
    PixelContainer,
    ImageContentAdjust,
    SmartObject,
    GroupLayer,
    AdjustmentLayer,
    ProtectedLayer,
    EmptyLayer,
};
enum class PsdInspectorItemKind : uint8_t {
    CardHeader = 0,
    SubBanner,
    SummaryStrip,
    FieldCaption,
    SegmentTray,
    SemanticPill,
    HintText,
    ScaleTicks,
    OverviewRow,
    ParamLabel,
    SectionCard,
};
bool g_inspectorUsesSectionCards = false;
enum class PsdSemanticTone : uint8_t {
    Neutral = 0,
    Success,
    Warning,
    Error,
};
struct PsdInspectorCardItem {
    PsdInspectorItemKind kind = PsdInspectorItemKind::HintText;
    RECT rect{};
    std::wstring text;
    std::wstring rightText;
    qiewer::lucide::Icon icon = qiewer::lucide::Icon::Square;
    PsdSemanticTone tone = PsdSemanticTone::Neutral;
    bool hasIcon = false;
    bool hasInlineAction = false;
    bool readOnlyLocked = false;
    std::wstring inlineActionText;
};
std::vector<PsdInspectorCardItem> g_inspectorCardItems;
PsdInspectorState g_inspectorState = PsdInspectorState::NoSelection;
std::wstring g_inspectorMetaLeft;
std::wstring g_inspectorMetaRight;
std::wstring g_inspectorStatusReason;
bool g_hasDocHeader = false;
uint16_t g_docHeaderVersion = 1;
uint16_t g_docHeaderDepth = 8;
uint16_t g_docHeaderColorMode = 3;
RECT g_canvasRect{};
HWND g_propertyScrollBar = nullptr;
HWND g_moreCommandsButton = nullptr;
HWND g_fitViewButton = nullptr;
fasticc::PopupButtonToggleGuard g_popupToggleGuard{};
int g_propertyScroll = 0;
int g_propertyScrollMaximum = 0;
constexpr int IDC_PROPERTY_SCROLL = 1490;
constexpr int IDC_MORE_COMMANDS = 1491;
constexpr int IDC_FIT_VIEW_BUTTON = 1492;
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
    Batch = 1,
};
PsdWorkspaceTool g_workspaceTool = PsdWorkspaceTool::SelectMove;
// Session-only presentation sub-state for editing image content inside its
// container frame. Never enters g_doc, history, dirty, or revision.
bool g_imageContentAdjustMode = false;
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
double g_canvasPanX = 0.0;
double g_canvasPanY = 0.0;
bool g_batchContentDragging = false;
POINT g_batchDragStartPt{};
double g_batchDragStartOffsetX = 0.0;
double g_batchDragStartOffsetY = 0.0;
size_t g_batchDragKey = 0;
ULONGLONG g_batchModeToastStartedAt = 0;
bool g_batchModeToastActive = false;
bool g_batchModeToastFading = false;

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
    bool revisionBound = true;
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
uint64_t g_exactPreviewGeneration = 0;
bool g_previewDragging = false;
POINT g_previewDragLast{};
POINT g_previewDragLatest{};
bool g_previewDragFramePending = false;
struct PsdTextGapCycleState {
    bool active = false;
    POINT anchorPt{};
    uint64_t revision = 0;
    size_t lastSelectedStack = 0;
    std::vector<size_t> skippedStackIndices;
    bool drilledOnLastUp = false;

    bool pending = false;
    POINT pendingDownPt{};
    double pendingDocX = 0.0;
    double pendingDocY = 0.0;
    size_t pendingStackIndex = 0;

    void ClearPending() noexcept { pending = false; }
    void Reset() noexcept {
        active = false;
        anchorPt = {};
        revision = 0;
        lastSelectedStack = 0;
        skippedStackIndices.clear();
        drilledOnLastUp = false;
        pending = false;
    }
};
PsdTextGapCycleState g_gapCycle;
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
ComPtr<ID2D1Factory1> g_previewD2dFactory;
ComPtr<ID2D1HwndRenderTarget> g_previewD2dTarget;
ComPtr<ID2D1DeviceContext> g_previewD2dContext;
qiewer::psdedit::ViewportCompositor g_viewportCompositor;
std::shared_ptr<const qiewer::psdedit::ViewportScene> g_viewportScene;
uint64_t g_viewportSceneGeneration = 0;
std::shared_ptr<const qiewer::psdedit::ViewportScene> g_originalViewportScene;
struct ViewportDragPreview {
    std::shared_ptr<const qiewer::psdedit::ViewportScene> base, frame;
    uint64_t revision = 0;
    bool scaling = false;
};
bool g_groupInteractionScaling = false;
bool g_finishingImageInteraction = false;
void ClearPsdImageNumericScrubState() noexcept;
ViewportDragPreview g_viewportDragPreview;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
HRESULT g_controlledDeviceLossResult = S_OK;
unsigned g_controlledDeviceLossHits = 0;
uint64_t g_controlledGpuDragPaints = 0;
uint64_t g_controlledGpuScalePaints = 0;
uint64_t g_controlledGpuViewportGeneration = 0;
LARGE_INTEGER g_controlledEndDrawStart{}, g_controlledEndDrawComplete{};
std::atomic<UINT> g_controlledDpiOverride{0};
#endif
ComPtr<ID2D1SolidColorBrush> g_previewChromeFillBrush;
ComPtr<ID2D1SolidColorBrush> g_previewChromeBorderBrush;
ComPtr<ID2D1SolidColorBrush> g_previewHistoryTextBrush;
ComPtr<ID2D1SolidColorBrush> g_previewHistoryEdgeBrush;
ComPtr<ID2D1SolidColorBrush> g_previewHistorySelectedBrush;
ComPtr<IDWriteTextFormat> g_previewHistoryTextFormat;
ComPtr<ID2D1Bitmap> g_previewD2dExactBitmap;
ComPtr<ID2D1Bitmap> g_previewD2dBatchTrialBitmap;
uint64_t g_previewD2dBatchTrialSeq = 0;
ComPtr<ID2D1Bitmap> g_textMoveBackgroundBitmap;
ComPtr<ID2D1Bitmap> g_textMoveGlyphBitmap;
ComPtr<ID2D1SolidColorBrush> g_previewD2dOutlineBrush;
ComPtr<ID2D1StrokeStyle> g_previewD2dDashStroke;
ComPtr<IDWriteTextFormat> g_previewCapsuleTextFormat;
bool g_previewD2dHardware = false;
bool g_previewExactBitmapDirty = true;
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

psdtext::RasterizedText RasterizePsdTextLayer(
    const psdtext::TextRenderSpec& spec,
    double* outAnchorShiftX = nullptr,
    double* outAnchorShiftY = nullptr) {
    if (outAnchorShiftX) *outAnchorShiftX = 0.0;
    if (outAnchorShiftY) *outAnchorShiftY = 0.0;
    if (!spec.horizontal) {
        throw std::runtime_error("v36 raster refresh currently supports horizontal Photoshop text layers only.");
    }
    if (spec.path_text) {
        throw std::runtime_error("This Photoshop layer is text-on-path. v36 preserves it but does not flatten the path layout into a wrong local text cache.");
    }
    if (spec.warped_text) {
        throw std::runtime_error("This Photoshop text layer uses text warp. v36 preserves the PSD metadata but will not rasterize a wrong unwarped cache.");
    }
    if (spec.rotated_or_skewed && !spec.has_geometry_transform) {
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
    } else if (!spec.rotated_or_skewed && spec.transform_xx > 1e-4 && spec.transform_yy > 1e-4 &&
               std::isfinite(spec.transform_xx) && std::isfinite(spec.transform_yy)) {
        localToDocX = std::hypot(spec.transform_xx, spec.transform_xy);
        localToDocY = std::hypot(spec.transform_yx, spec.transform_yy);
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
        // Seed calibration with localToDoc scale so downscaled paragraph text
        // (e.g. transform_xx = 0.48) does not falsely wrap inside the document-
        // pixel layout box before calibration and collapse calibrationY.
        const double initialCalX = spec.has_reference_raster_ink
            ? std::clamp(localToDocX, 0.10, 10.0) : 1.0;
        const double initialCalY = spec.has_reference_raster_ink
            ? std::clamp(localToDocY, 0.10, 10.0) : 1.0;
        auto uncalibratedOriginal = textraster::Rasterize(makeRequest(
            Utf8ToWide(spec.original_text_utf8),
            *originalFont,
            spec.original_font_size,
            static_cast<float>(spec.horizontal_scale * initialCalX),
            static_cast<float>(spec.vertical_scale * initialCalY)));

        const double dwW = static_cast<double>(
            uncalibratedOriginal.local_ink_right - uncalibratedOriginal.local_ink_left);
        const double dwH = static_cast<double>(
            uncalibratedOriginal.local_ink_bottom - uncalibratedOriginal.local_ink_top);

        if (spec.has_reference_raster_ink) {
            const double refW = spec.reference_ink_right - spec.reference_ink_left;
            const double refH = spec.reference_ink_bottom - spec.reference_ink_top;
            if (dwW > 1.0 && dwH > 1.0 && refW > 1.0 && refH > 1.0) {
                calibrationX = std::clamp((refW / dwW) * initialCalX, 0.10, 10.0);
                calibrationY = std::clamp((refH / dwH) * initialCalY, 0.10, 10.0);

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

    auto finalReq = makeRequest(
        Utf8ToWide(spec.text_utf8),
        *targetFont,
        spec.font_size,
        static_cast<float>(spec.horizontal_scale * calibrationX),
        static_cast<float>(spec.vertical_scale * calibrationY));
    double origCenterX = 0.0, origCenterY = 0.0;
    bool preserveCenter = false;
    if (spec.has_geometry_transform) {
        const double sx = spec.user_scale_x;
        const double sy = spec.user_scale_y;
        const double rad = spec.user_rotation_degrees * 3.14159265358979323846 / 180.0;
        const double c = std::cos(rad);
        const double s = std::sin(rad);
        const double calSx = spec.horizontal_scale * calibrationX * sx;
        const double calSy = spec.vertical_scale * calibrationY * sy;
        finalReq.use_affine_matrix = true;
        finalReq.m11 = static_cast<float>(calSx * c);
        finalReq.m12 = static_cast<float>(calSx * s);
        finalReq.m21 = static_cast<float>(-calSy * s);
        finalReq.m22 = static_cast<float>(calSy * c);
        if (spec.has_reference_raster_ink) {
            origCenterX = (spec.reference_ink_left + spec.reference_ink_right) * 0.5;
            origCenterY = (spec.reference_ink_top + spec.reference_ink_bottom) * 0.5;
            preserveCenter = true;
        }
    }
    auto rendered = textraster::Rasterize(finalReq);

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

    double shiftX = 0.0, shiftY = 0.0;
    if (preserveCenter) {
        const double newCx = documentAnchorX + (rendered.local_ink_left + rendered.local_ink_right) * 0.5;
        const double newCy = documentAnchorY + (rendered.local_ink_top + rendered.local_ink_bottom) * 0.5;
        shiftX = std::round(origCenterX - newCx);
        shiftY = std::round(origCenterY - newCy);
        if (outAnchorShiftX) *outAnchorShiftX = shiftX;
        if (outAnchorShiftY) *outAnchorShiftY = shiftY;
    }
    out.left = static_cast<int32_t>(std::floor(documentAnchorX + shiftX + rendered.local_crop_left));
    out.top = static_cast<int32_t>(std::floor(documentAnchorY + shiftY + rendered.local_crop_top));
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
    double scaleX = 1.0;
    double scaleY = 1.0;
    double rotationDegrees = 0.0;
    bool aspectLocked = true;
    bool autoFitEnabled = true;
    double autoFitMinFontSize = 0.0;
    bool dirty = false;
    bool fontChanged = false;
    bool fontSizeChanged = false;
    bool colorChanged = false;
    bool alignmentChanged = false;
    bool textBoxChanged = false;
    std::optional<std::array<double, 4>> editedTextBox;
    bool nameChanged = false;

    bool paragraphText = false;
    bool hasTextBox = false;
    double textBoxLeft = 0.0;
    double textBoxTop = 0.0;
    double textBoxRight = 0.0;
    double textBoxBottom = 0.0;
    double textBoxDocWidth = 0.0;
    double textBoxDocHeight = 0.0;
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

bool HasTextGeometryTransform(const LayerInfo& layer) noexcept {
    return std::fabs(layer.scaleX - 1.0) > 1e-6 ||
           std::fabs(layer.scaleY - 1.0) > 1e-6 ||
           std::fabs(layer.rotationDegrees) > 1e-6;
}

bool HasTextRasterChange(const LayerInfo& layer) noexcept {
    return layer.editedText != layer.originalText || layer.fontChanged ||
           layer.fontSizeChanged || layer.colorChanged || layer.alignmentChanged ||
           layer.textBoxChanged || HasTextGeometryTransform(layer);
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
    bool emptyLayer = false;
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
    bool hasActivePixelMask = false;
    bool maskRelativeToLayer = false;
    uint8_t maskDefaultValue = 255;
    psdtext::LayerBounds originalMaskBounds{};
    double maskOffsetX = 0.0;
    double maskOffsetY = 0.0;
    double maskScaleX = 1.0;
    double maskScaleY = 1.0;
    bool hasVectorMask = false;
    bool vectorMaskLinked = true;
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
    std::shared_ptr<const qiewer::psdedit::ViewportPixels> cachedReplacementViewportPixels;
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

void PrepareEmptyLayerImport(ImageLayerUiInfo& image, const DecodedReplacementImage& source) {
    if (!image.emptyLayer) return;
    if (source.width == 0 || source.height == 0 || source.width > 32768 || source.height > 32768 ||
        static_cast<uint64_t>(source.width) * source.height > 134217728)
        throw std::runtime_error("Imported image exceeds the PSD editor safety budget.");
    auto& container = image.currentContainer;
    container.x = std::clamp(container.x, 0.0, static_cast<double>(INT32_MAX) - source.width);
    container.y = std::clamp(container.y, 0.0, static_cast<double>(INT32_MAX) - source.height);
    container.width = source.width;
    container.height = source.height;
    image.containerMode = ContainerMode::Adjusted;
    SyncImageBoundsFromContainer(image);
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

std::optional<qiewer::psdedit::ViewportRect> ComputeImageMaskBounds(const ImageLayerUiInfo& image) {
    if (!image.hasActivePixelMask || !image.originalMaskBounds.valid()) return std::nullopt;
    const auto& mb = image.originalMaskBounds;
    if (!image.curvesAdjustment && !image.maskRelativeToLayer) {
        return qiewer::psdedit::ViewportRect{
            static_cast<float>(mb.left), static_cast<float>(mb.top),
            static_cast<float>(mb.right), static_cast<float>(mb.bottom)};
    }
    // In free-bounds (整图显示) mode, keep the original pixel mask size and
    // only follow the layer center shift so aspect-ratio changes do not warp it.
    if (image.containerMode == ContainerMode::Removed) {
        const double origCx = image.originalContainer.x + image.originalContainer.width * 0.5;
        const double origCy = image.originalContainer.y + image.originalContainer.height * 0.5;
        const double curCx = image.currentContainer.x + image.currentContainer.width * 0.5;
        const double curCy = image.currentContainer.y + image.currentContainer.height * 0.5;
        const double dx = curCx - origCx;
        const double dy = curCy - origCy;
        return qiewer::psdedit::ViewportRect{
            static_cast<float>(mb.left + dx), static_cast<float>(mb.top + dy),
            static_cast<float>(mb.right + dx), static_cast<float>(mb.bottom + dy)};
    }
    const double ow = std::max(1.0, image.originalContainer.width);
    const double oh = std::max(1.0, image.originalContainer.height);
    const double sx = image.currentContainer.width / ow;
    const double sy = image.currentContainer.height / oh;
    const double l = image.currentContainer.x + (mb.left - image.originalContainer.x) * sx;
    const double t = image.currentContainer.y + (mb.top - image.originalContainer.y) * sy;
    const double w = std::max(1.0, static_cast<double>(mb.right - mb.left) * sx);
    const double h = std::max(1.0, static_cast<double>(mb.bottom - mb.top) * sy);
    return qiewer::psdedit::ViewportRect{
        static_cast<float>(l), static_cast<float>(t),
        static_cast<float>(l + w), static_cast<float>(t + h)};
}

// Match the exact image transform's fit mode, offset, rotation and container
// clipping so S3 ViewportCompositor renders replaced, smart-object, masked,
// effect-overlay, and rotated layers directly without a CPU fast backdrop.
std::optional<qiewer::psdedit::ViewportPlacement> ViewportImagePlacement(const ImageLayerUiInfo& image) {
    if (image.curvesAdjustment || image.right <= image.left || image.bottom <= image.top)
        return std::nullopt;
    using qiewer::psdedit::ViewportRect;
    using qiewer::psdedit::ViewportPlacement;
    const ViewportRect container{static_cast<float>(image.left), static_cast<float>(image.top),
        static_cast<float>(image.right), static_cast<float>(image.bottom)};
    const float rotation = static_cast<float>(image.imageRotation + image.currentContainer.rotation);
    if (image.containerMode == ContainerMode::Removed) {
        return ViewportPlacement{container, std::nullopt, rotation};
    }
    const auto [srcW, srcH] = ImageIntrinsicSize(image);
    const double targetW = std::max(1.0, static_cast<double>(image.right - image.left));
    const double targetH = std::max(1.0, static_cast<double>(image.bottom - image.top));
    const ImageFitMode fitMode = image.sourceImage ? image.fitMode : ImageFitMode::Stretch;
    const ImagePlacement placed = ResolveImagePlacement(
        srcW, srcH, targetW, targetH, fitMode, image.userScale, image.offsetX, image.offsetY);
    const double left = image.left + placed.offset_x;
    const double top = image.top + placed.offset_y;
    return ViewportPlacement{
        {static_cast<float>(left), static_cast<float>(top),
         static_cast<float>(left + placed.width), static_cast<float>(top + placed.height)},
        container,
        rotation};
}

void ApplyFreeBoundsFitPlacement(ImageLayerUiInfo& ii, ImageFitMode mode, bool preserveCurrentCenter) {
    const auto [srcW, srcH] = ImageIntrinsicSize(ii);
    const double refW = std::max(1.0, ii.originalContainer.width);
    const double refH = std::max(1.0, ii.originalContainer.height);
    const double cx = preserveCurrentCenter
        ? (ii.currentContainer.x + ii.currentContainer.width * 0.5)
        : (ii.originalContainer.x + ii.originalContainer.width * 0.5);
    const double cy = preserveCurrentCenter
        ? (ii.currentContainer.y + ii.currentContainer.height * 0.5)
        : (ii.originalContainer.y + ii.originalContainer.height * 0.5);
    const ImageFitMode safeMode = (mode == ImageFitMode::Stretch) ? ImageFitMode::Contain : mode;
    const ImagePlacement placed = ResolveImagePlacement(srcW, srcH, refW, refH, safeMode, 1.0, 0.0, 0.0);
    ii.fitMode = safeMode;
    ii.containerMode = ContainerMode::Removed;
    ii.currentContainer.x = cx - placed.width * 0.5;
    ii.currentContainer.y = cy - placed.height * 0.5;
    ii.currentContainer.width = placed.width;
    ii.currentContainer.height = placed.height;
    ii.removedBaseContainer = ii.currentContainer;
    ii.removedBaseValid = true;
    ii.removedScale = 1.0;
    ii.userScale = 1.0;
    ii.offsetX = 0.0;
    ii.offsetY = 0.0;
    ii.pendingRaster.reset();
    SyncImageBoundsFromContainer(ii);
}

void BakeImageIntoRemovedContainer(ImageLayerUiInfo& ii) {
    const ImageFitMode savedFit = ii.sourceImage ? ii.fitMode : ImageFitMode::Stretch;
    const double rot = ii.currentContainer.rotation + ii.imageRotation;
    ii.currentContainer = CurrentImageContentFrame(ii);
    ii.currentContainer.rotation = rot;
    ii.removedBaseContainer = ii.currentContainer;
    ii.removedBaseValid = true;
    ii.removedScale = 1.0;
    ii.containerMode = ContainerMode::Removed;
    // Preserve fitMode when a replacement image exists so users can toggle
    // fit modes (Contain/Cover/Center) or boundary mode losslessly in place.
    ii.fitMode = ii.sourceImage ? savedFit : ImageFitMode::Stretch;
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
std::optional<UnifiedLayerRef> HitTestWorkspaceLayerImpl(
    double canvasX, double canvasY,
    std::span<const size_t> skipStackIndices,
    bool* outTextBoxGap);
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
bool PsdImageContentAdjustActive() noexcept;
bool CanEnterImageContentAdjustMode(size_t imageIndex, std::wstring* reason = nullptr);
void SetImageContentAdjustMode(bool active, bool commitPendingInteraction = true);
UINT PsdWorkspaceDpi(HWND hwnd) noexcept;
int PsdUiPx(HWND hwnd, int logical) noexcept;
void Layout(HWND hwnd);
void SetPsdDynamicLabelText(HWND control, const std::wstring& text);
bool ScrollPropertyWheel(WPARAM wParam, LPARAM lParam);
void LoadContainerControls();
void RefreshTextOverflowWarningUi();
void SyncBatchListItemHeights(HWND hwnd);
void BatchListEnsureVisible(int row);
void PositionBatchExpandedControls();
bool BatchHasDraft() noexcept;
void PopulateBatchList(bool preserveScrollAndSelection);
void UpdateBatchPropertyControls();
void UpdateBatchFooterAndHeaderUi();
struct BatchSyncChangeItem;
bool ShowBatchSyncConfirmDialog(
    HWND owner,
    const std::vector<BatchSyncChangeItem>& items,
    bool layoutChanged,
    const std::wstring& layoutMsg,
    const std::vector<std::wstring>& globalWarnings = {});
void JumpPsdHistoryTo(size_t targetUndoCount);
bool CanEditParagraphTextBox(const LayerInfo& li) noexcept;
void BuildAndQueueBatchTrial(bool keepCompareMode = true);
void SetDoubleControl(HWND edit, double value);
void RebuildImagePreviewCache();
void RefreshImageBasePreview(bool includeCurrentTextEdits);
void UpdateImagePreviewHint();
void SetPsdOperationStatus(const std::wstring& text);
void UpdateImageTransformTextOnly(bool force = false);
void ReleasePreviewD2DTarget();
void RequestTextMoveProxy(size_t index);
void UpdateViewportDragPreview();
std::shared_ptr<const qiewer::psdedit::ViewportScene> ResolveActiveViewportScene();
bool PrepareViewportDragPreviewBase(bool scaling = false);
bool PrepareViewportDragPreviewBaseFrom(
    bool scaling, std::shared_ptr<const qiewer::psdedit::ViewportScene> base);
bool GroupMoveCapability(const UnifiedLayerRef& group, std::wstring* reason = nullptr);
bool GroupScaleCapability(const UnifiedLayerRef& group, std::wstring* reason = nullptr);
std::optional<LayerContainerState> ComputeGroupBounds(const ITextDocument& doc, const UnifiedLayerRef& group);
void LoadGroupLayerIntoUi(const UnifiedLayerRef& group);
void UpdateGroupTransformUi();
void QueueExactPreviewAsync();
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
    bool explicitClear = false;
    bool contentOverridden = false;
    bool fontSizeOverridden = false;
    double fontSize = 0.0;
    bool autoFitEnabled = true;
    bool autoFitOverridden = false;
    double autoFitMinFontSize = 0.0;
    double autoFitResultSize = 0.0;
    bool autoFitFailed = false;
    bool canvasShiftApplied = false;
    int32_t shiftX = 0;
    int32_t shiftY = 0;
    bool freeBoundsOverridden = false;
    bool freeBounds = false;
    bool fitModeOverridden = false;
    ImageFitMode fitMode = ImageFitMode::Cover;
    bool transformOverridden = false;
    double userScale = 1.0;
    double offsetX = 0.0;
    double offsetY = 0.0;
    double imageRotation = 0.0;
    std::shared_ptr<DecodedReplacementImage> decodedImage;
    std::shared_ptr<LayerThumbBitmap> decodedThumbnail;
    bool enabled = true;
    bool fromPackage = false;
    int excelRow = 0;
    std::wstring packageMatchStem;
    std::wstring importError;
};
struct BatchRowDiagnostic {
    bool isError = false;
    std::wstring shortTag;
    std::wstring message;
};
struct BatchUiLayout {
    RECT panel{};
    RECT header{};
    RECT hint{};
    RECT compareRow{};
    RECT typeRow{};
    RECT searchRow{};
    RECT issueBanner{};
    RECT list{};
    RECT propCard{};
    RECT footer{};
    RECT footerSummary{};
    bool propCollapsed = false;
    bool propExpandedView = false;
    bool showCompare = false;
    bool showHint = false;
    bool showIssueBanner = false;
    bool showFooterActions = false;
    int propScroll = 0;
    int propScrollMax = 0;
};
struct BatchImageFileSignature {
    std::wstring normalizedPath;
    uint64_t fileSize = 0;
    int64_t lastWriteTicks = 0;
    const DecodedReplacementImage* appliedSourcePtr = nullptr;
};
struct BatchSessionState {
    bool compareBefore = false;
    int typeFilter = 0;   // 0=文本, 1=图片
    int reviewFilter = 0; // 0=全部条目, 1=已修改, 2=仅问题
    uint64_t draftSequence = 0;
    uint64_t trialReadySequence = 0;
    bool trialBusy = false;
    bool trialPreviewReady = false;
    bool propertyViewExpanded = false;
    bool sortByVisualOrder = true;
    std::unordered_map<size_t, bool> autoClampByKey;
    std::optional<size_t> expandedKey;
    bool layoutChangedWarning = false;
    bool exportIncludeHidden = false;
    std::wstring statusHint;
    std::filesystem::path lastPackageDir;
    std::unordered_map<size_t, BatchImageFileSignature> lastSyncedImageSignatures;
    std::shared_ptr<class ITextDocument> baselineDoc;
    std::shared_ptr<class ITextDocument> trialDoc;
    TextOverflowWarnings baselineOverflowWarnings;
    TextOverflowWarnings trialOverflowWarnings;
    std::vector<uint8_t> trialBgra;
    uint32_t trialWidth = 0;
    uint32_t trialHeight = 0;
    std::shared_ptr<const qiewer::psdedit::ViewportScene> trialViewportScene;
    std::unordered_map<std::wstring, std::shared_ptr<DecodedReplacementImage>> decodedAssetCache;
    std::unordered_map<size_t, std::vector<BatchRowDiagnostic>> diagnostics;
    std::unordered_set<size_t> checkedForExport;
    std::unordered_set<size_t> selectedKeys;
    std::optional<size_t> activeKey;
    std::unordered_map<size_t, std::wstring> groupPaths;
    bool importBusy = false;
    std::atomic<uint64_t> importGeneration{0};
    std::thread importWorker;
    BatchUiLayout layout{};
    int pendingApplyAfterExact = 0;
    bool imeComposing = false;
    std::vector<size_t> visibleKeys;
    bool applyingListSelection = false;
    // Presentation binding; draft content remains owned by g_batchPending.
    std::optional<size_t> inlineEditKey;
    std::optional<size_t> dropHoverKey;
    bool positioningEditor = false;
};
BatchSessionState g_batchSession;
std::unordered_map<std::size_t, BatchPendingEdit> g_batchPending;
void PositionBatchInlineEditor();
void CommitBatchInlineText();
void EndBatchInlineEdit(bool commit);
void ClearBatchDropHover();
bool BeginBatchTextEditAtCanvasPoint(double x, double y);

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
    bool revisionBound = true;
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
bool PsdPanelRectVisible(const RECT& rect) noexcept;
void InvalidateLayerListRow(HWND list, int row) noexcept;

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
    g_layerHoverRow = -1;
    g_layerHoverActionIndex = -1;
    g_layerHoverEyeRow = -1;
    if (g_layerViewFilter) SendMessageW(g_layerViewFilter, CB_SETCURSEL, 1, 0);
    if (g_layerFilterButton) InvalidateRect(g_layerFilterButton, nullptr, FALSE);
    if (g_layerSearchEdit) SetWindowTextW(g_layerSearchEdit, L"");
    if (g_layerAliasEdit) SetWindowTextW(g_layerAliasEdit, L"");
}

bool ImageLayerVisibleInUnifiedPanel(const ImageLayerUiInfo& ii) {
    // Curves adjustment layers are S4 movable targets (via their mask bounds).
    // Other adjustment/fill/diagnostic-only layers stay in the tree as Other.
    if (ii.curvesAdjustment && ii.curves.valid) return true;
    if (ii.adjustmentOrFill) return false;
    if (ii.emptyLayer) return true;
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
    virtual psdtext::OperationCapability operationCapability(size_t rawIndex, psdtext::LayerOperation operation) const = 0;
    virtual std::vector<size_t> operationTargets(size_t rawIndex, psdtext::LayerOperation operation) const = 0;
    virtual bool operationCovers(size_t rawIndex, psdtext::LayerOperation operation,
        const std::vector<size_t>& captured, std::string& reason) const = 0;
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
    virtual std::optional<psdtext::TextRenderSpec> textRenderSpec(size_t i) const = 0;
    struct ViewportPreparation {
        qiewer::psdedit::ViewportResources& resources;
        std::function<bool()> canceled;
        std::function<void(const std::shared_ptr<const qiewer::psdedit::ViewportScene>&)> publish;
        std::shared_ptr<const qiewer::psdedit::ViewportScene> scene;
        std::optional<psdtext::LayerRasterRequest> sampling;
        bool viewportOnly = false;
    };
    virtual void prepareViewport(ViewportPreparation& viewport) const = 0;
    virtual std::optional<psdtext::RgbRaster> editedTextPreview(uint32_t maxEdge, std::string& note,
        TextOverflowWarnings* overflow = nullptr, ViewportPreparation* viewport = nullptr,
        psdtext::TextCompositeFidelity* fidelity = nullptr) const = 0;
    virtual psdtext::SaveReport saveAs(const std::wstring& path) const = 0;
    virtual std::shared_ptr<ITextDocument> snapshot() const = 0;
    virtual bool hasVisualTextEdit() const = 0;
    virtual bool layerVisible(size_t stackIndex) const = 0;
    virtual void setLayerVisible(size_t stackIndex, bool visible) = 0;
    virtual bool hasVisibilityEdit() const = 0;
    virtual const std::unordered_map<size_t, bool>& visibilityOverrides() const = 0;
    virtual LayerCapability imageSourceReplacementCapability(size_t i) const = 0;
    virtual bool canRewriteSmartObjectBounds(size_t i, std::string* reason = nullptr) const = 0;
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

LayerCapability CommitCapability(const psdtext::OperationCapability& capability) {
    return {capability.canCommitEdit, Utf8ToWide(capability.commitReason)};
}

bool PsdTextGeometryScaleEnabled(const ITextDocument& doc, size_t index) {
    return doc.operationCapability(doc.info(index).stackIndex, psdtext::LayerOperation::TextGeometryScale)
        .canCommitEdit;
}

LayerCapability TextVisualEditCapability(const ITextDocument& doc, size_t i) {
    if (i >= doc.layerCount()) return {false, L"文字图层索引无效"};
    return CommitCapability(doc.operationCapability(doc.info(i).stackIndex, psdtext::LayerOperation::EditText));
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
            li.hasTextBox = initialSpec.paragraph_text && initialSpec.has_text_box;
            li.textBoxLeft = initialSpec.text_box_left;
            li.textBoxTop = initialSpec.text_box_top;
            li.textBoxRight = initialSpec.text_box_right;
            li.textBoxBottom = initialSpec.text_box_bottom;
            {
                const double sx = std::hypot(initialSpec.transform_xx, initialSpec.transform_xy);
                const double sy = std::hypot(initialSpec.transform_yx, initialSpec.transform_yy);
                if (li.hasTextBox) {
                    li.textBoxDocWidth = std::max(0.0, (li.textBoxRight - li.textBoxLeft) * (sx > 1e-6 ? sx : 1.0));
                    li.textBoxDocHeight = std::max(0.0, (li.textBoxBottom - li.textBoxTop) * (sy > 1e-6 ? sy : 1.0));
                }
            }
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
            ii.emptyLayer = src.empty_layer;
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
            const auto meta = doc_->layerMetadata(src.stack_index);
            if (const auto& m = meta.user_mask ? meta.user_mask : meta.real_mask) {
                ii.hasActivePixelMask = !m->disabled && m->bounds.valid();
                ii.maskRelativeToLayer = m->relative_to_layer;
                ii.maskDefaultValue = m->default_value;
                if (ii.hasActivePixelMask) {
                    const int64_t ox = m->relative_to_layer ? src.left : 0;
                    const int64_t oy = m->relative_to_layer ? src.top : 0;
                    ii.originalMaskBounds = {
                        static_cast<int32_t>(m->bounds.top + oy),
                        static_cast<int32_t>(m->bounds.left + ox),
                        static_cast<int32_t>(m->bounds.bottom + oy),
                        static_cast<int32_t>(m->bounds.right + ox)};
                }
            }
            if (meta.vector_mask && meta.vector_mask->valid) {
                ii.vectorMaskLinked = meta.vector_mask->linked_to_layer;
            }
            for (const auto& fx : src.layer_effect_names) ii.layerEffectNames.push_back(Utf8ToWide(fx));
            ii.blendMode = src.blend_mode;
            ii.opacity = src.opacity;
            ii.clipping = src.clipping;
            ii.protectionFlags = src.protection_flags;
            if (ii.curvesAdjustment && ii.curves.valid) {
                if (ii.hasActivePixelMask && ii.originalMaskBounds.valid()) {
                    ii.top = ii.originalMaskBounds.top;
                    ii.left = ii.originalMaskBounds.left;
                    ii.bottom = ii.originalMaskBounds.bottom;
                    ii.right = ii.originalMaskBounds.right;
                } else {
                    ii.top = 0; ii.left = 0;
                    ii.bottom = static_cast<int32_t>(doc_->height());
                    ii.right = static_cast<int32_t>(doc_->width());
                }
            } else {
                ii.top = src.top; ii.left = src.left; ii.bottom = src.bottom; ii.right = src.right;
            }
            ii.originalContainer = LayerContainerState{
                static_cast<double>(ii.left), static_cast<double>(ii.top),
                static_cast<double>(std::max<int64_t>(0, static_cast<int64_t>(ii.right) - ii.left)),
                static_cast<double>(std::max<int64_t>(0, static_cast<int64_t>(ii.bottom) - ii.top)), 0.0};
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
    psdtext::LayerRecordInfo rawLayerInfo(size_t i) const override {
        auto info = doc_->layerRecordInfo(i);
        if (const auto it = visibility_overrides_.find(i); it != visibility_overrides_.end()) {
            info.visible = it->second;
        }
        return info;
    }
    psdtext::OperationCapability operationCapability(size_t rawIndex, psdtext::LayerOperation operation) const override {
        if (rawIndex >= rawLayerCount()) return doc_->operationCapability(rawIndex, operation);
        const auto record = doc_->layerRecordInfo(rawIndex);
        const auto* image = record.image_index ? &image_entries_[*record.image_index] : nullptr;
        const bool stagedContent = image && (image->sourceImage || image->pendingRaster.has_value());
        return doc_->operationCapability(rawIndex, operation, {}, stagedContent);
    }
    std::vector<size_t> operationTargets(size_t rawIndex, psdtext::LayerOperation operation) const override {
        return doc_->operationTargets(rawIndex, operation);
    }
    bool operationCovers(size_t rawIndex, psdtext::LayerOperation operation,
        const std::vector<size_t>& captured, std::string& reason) const override {
        const auto record = doc_->layerRecordInfo(rawIndex);
        const auto* image = record.image_index ? &image_entries_[*record.image_index] : nullptr;
        const bool stagedContent = image && (image->sourceImage || image->pendingRaster.has_value());
        return doc_->operationCovers(rawIndex, operation, captured,
            doc_->operationTargets(rawIndex, operation), reason, stagedContent);
    }
    uint16_t depth() const override { return doc_->depth(); }
    uint16_t colorMode() const override { return doc_->colorMode(); }
    bool supportsCompositeRefresh() const override { return doc_->supportsCompositeRefresh(); }
    uint32_t documentWidth() const override { return doc_->width(); }
    uint32_t documentHeight() const override { return doc_->height(); }
    std::optional<psdtext::ImageRaster> originalImageRaster(size_t i) const override {
        if (image_entries_.at(i).emptyLayer) return psdtext::ImageRaster{1, 1, {0, 0, 0, 0}};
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
    std::optional<psdtext::TextRenderSpec> textRenderSpec(size_t i) const override {
        if (i >= entries_.size()) return std::nullopt;
        auto spec = doc_->renderSpec(i);
        const auto& e = entries_[i];
        spec.text_utf8 = WideToUtf8(e.editedText);
        if (e.fontChanged && e.chosenFontPs.has_value()) {
            spec.font_postscript_name = WideToUtf8(*e.chosenFontPs);
        }
        if (e.fontSizeChanged) spec.font_size = e.editedFontSize;
        if (e.colorChanged) {
            spec.fill_r = e.editedFillR;
            spec.fill_g = e.editedFillG;
            spec.fill_b = e.editedFillB;
        }
        if (e.alignmentChanged) spec.justification = e.editedJustification;
        if (e.textBoxChanged && e.editedTextBox) {
            spec.has_text_box = true;
            spec.text_box_left = (*e.editedTextBox)[0];
            spec.text_box_top = (*e.editedTextBox)[1];
            spec.text_box_right = (*e.editedTextBox)[2];
            spec.text_box_bottom = (*e.editedTextBox)[3];
        }
        return spec;
    }

    void prepareViewport(ViewportPreparation& viewport) const override {
        prepareViewport(viewport, *doc_, {});
    }

    void prepareViewport(ViewportPreparation& viewport, const psdtext::Document& prepared,
        std::span<const size_t> changedText) const {
        // S3 ViewportCompositor handles translations, placements, rotations,
        // replacements, empty-layer imports, shared Smart Objects, linked/unlinked
        // pixel & vector masks, Curves adjustment moves, and groups uniformly.
        try {
            std::vector<qiewer::psdedit::ViewportTranslation> translations;
            std::vector<qiewer::psdedit::ViewportLayerOverride> overrides;
            std::unordered_map<const DecodedReplacementImage*,
                std::shared_ptr<const qiewer::psdedit::ViewportPixels>> sharedPixels;
            for (const auto& text : entries_) {
                const bool geomChanged = HasTextGeometryTransform(text);
                if (geomChanged && text.originalBounds) {
                    const auto& ob = *text.originalBounds;
                    const double origW = std::max(1.0, static_cast<double>(ob[3] - ob[1]));
                    const double origH = std::max(1.0, static_cast<double>(ob[2] - ob[0]));
                    const double cx = (static_cast<double>(ob[1] + ob[3]) * 0.5) + text.translationX;
                    const double cy = (static_cast<double>(ob[0] + ob[2]) * 0.5) + text.translationY;
                    const double dw = origW * text.scaleX;
                    const double dh = origH * text.scaleY;
                    qiewer::psdedit::ViewportLayerOverride ov;
                    ov.recordIndex = text.stackIndex;
                    ov.placement = qiewer::psdedit::ViewportPlacement{
                        {static_cast<float>(cx - dw * 0.5), static_cast<float>(cy - dh * 0.5),
                         static_cast<float>(cx + dw * 0.5), static_cast<float>(cy + dh * 0.5)},
                        std::nullopt,
                        static_cast<float>(text.rotationDegrees)};
                    overrides.push_back(std::move(ov));
                } else if (HasTextTranslation(text)) {
                    translations.push_back({text.stackIndex, text.translationX, text.translationY});
                }
            }
            for (const auto& image : image_entries_) {
                const bool replaced = image.sourceImage != nullptr;
                const bool containerChanged = ImageContainerChanged(image);
                const bool contentChanged = ImageContentTransformChanged(image);
                if (!replaced && !containerChanged && !contentChanged) continue;
                if (image.curvesAdjustment) {
                    if (containerChanged) {
                        qiewer::psdedit::ViewportLayerOverride ov;
                        ov.recordIndex = image.stackIndex;
                        ov.maskBounds = ComputeImageMaskBounds(image);
                        overrides.push_back(std::move(ov));
                    }
                    continue;
                }
                if (replaced) {
                    qiewer::psdedit::ViewportLayerOverride ov;
                    ov.recordIndex = image.stackIndex;
                    auto& cached = sharedPixels[image.sourceImage.get()];
                    if (!cached) {
                        psdtext::ImageRaster raw{
                            image.sourceImage->width, image.sourceImage->height, image.sourceImage->rgba};
                        cached = std::make_shared<const qiewer::psdedit::ViewportPixels>(
                            qiewer::psdedit::PremultiplyViewportPixels(std::move(raw)));
                    }
                    ov.pixels = cached;
                    ov.bounds = psdtext::LayerBounds{image.top, image.left, image.bottom, image.right};
                    ov.placement = ViewportImagePlacement(image);
                    ov.maskBounds = ComputeImageMaskBounds(image);
                    ov.forceVisibleEmpty = image.emptyLayer;
                    overrides.push_back(std::move(ov));
                    continue;
                }
                const auto& original = image.originalContainer;
                const auto& current = image.currentContainer;
                const bool pureTranslation =
                    image.containerMode != ContainerMode::Removed && !contentChanged &&
                    std::fabs(original.width - current.width) <= 1e-6 &&
                    std::fabs(original.height - current.height) <= 1e-6 &&
                    std::fabs(original.rotation - current.rotation) <= 1e-6;
                if (pureTranslation) {
                    const auto bounds = doc_->layerRecordInfo(image.stackIndex).bounds;
                    translations.push_back({image.stackIndex, static_cast<int64_t>(image.left) - bounds.left,
                        static_cast<int64_t>(image.top) - bounds.top});
                    continue;
                }
                auto placement = ViewportImagePlacement(image);
                if (!placement) return;
                qiewer::psdedit::ViewportLayerOverride ov;
                ov.recordIndex = image.stackIndex;
                ov.placement = std::move(placement);
                ov.maskBounds = ComputeImageMaskBounds(image);
                overrides.push_back(std::move(ov));
            }
            for (const auto& [stackIndex, visible] : visibility_overrides_) {
                auto it = std::find_if(overrides.begin(), overrides.end(),
                    [&](const auto& ov) { return ov.recordIndex == stackIndex; });
                if (it != overrides.end()) {
                    it->visible = visible;
                } else {
                    qiewer::psdedit::ViewportLayerOverride ov;
                    ov.recordIndex = stackIndex;
                    ov.visible = visible;
                    overrides.push_back(std::move(ov));
                }
            }
            std::string reason;
            viewport.scene = viewport.resources.Prepare(doc_, changedText, translations,
                [&](size_t index) { return prepared.textLayerRaster(index); },
                viewport.canceled, reason, viewport.sampling, true, overrides);
            if (viewport.scene && !viewport.canceled()) viewport.publish(viewport.scene);
        } catch (const std::exception&) {
            viewport.scene.reset();
        }
    }

    std::optional<psdtext::RgbRaster> editedTextPreview(uint32_t maxEdge, std::string& note,
        TextOverflowWarnings* overflow = nullptr, ViewportPreparation* viewport = nullptr,
        psdtext::TextCompositeFidelity* fidelity = nullptr) const override {
        if (fidelity) *fidelity = psdtext::TextCompositeFidelity::Provisional;
        try {
            bool hasVisualTextEdit = false;
            if (overflow) overflow->assign(entries_.size(), std::nullopt);
            psdtext::Document previewDoc = *doc_;
            std::vector<size_t> changedText;
            for (size_t i = 0; i < entries_.size(); ++i) {
                if (viewport && viewport->canceled()) return std::nullopt;
                const auto& e = entries_[i];
                if (HasTextTranslation(e)) {
                    const auto capability = textContainerTransformCapability(i);
                    if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
                    previewDoc.setTextTranslation(i, e.translationX, e.translationY);
                    hasVisualTextEdit = true;
                }
                const bool visualChanged = HasTextRasterChange(e);
                if (viewport && visualChanged) changedText.push_back(i);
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
                if (e.textBoxChanged && e.editedTextBox) {
                    const auto& tb = *e.editedTextBox;
                    previewDoc.setTextBoxBounds(i, tb[0], tb[1], tb[2], tb[3]);
                }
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
            if (!hasVisualTextEdit) {
                if (fidelity) *fidelity = psdtext::TextCompositeFidelity::Native;
                return doc_->mergedCompositePreview(maxEdge, note);
            }
            if (viewport) {
                prepareViewport(*viewport, previewDoc, changedText);
                if (viewport->viewportOnly || viewport->canceled()) return std::nullopt;
            }
            return previewDoc.editedTextCompositePreview(maxEdge, note, fidelity,
                viewport ? viewport->canceled : std::function<bool()>{});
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
        auto requireSavePsdCapability = [](const psdtext::OperationCapability& capability, const char* action) {
            if (!capability.canCommitEdit || !capability.canSavePSD) {
                const std::string& reason = !capability.saveReason.empty()
                    ? capability.saveReason
                    : (!capability.commitReason.empty()
                        ? capability.commitReason
                        : std::string("unsupported PSD save operation"));
                throw std::runtime_error(std::string("Cannot save ") + action + ": " + reason);
            }
        };
        psdtext::Document working = *doc_;
        std::vector<size_t> changedTextIndices;
        for (size_t i = 0; i < entries_.size(); ++i) {
            const auto& e = entries_[i];
            if (!e.dirty) continue;

            if (e.nameChanged && e.editedName != e.originalName) {
                requireSavePsdCapability(operationCapability(e.stackIndex, psdtext::LayerOperation::Rename), "layer rename");
                working.setLayerName(i, WideToUtf8(e.editedName));
            }

            if (HasTextTranslation(e)) {
                const auto capability = textContainerTransformCapability(i);
                if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
                requireSavePsdCapability(operationCapability(e.stackIndex, psdtext::LayerOperation::MoveContainer), "text move");
                working.setTextTranslation(i, e.translationX, e.translationY);
            }
            const bool visualChanged = HasTextRasterChange(e);
            if (visualChanged) {
                const auto capability = TextVisualEditCapability(*this, i);
                if (!capability) throw std::runtime_error(WideToUtf8(capability.reason));
                requireSavePsdCapability(operationCapability(e.stackIndex, psdtext::LayerOperation::EditText), "text edit");
                changedTextIndices.push_back(i);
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
            if (e.textBoxChanged && e.editedTextBox) {
                const auto& tb = *e.editedTextBox;
                working.setTextBoxBounds(i, tb[0], tb[1], tb[2], tb[3]);
            }

            if (HasTextGeometryTransform(e)) {
                requireSavePsdCapability(
                    operationCapability(e.stackIndex, psdtext::LayerOperation::TextGeometryScale),
                    "text geometry transform");
                working.setTextTransform(i, e.scaleX, e.scaleY, e.rotationDegrees);
            }
            if (visualChanged) {
                auto renderSpec = working.renderSpec(i);
                double anchorShiftX = 0.0, anchorShiftY = 0.0;
                auto rasterized = RasterizePsdTextLayer(renderSpec, &anchorShiftX, &anchorShiftY);
                if (HasTextGeometryTransform(e)) {
                    working.setTextTransform(i, e.scaleX, e.scaleY, e.rotationDegrees, anchorShiftX, anchorShiftY);
                }
                working.setRasterizedText(i, std::move(rasterized));
            }
        }

        bool hasImageVisualEdit = false;
        for (const auto& image : image_entries_) {
            const bool containerChanged = ImageContainerChanged(image);
            const bool contentTransformChanged = ImageContentTransformChanged(image);
            if (image.sourceImage) {
                const auto op = image.emptyLayer
                    ? psdtext::LayerOperation::ImportContent : psdtext::LayerOperation::ReplaceSource;
                requireSavePsdCapability(operationCapability(image.stackIndex, op), "image replacement");
            }
            if (contentTransformChanged) {
                requireSavePsdCapability(
                    operationCapability(image.stackIndex, psdtext::LayerOperation::TransformContent),
                    "image content transform");
            }
            if (containerChanged) {
                requireSavePsdCapability(
                    operationCapability(image.stackIndex, psdtext::LayerOperation::MoveContainer),
                    "image container transform");
            }
            if (image.sourceImage || contentTransformChanged || containerChanged) {
                hasImageVisualEdit = true;
            }
        }
        const bool hasVisibilityChange = hasVisibilityEdit();
        std::optional<psdtext::RgbRaster> refreshedComposite;
        std::optional<psdtext::RgbRaster> prevalidatedTextComposite;
        bool compositeFromUnifiedRenderer = false;
        if (hasVisualTextEdit() || hasImageVisualEdit || hasVisibilityChange) {
            if (!supportsCompositeRefresh())
                throw std::runtime_error("PSD merged composite cannot be safely refreshed.");
            std::optional<psdtext::RgbRaster> unifiedComposite;
            std::string unifiedNote;
            {
                qiewer::psdedit::ViewportResources saveResources;
                ViewportPreparation saveViewport{
                    saveResources, [] { return false; }, [](const auto&) {}, {}, std::nullopt, true};
                prepareViewport(saveViewport, working, changedTextIndices);
                if (saveViewport.scene) {
                    unifiedComposite = qiewer::psdedit::RenderViewportSceneFullResolution(
                        saveViewport.scene, unifiedNote, false, true);
                }
            }
            if (unifiedComposite) {
                refreshedComposite = std::move(unifiedComposite);
                compositeFromUnifiedRenderer = true;
            } else if (hasVisibilityChange) {
                throw std::runtime_error("PSD merged composite cannot be refreshed for layer visibility changes: " + unifiedNote);
            } else {
                std::string note;
                // Use the same prepared text raster that will be serialized, before
                // replacing image layer pixels. Compose images against the immutable
                // original document, just as the exact preview worker does.
                psdtext::TextCompositeFidelity fidelity{};
                refreshedComposite = working.editedTextCompositePreview(0, note, &fidelity);
                if (!refreshedComposite || fidelity == psdtext::TextCompositeFidelity::Provisional)
                    throw std::runtime_error("PSD save composite: " + note);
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
        }

        std::unordered_set<std::wstring> embeddedSmartSourcesWritten;
        for (size_t i = 0; i < image_entries_.size(); ++i) {
            const auto& e = image_entries_[i];
            if (!e.dirty) continue;
            if (e.nameChanged && e.editedName != e.originalName) {
                requireSavePsdCapability(operationCapability(e.stackIndex, psdtext::LayerOperation::Rename), "layer rename");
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
            if (e.curvesAdjustment) {
                if (containerChanged && e.hasActivePixelMask) {
                    if (auto newMask = ComputeImageMaskBounds(e)) {
                        working.setLayerPixelMaskBounds(
                            e.stackIndex,
                            static_cast<int32_t>(std::lround(newMask->top)),
                            static_cast<int32_t>(std::lround(newMask->left)),
                            static_cast<int32_t>(std::lround(newMask->bottom)),
                            static_cast<int32_t>(std::lround(newMask->right)));
                    }
                }
                continue;
            }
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
                if (e.containerMode == ContainerMode::Removed) {
                    // In free-bounds mode, e.left/top/right/bottom already holds
                    // the placed image rectangle, so rasterize it 1:1 into tw x th.
                    transform.fit_mode = ImageFitMode::Stretch;
                    transform.scale = 1.0;
                    transform.offset_x = 0.0;
                    transform.offset_y = 0.0;
                }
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
                if (!e.hasAlpha && !e.emptyLayer && (e.protectionFlags & 1u) != 0) {
                    bool transparent = false;
                    for (size_t px = 3; px < pendingRaster.rgba.size(); px += 4) {
                        if (pendingRaster.rgba[px] != 255) { transparent = true; break; }
                    }
                    if (transparent) {
                        throw std::runtime_error("Image replacement exposes transparency but the target PSD layer has transparency locked (e.g. Background layer).");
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
                        const bool rewriteFreeBounds =
                            e.containerMode == ContainerMode::Removed &&
                            working.canRewriteSmartObjectBounds(i);
                        const uint32_t outSrcW = rewriteFreeBounds ? tw : e.smartObjectSourceWidth;
                        const uint32_t outSrcH = rewriteFreeBounds ? th : e.smartObjectSourceHeight;
                        ImageTransform sourceTransform = transform;
                        if (!rewriteFreeBounds && tw > 0 && th > 0) {
                            sourceTransform.offset_x =
                                e.offsetX * static_cast<double>(outSrcW) / tw;
                            sourceTransform.offset_y =
                                e.offsetY * static_cast<double>(outSrcH) / th;
                        }
                        auto sourceCanvas = TransformReplacementImage(
                            *e.sourceImage, outSrcW, outSrcH, sourceTransform);
                        auto pngBytes = EncodePngRgbaWic(sourceCanvas);

                        std::filesystem::path replacementPath(e.replacementPath);
                        std::wstring embeddedNameW = replacementPath.stem().wstring();
                        if (embeddedNameW.empty()) embeddedNameW = L"replacement";
                        embeddedNameW += L".png";
                        working.replaceEmbeddedSmartObject(
                            i, pngBytes, WideToUtf8(embeddedNameW), "PNG ",
                            outSrcW, outSrcH);
                        if (rewriteFreeBounds) {
                            working.setSmartObjectBoundsTransform(i, e.top, e.left, e.bottom, e.right);
                        }
                    }
                }

                // Keep the visible layer cache synchronized so applications that
                // trust cached pixels before re-rendering the Smart Object still
                // show the new content immediately.
                working.setImageRaster(i, pendingRaster);
                if (e.hasActivePixelMask && (containerChanged || contentTransformChanged)) {
                    if (auto newMask = ComputeImageMaskBounds(e)) {
                        working.setLayerPixelMaskBounds(
                            e.stackIndex,
                            static_cast<int32_t>(std::lround(newMask->top)),
                            static_cast<int32_t>(std::lround(newMask->left)),
                            static_cast<int32_t>(std::lround(newMask->bottom)),
                            static_cast<int32_t>(std::lround(newMask->right)));
                    }
                }
            }
        }

        for (const auto& [stackIndex, visible] : visibility_overrides_) {
            working.setLayerVisible(stackIndex, visible);
        }

        copyApplyTiming.reset();
        return working.saveAs(std::filesystem::path(path), EncodeJpegRgbWic, true,
            refreshedComposite ? &*refreshedComposite : nullptr,
            prevalidatedTextComposite ? &*prevalidatedTextComposite : nullptr,
            compositeFromUnifiedRenderer);
    }

    std::shared_ptr<ITextDocument> snapshot() const override {
        auto copy = std::make_shared<TextDocument>(*this);
        // Presentation-only source proxies stay on the live document. History
        // and worker snapshots must not retain old overlap regions indefinitely.
        for (auto& image : copy->image_entries_) {
            image.interactionSourcePreview.reset();
            image.cachedReplacementViewportPixels.reset();
        }
        return copy;
    }

    bool hasVisualTextEdit() const override {
        for (const auto& e : entries_) {
            if (HasVisualTextChange(e)) return true;
        }
        return false;
    }

    bool layerVisible(size_t stackIndex) const override {
        if (const auto it = visibility_overrides_.find(stackIndex); it != visibility_overrides_.end()) {
            return it->second;
        }
        if (stackIndex >= doc_->layerRecordCount()) return false;
        return doc_->layerRecordInfo(stackIndex).visible;
    }

    void setLayerVisible(size_t stackIndex, bool visible) override {
        if (stackIndex >= doc_->layerRecordCount()) return;
        const auto original = doc_->layerRecordInfo(stackIndex);
        if (original.visible == visible) visibility_overrides_.erase(stackIndex);
        else visibility_overrides_[stackIndex] = visible;
        if (original.text_index && *original.text_index < entries_.size()) {
            entries_[*original.text_index].visible = visible;
        }
        if (original.image_index && *original.image_index < image_entries_.size()) {
            image_entries_[*original.image_index].visible = visible;
        }
    }

    bool hasVisibilityEdit() const override { return !visibility_overrides_.empty(); }

    const std::unordered_map<size_t, bool>& visibilityOverrides() const override {
        return visibility_overrides_;
    }

    bool canRewriteSmartObjectBounds(size_t i, std::string* reason = nullptr) const override {
        return doc_ ? doc_->canRewriteSmartObjectBounds(i, reason) : false;
    }

    LayerCapability imageSourceReplacementCapability(size_t i) const override {
        if (i >= image_entries_.size()) return {false, L"图层索引无效"};
        const auto& image = image_entries_[i];
        const auto op = image.emptyLayer && !image.sourceImage
            ? psdtext::LayerOperation::ImportContent : psdtext::LayerOperation::ReplaceSource;
        return CommitCapability(operationCapability(image.stackIndex, op));
    }

    LayerCapability imageContainerTransformCapability(size_t i) const override {
        if (i >= image_entries_.size()) return {false, L"图层索引无效"};
        return CommitCapability(operationCapability(image_entries_[i].stackIndex, psdtext::LayerOperation::MoveContainer));
    }

    LayerCapability imageContentTransformCapability(size_t i) const override {
        if (i >= image_entries_.size()) return {false, L"图层索引无效"};
        return CommitCapability(operationCapability(image_entries_[i].stackIndex, psdtext::LayerOperation::TransformContent));
    }

    LayerCapability textContainerTransformCapability(size_t i) const override {
        if (i >= entries_.size()) return {false, L"图层索引无效"};
        return CommitCapability(operationCapability(entries_[i].stackIndex, psdtext::LayerOperation::MoveContainer));
    }

private:
    std::shared_ptr<const psdtext::Document> doc_;
    std::vector<LayerInfo> entries_;
    std::vector<ImageLayerUiInfo> image_entries_;
    std::unordered_map<size_t, bool> visibility_overrides_;
};

enum class PreviewOperationKind : uint8_t {
    None,
    Text,
    ImageReplacement,
    ImageContentTransform,
    ImageContainerTransform,
    Visibility,
    Mixed,
    Unsupported,
};

struct PreviewOperation {
    PreviewOperationKind kind = PreviewOperationKind::None;
    bool hasTextEdit = false;
    bool hasImageReplacement = false;
    bool hasImageContentTransform = false;
    bool hasImageContainerTransform = false;
    bool hasVisibilityEdit = false;
    bool supported = true;
    std::wstring unsupportedReason;

    bool hasImageEdits() const noexcept {
        return hasImageReplacement || hasImageContentTransform || hasImageContainerTransform;
    }
    bool hasVisualEdits() const noexcept { return hasTextEdit || hasImageEdits() || hasVisibilityEdit; }
};

PreviewOperation DescribePreviewOperation(const ITextDocument& doc) {
    PreviewOperation operation;
    operation.hasTextEdit = doc.hasVisualTextEdit();
    operation.hasVisibilityEdit = doc.hasVisibilityEdit();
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
    } else if (operation.hasVisibilityEdit && (operation.hasTextEdit || operation.hasImageEdits())) {
        operation.kind = PreviewOperationKind::Mixed;
    } else if (operation.hasVisibilityEdit) {
        operation.kind = PreviewOperationKind::Visibility;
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
    if (textIndex >= doc.layerCount() || doc.hasVisibilityEdit()) return false;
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
    return doc.operationTargets(baseStackIndex, psdtext::LayerOperation::MoveLinked).size() > 1;
}

LinkedLayerTargets CollectAttachedChildrenForBase(const ITextDocument& doc, size_t baseStackIndex) {
    LinkedLayerTargets linked;
    for (const size_t index : doc.operationTargets(baseStackIndex, psdtext::LayerOperation::MoveLinked)) {
        if (index == baseStackIndex) continue;
        const auto raw = doc.rawLayerInfo(index);
        if (raw.image_index && doc.imageContainerTransformCapability(*raw.image_index))
            linked.imageIndices.push_back(*raw.image_index);
        else if (raw.text_index && doc.textContainerTransformCapability(*raw.text_index))
            linked.textIndices.push_back(*raw.text_index);
    }
    return linked;
}

bool AttachedChildrenCanTransform(
    const ITextDocument& doc, size_t baseStackIndex, std::wstring* reason = nullptr) {
    if (!HasDeclaredAttachedChildren(doc, baseStackIndex)) return true;
    const auto cap = CommitCapability(doc.operationCapability(baseStackIndex, psdtext::LayerOperation::MoveLinked));
    if (!cap && reason) *reason = cap.reason;
    return cap.supported;
}

std::optional<size_t> FindClippingBaseStackIndex(const ITextDocument& doc, size_t stackIndex) {
    return doc.rawLayerInfo(stackIndex).clipping_base_index;
}

std::wstring FindClippingBaseName(const ITextDocument& doc, size_t stackIndex) {
    const auto base = FindClippingBaseStackIndex(doc, stackIndex);
    return base ? Utf8ToWide(doc.rawLayerInfo(*base).name_utf8) : std::wstring{};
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
    if (!g_doc) return descendants;
    const auto targets = g_doc->operationTargets(group.stackIndex, psdtext::LayerOperation::MoveGroup);
    for (const auto& ref : g_allUnifiedLayers) {
        if (!ref.group && std::find(targets.begin(), targets.end(), ref.stackIndex) != targets.end())
            descendants.push_back(ref);
    }
    return descendants;
}

bool GroupMoveCapability(const UnifiedLayerRef& group, std::wstring* reason) {
    if (!g_doc || !group.group) return false;
    const auto cap = CommitCapability(g_doc->operationCapability(group.stackIndex, psdtext::LayerOperation::MoveGroup));
    if (!cap && reason) *reason = cap.reason;
    return cap.supported;
}

bool GroupScaleCapability(const UnifiedLayerRef& group, std::wstring* reason) {
    if (!GroupMoveCapability(group, reason)) return false;
    const auto descendants = CollectGroupDescendantLayers(group);
    if (descendants.empty()) {
        if (reason) *reason = L"图层组内没有可缩放的子图层。";
        return false;
    }
    for (const auto& child : descendants) {
        if (child.kind == UnifiedLayerKind::Text) {
            if (!PsdTextGeometryScaleEnabled(*g_doc, child.sourceIndex)) {
                if (reason) *reason = L"组内包含受限文字图层，当前仅支持整体移动。";
                return false;
            }
            continue;
        }
        if (child.kind == UnifiedLayerKind::Image) {
            const auto& ii = g_doc->imageInfo(child.sourceIndex);
            if (!ii.curvesAdjustment && !g_doc->imageContainerTransformCapability(child.sourceIndex)) {
                if (reason) *reason = L"组内子图层无法安全缩放。";
                return false;
            }
        }
    }
    return true;
}

std::optional<LayerContainerState> g_groupInteractionBaselineBounds;
enum class PsdResizeHandle : uint8_t {
    None = 0,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
};
PsdResizeHandle g_previewResizeHandle = PsdResizeHandle::None;
LayerContainerState g_previewResizeBaseContainer{};

std::optional<LayerContainerState> ComputeGroupBounds(const ITextDocument& doc, const UnifiedLayerRef& group) {
    if (!group.group) return std::nullopt;
    const auto targets = doc.operationTargets(group.stackIndex, psdtext::LayerOperation::MoveGroup);
    bool valid = false;
    double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
    const auto expand = [&](double l, double t, double r, double b) {
        if (!(r > l && b > t)) return;
        if (!valid) { minX = l; minY = t; maxX = r; maxY = b; valid = true; }
        else { minX = std::min(minX, l); minY = std::min(minY, t); maxX = std::max(maxX, r); maxY = std::max(maxY, b); }
    };
    for (const size_t stackIdx : targets) {
        if (stackIdx == group.stackIndex || stackIdx >= doc.rawLayerCount()) continue;
        const auto raw = doc.rawLayerInfo(stackIdx);
        if (raw.kind == psdtext::LayerKind::Group) continue;
        if (raw.image_index && *raw.image_index < doc.imageLayerCount()) {
            const auto& ii = doc.imageInfo(*raw.image_index);
            if (!ii.visible) continue;
            expand(ii.currentContainer.x, ii.currentContainer.y,
                ii.currentContainer.x + ii.currentContainer.width,
                ii.currentContainer.y + ii.currentContainer.height);
        } else if (raw.text_index && *raw.text_index < doc.layerCount()) {
            const auto& li = doc.info(*raw.text_index);
            if (!li.visible || !li.originalBounds) continue;
            const auto& b = *li.originalBounds;
            expand(b[1] + li.translationX, b[0] + li.translationY,
                b[3] + li.translationX, b[2] + li.translationY);
        }
    }
    if (!valid) return std::nullopt;
    return LayerContainerState{minX, minY, maxX - minX, maxY - minY, 0.0};
}

void ShiftGroupDescendantsFromBaseline(const UnifiedLayerRef& group, const ITextDocument& baseline,
    double totalDx, double totalDy) {
    if (!g_doc) return;
    for (const auto& child : CollectGroupDescendantLayers(group)) {
        if (child.kind == UnifiedLayerKind::Text &&
            child.sourceIndex < g_doc->layerCount() && child.sourceIndex < baseline.layerCount()) {
            const auto& base = baseline.info(child.sourceIndex);
            auto& li = g_doc->info(child.sourceIndex);
            li.translationX = std::clamp<int32_t>(
                static_cast<int32_t>(std::lround(base.translationX + totalDx)), -1000000, 1000000);
            li.translationY = std::clamp<int32_t>(
                static_cast<int32_t>(std::lround(base.translationY + totalDy)), -1000000, 1000000);
            li.dirty = li.nameChanged || HasVisualTextChange(li);
        } else if (child.kind == UnifiedLayerKind::Image &&
                   child.sourceIndex < g_doc->imageLayerCount() && child.sourceIndex < baseline.imageLayerCount()) {
            const auto& base = baseline.imageInfo(child.sourceIndex);
            auto& ii = g_doc->imageInfo(child.sourceIndex);
            ii.currentContainer = base.currentContainer;
            ii.currentContainer.x = base.currentContainer.x + totalDx;
            ii.currentContainer.y = base.currentContainer.y + totalDy;
            SyncImageBoundsFromContainer(ii);
            if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
            ii.pendingRaster.reset();
            ii.dirty = true;
        }
    }
}

void ScaleGroupDescendantsFromBaseline(const UnifiedLayerRef& group, const ITextDocument& baseline,
    const LayerContainerState& oldBounds, const LayerContainerState& newBounds) {
    if (!g_doc || oldBounds.width <= 0.0 || oldBounds.height <= 0.0) return;
    const double sx = std::max(0.05, newBounds.width / oldBounds.width);
    const double sy = std::max(0.05, newBounds.height / oldBounds.height);
    for (const auto& child : CollectGroupDescendantLayers(group)) {
        if (child.kind == UnifiedLayerKind::Text &&
            child.sourceIndex < g_doc->layerCount() && child.sourceIndex < baseline.layerCount()) {
            const auto& base = baseline.info(child.sourceIndex);
            auto& li = g_doc->info(child.sourceIndex);
            if (!base.originalBounds) continue;
            const auto& ob = *base.originalBounds;
            const double baseCx = (static_cast<double>(ob[1] + ob[3]) * 0.5) + base.translationX;
            const double baseCy = (static_cast<double>(ob[0] + ob[2]) * 0.5) + base.translationY;
            const double newCx = newBounds.x + (baseCx - oldBounds.x) * sx;
            const double newCy = newBounds.y + (baseCy - oldBounds.y) * sy;
            const double origCx = static_cast<double>(ob[1] + ob[3]) * 0.5;
            const double origCy = static_cast<double>(ob[0] + ob[2]) * 0.5;
            li.scaleX = std::clamp(base.scaleX * sx, 0.05, 20.0);
            li.scaleY = std::clamp(base.scaleY * sy, 0.05, 20.0);
            li.translationX = std::clamp<int32_t>(static_cast<int32_t>(std::lround(newCx - origCx)), -1000000, 1000000);
            li.translationY = std::clamp<int32_t>(static_cast<int32_t>(std::lround(newCy - origCy)), -1000000, 1000000);
            li.dirty = li.nameChanged || HasVisualTextChange(li);
        } else if (child.kind == UnifiedLayerKind::Image &&
            child.sourceIndex < g_doc->imageLayerCount() && child.sourceIndex < baseline.imageLayerCount()) {
            const auto& base = baseline.imageInfo(child.sourceIndex);
            auto& ii = g_doc->imageInfo(child.sourceIndex);
            ii.currentContainer = base.currentContainer;
            ii.currentContainer.x = newBounds.x + (base.currentContainer.x - oldBounds.x) * sx;
            ii.currentContainer.y = newBounds.y + (base.currentContainer.y - oldBounds.y) * sy;
            ii.currentContainer.width = std::max(1.0, base.currentContainer.width * sx);
            ii.currentContainer.height = std::max(1.0, base.currentContainer.height * sy);
            SyncImageBoundsFromContainer(ii);
            if (ii.containerMode != ContainerMode::Removed) ii.containerMode = ContainerMode::Adjusted;
            ii.pendingRaster.reset();
            ii.dirty = true;
        }
    }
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
        g_psdDocumentViewportReady && !g_previewDeviceRecovering;
}

bool PsdPreviewPending() noexcept {
    return g_psdReadiness == PsdWorkspaceReadiness::PreviewPending;
}

// Read-only operation-level projection for Inspector/row action presentation
// and the Part 2 handoff. The existing per-operation capability methods and
// save gates remain the authority; this structure never grants an edit.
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
    bool anyVisualOp = false;
    bool visualCanSave = false;
    bool renameCanSave = false;
    std::wstring visualSaveReason;
    const auto include = [&](psdtext::LayerOperation operation) {
        const auto cap = doc.operationCapability(ref.stackIndex, operation);
        out.canCommitEdit |= ready && cap.canCommitEdit;
        out.canExportFlattened |= ready && cap.canExportFlattened;
        if (operation == psdtext::LayerOperation::Rename) {
            renameCanSave |= ready && cap.canSavePSD;
        } else {
            anyVisualOp = true;
            if (cap.canCommitEdit) {
                visualCanSave |= ready && cap.canSavePSD;
                if (ready && !cap.canSavePSD && visualSaveReason.empty() && !cap.saveReason.empty()) {
                    visualSaveReason = Utf8ToWide(cap.saveReason);
                }
            }
        }
        if (out.reason.empty()) out.reason = Utf8ToWide(cap.commitReason);
    };
    using Operation = psdtext::LayerOperation;
    if (ref.kind == UnifiedLayerKind::Text) {
        include(Operation::Rename);
        include(Operation::EditText);
        include(Operation::MoveContainer);
    } else if (ref.kind == UnifiedLayerKind::Image) {
        include(Operation::Rename);
        include(Operation::ImportContent);
        include(Operation::ReplaceSource);
        include(Operation::MoveContainer);
        include(Operation::TransformContent);
    } else if (ref.group) {
        include(Operation::MoveGroup);
    }
    out.canSavePSD = anyVisualOp ? visualCanSave : renameCanSave;
    if (!out.canSavePSD && out.reason.empty() && !visualSaveReason.empty()) {
        out.reason = visualSaveReason;
    }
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

struct BatchImageDecode {
    size_t key = 0;
    std::wstring path;
    std::shared_ptr<DecodedReplacementImage> image;
    std::shared_ptr<LayerThumbBitmap> thumbnail;
    std::wstring error;
};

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
    bool viewportOnly = false;
    uint64_t viewportRequest = 0;
    std::optional<psdtext::LayerRasterRequest> viewportSampling;
    std::wstring path;
    qiewer::psdedit::CompositePreviewDecoder compositeDecoder;
    bool isBatchTrial = false;
    uint64_t batchDraftSequence = 0;
    std::vector<BatchImageDecode> batchImageDecodes;
};

struct PreviewAsyncFailure {
    uint64_t generation = 0;
    std::uint64_t sessionGeneration = 0;
    std::uint64_t documentGeneration = 0;
    std::uint64_t requestGeneration = 0;
    std::uint64_t revision = 0;
    int layer = -1;
    std::wstring reason;
    bool isBatchTrial = false;
    uint64_t batchDraftSequence = 0;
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
    psdtext::TextCompositeFidelity textFidelity = psdtext::TextCompositeFidelity::Native;
    uint64_t viewportRequest = 0;
    std::optional<psdtext::LayerRasterRequest> viewportSampling;
    psdtext::RgbRaster exactPreview;
    std::vector<uint8_t> exactBgra;
    std::wstring exactNote;
    TextOverflowWarnings overflowWarnings;
    std::shared_ptr<const qiewer::psdedit::ViewportScene> viewportScene;
    // When the interactive editor started from a bounded preview, the exact
    // worker hydrates the native merged composite off the UI thread and hands
    // it back for reuse by later edits.
    std::shared_ptr<const psdtext::RgbRaster> nativeBase;
    bool isBatchTrial = false;
    uint64_t batchDraftSequence = 0;
    std::vector<BatchImageDecode> batchImageDecodes;
};

std::atomic<uint64_t> g_previewGeneration{1};
// Spatial refinement can be superseded without retiring an exact edit result.
std::atomic<uint64_t> g_previewViewportRequest{0};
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
bool g_previewRetireViewportResources = false;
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
    failure.isBatchTrial = job.isBatchTrial;
    failure.batchDraftSequence = job.batchDraftSequence;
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
void QueueViewportRefinement();
D2D1_RECT_F PreviewRectF(const RECT& rc);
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

#include "psd_quick_edit_window.layers.inc"

#include "psd_quick_edit_window.preview.inc"

#include "psd_quick_edit_window.canvas.inc"

#include "psd_quick_edit_window.io.inc"

#include "psd_quick_edit_window.controls.inc"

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
    g_historyHeight=qiewer::editorshell::kHistoryHeight;g_historyScroll=0;g_historyCollapsed=true;g_historyDividerDragging=false;
    g_psdDocumentViewportReady = false;
    g_previewDeviceRecovering = false;
    g_previewDeviceRecoveryAttempts = 0;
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
IDropTarget* AcquireControlledBatchDropTarget(HWND workspace) noexcept {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace) ||
        GetWindowThreadProcessId(workspace, nullptr) != GetCurrentThreadId() ||
        !PsdControlledGuiValidationMode() || !g_batchDropTarget) return nullptr;
    g_batchDropTarget->AddRef();
    return g_batchDropTarget;
}

bool ReadControlledBatchDropHover(HWND workspace, std::size_t& key) noexcept {
    if (!workspace || workspace != g_hwnd || !IsWindow(workspace) ||
        GetWindowThreadProcessId(workspace, nullptr) != GetCurrentThreadId() ||
        !PsdControlledGuiValidationMode() || !g_batchSession.dropHoverKey) return false;
    key = *g_batchSession.dropHoverKey;
    return true;
}

bool ReadControlledCanvasMeasurement(HWND workspace, ControlledCanvasMeasurement& out) noexcept {
    if (!IsWorkspace(workspace) || !g_imagePreview || !PsdControlledGuiValidationMode()) return false;
    out = {g_canvasRect, ImagePreviewDrawRect(g_imagePreview), g_controlledGpuDragPaints,
        g_previewD2dContext.Get() != nullptr, static_cast<bool>(g_originalViewportScene),
        g_controlledGpuViewportGeneration, g_previewGeneration.load(std::memory_order_relaxed),
        g_controlledEndDrawStart.QuadPart, g_controlledEndDrawComplete.QuadPart};
    out.gpuScalePaints = g_controlledGpuScalePaints;
    out.viewportUploads = g_viewportCompositor.UploadCount();
    return true;
}

void SetControlledWorkspaceDpiOverride(UINT dpi) noexcept {
    g_controlledDpiOverride.store(PsdControlledGuiValidationMode() ? dpi : 0u, std::memory_order_release);
}

LRESULT RunControlledDeviceRecovery(HWND workspace) {
    if (!PsdControlledGuiValidationMode() || workspace != g_hwnd || !IsWindow(workspace) ||
        !g_doc || !PsdCanMutate() || !SessionDirty() || g_undoHistory.empty() || g_textEditPending ||
        !g_saveButton || !g_saveOriginalButton)
        return -1;
    if (g_previewAsyncPending || g_previewDragging ||
        g_exactPreviewGeneration != g_previewGeneration.load(std::memory_order_relaxed))
        return -2;
    wchar_t root[32768]{};
    const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
        L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root, static_cast<DWORD>(std::size(root)));
    if (!length || length >= std::size(root) || g_openPath.empty()) return -1;
    try {
        if (_wcsicmp(std::filesystem::path(g_openPath).parent_path().lexically_normal().c_str(),
                std::filesystem::path(root).lexically_normal().c_str()) != 0) return -1;
        const auto snapshot = SnapshotPsdDocument();
        if (!snapshot) return -1;
        const auto* document = g_doc.get();
        const auto session = g_sessionGeneration, documentGeneration = g_documentGeneration;
        const auto revision = g_currentRevision, saved = g_savedRevision;
        const auto undo = g_undoHistory, redo = g_redoHistory;
        const auto canvas = ImagePreviewDrawRect(g_imagePreview);
        const auto sameState = [&] {
            if (g_doc.get() != document || g_sessionGeneration != session ||
                g_documentGeneration != documentGeneration || g_currentRevision != revision ||
                g_savedRevision != saved || !SessionDirty() ||
                !PsdDocumentEditableStateEqual(*snapshot, *g_doc) ||
                g_undoHistory.size() != undo.size() || g_redoHistory.size() != redo.size()) return false;
            for (size_t i = 0; i < undo.size(); ++i)
                if (g_undoHistory[i].document != undo[i].document ||
                    g_undoHistory[i].revision != undo[i].revision) return false;
            for (size_t i = 0; i < redo.size(); ++i)
                if (g_redoHistory[i].document != redo[i].document ||
                    g_redoHistory[i].revision != redo[i].revision) return false;
            const auto current = ImagePreviewDrawRect(g_imagePreview);
            return EqualRect(&canvas, &current) != FALSE;
        };
        for (HRESULT injected : {D2DERR_RECREATE_TARGET, DXGI_ERROR_DEVICE_REMOVED, DXGI_ERROR_DEVICE_RESET}) {
            if (!PaintImagePreviewCanvasD2D(g_imagePreview) || !g_previewD2dTarget) return 1;
            const auto hits = g_controlledDeviceLossHits;
            g_controlledDeviceLossResult = injected;
            const bool presented = PaintImagePreviewCanvasD2D(g_imagePreview);
            if (presented || g_controlledDeviceLossHits != hits + 1 || !g_previewDeviceRecovering ||
                g_previewD2dTarget || PsdCanMutate() || !sameState() ||
                IsWindowEnabled(g_saveButton) || IsWindowEnabled(g_saveOriginalButton)) return 2;
            // Both native write entry points must return before any dialog or write.
            SaveDocument();
            SaveOriginalDocument();
            if (!sameState()) return 3;
            if (!PaintImagePreviewCanvasD2D(g_imagePreview) || !g_previewD2dTarget ||
                g_previewDeviceRecovering || !PsdCanMutate() || !sameState()) return 4;
        }
        return 0;
    } catch (...) {
        g_controlledDeviceLossResult = S_OK;
        return -1;
    }
}

LRESULT RunControlledTextOutput(HWND workspace) {
    if (!PsdControlledGuiValidationMode() || workspace != g_hwnd || !IsWindow(workspace) ||
        !g_doc || !PsdCanMutate() || !SessionDirty() || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount() || g_controlledSaveSequenceActive)
        return -1;
    const auto generation = g_previewGeneration.load(std::memory_order_relaxed);
    if (g_previewAsyncPending || g_exactPreviewGeneration != generation ||
        g_controlledGpuViewportGeneration != generation) return -2;
    try {
        std::wstring root, renderPath, copyPath;
        if (!ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root) ||
            !ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_RENDER_EXPORT_PATH", renderPath) ||
            !ReadPsdControlledEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_SAVE_AS_PATH", copyPath) ||
            !PsdControlledPathInRoot(g_openPath, root) || !PsdControlledPathInRoot(renderPath, root) ||
            !PsdControlledPathInRoot(copyPath, root) ||
            GetFileAttributesW(renderPath.c_str()) != INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW(copyPath.c_str()) != INVALID_FILE_ATTRIBUTES) return -1;

        const auto version = g_openVersion;
        const auto selected = static_cast<size_t>(g_selectedLayer);
        const auto expectedText = WideToUtf8(g_doc->info(selected).editedText);
        if (expectedText == WideToUtf8(g_doc->info(selected).originalText) ||
            !PsdSourceStillAtVersion(g_openPath, version)) return -1;
        std::string note;
        const auto native = NativeImagePreviewBase(note);
        const bool provisional = !native && note.starts_with("provisional text preview");
        if (!native && !provisional) return -1;
        if (provisional && g_imageStackApproxNote.find(L"文字合成未通过像素校验") == std::wstring::npos)
            return -1;

        g_controlledSaveSequenceActive = true;
        struct ResetControlledSave {
            ~ResetControlledSave() { g_controlledSaveSequenceActive = false; }
        } restore;
        ExportImageModulePreview();
        SaveDocument();
        if (!PsdSourceStillAtVersion(g_openPath, version)) return -1;
        if (provisional) {
            return !std::filesystem::exists(renderPath) && !std::filesystem::exists(copyPath) ? 0 : -1;
        }

        const auto reopened = psdtext::Document::load(copyPath);
        const auto merged = reopened.mergedCompositePreview(0, note);
        const auto png = LoadReplacementImageWic(renderPath);
        if (selected >= reopened.textLayerCount() || reopened.textLayer(selected).text_utf8 != expectedText ||
            !merged || merged->width != native->width || merged->height != native->height ||
            png.width != native->width || png.height != native->height ||
            png.rgba.size() != (merged->rgb.size() / 3u) * 4u) return -1;
        // Both Save Copy and PNG Export render through S3/S5-1 ViewportCompositor.
        // Save Copy flattens onto opaque white while PNG retains alpha, so compare
        // the white-flattened PNG against the reopened PSD merged composite.
        for (size_t i = 0; i < png.rgba.size() / 4u; ++i) {
            const unsigned a = png.rgba[i * 4u + 3u];
            for (unsigned c = 0; c < 3u; ++c) {
                const int flat = static_cast<int>((png.rgba[i * 4u + c] * a + 255u * (255u - a) + 127u) / 255u);
                const int diff = std::abs(flat - static_cast<int>(merged->rgb[i * 3u + c]));
                if (diff > 2) return -1;
            }
        }
        return 1;
    } catch (...) {
        return -1;
    }
}

#line 13668  // Preserve __LINE__ in controlled GUI failure diagnostics.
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
