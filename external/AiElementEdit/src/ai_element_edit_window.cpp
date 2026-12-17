#include "ai_element_edit.h"

#include "ai_element_model.h"
#include "ai_element_worker.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <objbase.h>
#include <d2d1_1.h>
#include <wrl/client.h>

#include "../../../src/editor_shell_theme.h"
#include "../../../src/file_identity.h"
#include "../../../src/performance_metrics.h"
#include "../../../src/ui/popup_toggle_guard.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <iterator>
#include <iomanip>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace qiewer::aiedit {
namespace {

constexpr wchar_t kClassName[] = L"QiewerAiElementEditWorkspace";
HWND g_workspaceHwnd = nullptr;
constexpr int kIdTree = 1101;
constexpr int kIdClose = 1102;
constexpr int kIdExport = 1103;
constexpr int kIdPhotoshop = 1104;
constexpr int kIdUndo = 1105;
constexpr int kIdRedo = 1106;
constexpr int kIdPrevPage = 1107;
constexpr int kIdNextPage = 1108;
constexpr int kIdScale = 1109;
constexpr int kIdExposure = 1110;
constexpr int kIdContrast = 1111;
constexpr int kIdSaturation = 1112;
constexpr int kIdHue = 1113;
constexpr int kIdOpacity = 1114;
constexpr int kIdReset = 1115;
constexpr int kIdStatus = 1116;
constexpr int kIdPage = 1117;
constexpr int kIdAdjustmentTitle = 1118;
constexpr int kIdSelectTool = 1119;
constexpr int kIdElementsTitle = 1121;
constexpr int kIdColorTool = 1122;
constexpr int kIdClusterTool = 1123;
constexpr int kIdTransformTool = 1124;
constexpr int kIdSearch = 1125;
constexpr int kIdColorFormat = 1126;
constexpr int kIdColorValue = 1127;
constexpr int kIdColorSwatch = 1128;
constexpr int kIdClusterRange = 1129;
constexpr int kIdClusterLabel = 1130;
constexpr int kIdFitView = 1131;
constexpr int kIdZoom100 = 1132;
constexpr int kIdSelectionCount = 1133;
constexpr int kIdExportGroupChildren = 1134;
constexpr int kIdFitArtwork = 1135;
constexpr int kIdPropertyScroll = 1136;
constexpr int kIdMoreCommands = 1137;
constexpr UINT_PTR kTimerEntryAnimation = 2105;
constexpr UINT_PTR kTimerExitAnimation = 2106;
constexpr UINT_PTR kOwnerDrawButtonHoverSubclassId = 2;
constexpr UINT_PTR kTimerHiResPreview = 2101;
constexpr UINT_PTR kTimerColorApply = 2102;
constexpr UINT_PTR kTimerTreeFilter = 2103;
constexpr UINT_PTR kTimerLogoLoading = 2104;
constexpr UINT_PTR kTimerExportCompletion = 2107;
constexpr UINT kExportCompletionTimerMs = 100;
constexpr UINT_PTR kColorInputSubclassId = 3;

// Keep Win32 RECT/LONG arithmetic out of STL template deduction. MSVC treats
// RECT members as LONG while most UI dimensions are int; mixing them in
// std::min/std::max can make the template type ambiguous. Convert once here
// and use plain integer helpers below.
constexpr int PositiveInt(int value, int floorValue = 1) noexcept {
    return value < floorValue ? floorValue : value;
}
int RectWidthInt(const RECT& rect) noexcept {
    return static_cast<int>(rect.right - rect.left);
}
int RectHeightInt(const RECT& rect) noexcept {
    return static_cast<int>(rect.bottom - rect.top);
}

std::size_t AiSnapshotElementCount(const AiDocumentSnapshot& snapshot) noexcept {
    std::size_t count = 0;
    for (const auto& page : snapshot.pages) count += page.elements.size();
    return count;
}

std::wstring AiMetricContext(std::uint64_t sessionGeneration, const wchar_t* phase,
    std::uint64_t renderGeneration = 0, std::uint32_t pageIndex = 0,
    std::size_t pages = 0, std::uint32_t width = 0, std::uint32_t height = 0,
    std::size_t elements = 0, std::uint32_t dpi = 0,
    std::uint32_t viewX = 0, std::uint32_t viewY = 0,
    std::uint32_t viewWidth = 0, std::uint32_t viewHeight = 0) noexcept {
    if (!fasticc::PerformanceMetrics::Global().EventSinkEnabled()) return {};
    try {
        std::wstring context = L"session=";
        context += std::to_wstring(sessionGeneration);
        context += L" phase=";
        context += phase;
        context += L" render=";
        context += std::to_wstring(renderGeneration);
        context += L" page=";
        context += std::to_wstring(pageIndex);
        context += L" pages=";
        context += std::to_wstring(pages);
        context += L" width=";
        context += std::to_wstring(width);
        context += L" height=";
        context += std::to_wstring(height);
        context += L" elements=";
        context += std::to_wstring(elements);
        context += L" dpi=";
        context += std::to_wstring(dpi);
        context += L" view_x=";
        context += std::to_wstring(viewX);
        context += L" view_y=";
        context += std::to_wstring(viewY);
        context += L" view_width=";
        context += std::to_wstring(viewWidth);
        context += L" view_height=";
        context += std::to_wstring(viewHeight);
        return context;
    } catch (...) {
        return {};
    }
}

std::wstring AiMetricContextAppend(std::wstring_view input, std::uint64_t currentSession,
    std::uint32_t currentPage = 0, bool includePage = false,
    std::uint64_t currentRender = 0, bool includeRender = false,
    std::uint64_t resultTransaction = 0, std::uint64_t pendingTransaction = 0,
    bool includeTransform = false) noexcept {
    if (!fasticc::PerformanceMetrics::Global().EventSinkEnabled()) return {};
    try {
        std::wstring context(input);
        context += L" current_session=";
        context += std::to_wstring(currentSession);
        if (includePage) {
            context += L" current_page=";
            context += std::to_wstring(currentPage);
        }
        if (includeRender) {
            context += L" current_render=";
            context += std::to_wstring(currentRender);
        }
        if (includeTransform) {
            context += L" result_transaction=";
            context += std::to_wstring(resultTransaction);
            context += L" pending_transaction=";
            context += std::to_wstring(pendingTransaction);
        }
        return context;
    } catch (...) {
        return {};
    }
}

enum class ToolMode {
    SelectMove,
    SingleColor,
    ColorCluster,
    Transform,
};

struct ColorHistoryChange {
    std::uint64_t id = 0;
    AiColorRgba8 before{};
    AiColorRgba8 after{};
};

struct TransformBoundsChange {
    std::uint64_t id = 0;
    AiRectF before{};
    AiRectF after{};
};

struct AffineTransform {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;
};

enum class TransformDragKind : std::uint8_t {
    None = 0,
    Move,
    ScaleTopLeft,
    ScaleTopRight,
    ScaleBottomLeft,
    ScaleBottomRight,
};

struct HistoryEntry {
    enum class Kind { Visibility, Adjustment, FillColorBatch, Transform } kind = Kind::Visibility;
    std::uint32_t pageIndex = 0;
    std::uint64_t id = 0;
    bool beforeVisible = true;
    bool afterVisible = true;
    AiElementAdjustment beforeAdjustment{};
    AiElementAdjustment afterAdjustment{};
    std::vector<ColorHistoryChange> colorChanges;
    std::vector<std::uint64_t> transformRootIds;
    std::vector<TransformBoundsChange> transformBoundsChanges;
    AffineTransform transform{};
};

struct PendingTransformTransaction {
    std::uint64_t transactionGeneration = 0;
    std::uint32_t pageIndex = 0;
    std::vector<std::uint64_t> roots;
    std::vector<TransformBoundsChange> changes;
    AffineTransform transform{};
    bool isHistoryStep = false;
};

struct HitGrid {
    static constexpr int kColumns = 48;
    static constexpr int kRows = 48;
    AiRectF coordinateBounds{};
    std::vector<std::vector<std::size_t>> cells;
    std::vector<std::size_t> broadElements;

    HitGrid() : cells(static_cast<std::size_t>(kColumns*kRows)) {}
};

struct WorkspaceState {
    HWND hwnd = nullptr;
    HWND parent = nullptr;
    HINSTANCE instance = nullptr;
    std::wstring path;
    fasticc::FileIdentityRecord sourceIdentity{};
    std::uint64_t generation = 0;
    bool forceClose = false;
    bool closeAnimate = true;
    bool closing = false;
    bool exitAnimationActive = false;
    RECT exitAnimationStartRect{};
    ULONGLONG exitAnimationStartedAt = 0u;
    bool windowOwnsState = false;
    bool opened = false;
    ULONGLONG loadingStartedAt = 0u;
    ULONGLONG loadingVectorOpenedAt = 0u;
    bool indexingElements = true;
    bool busy = false;
    bool exportCompletionTimerArmed = false;
    bool syncingControls = false;
    bool syncingTreeSelection = false;
    bool treeFilterActive = false;
    bool supportsIsolation = false;
    bool supportsFillColorEditing = false;
    bool supportsTransform = false;
    std::wstring canvasError;
    std::shared_ptr<std::atomic_bool> openWatchdogExpired =
        std::make_shared<std::atomic_bool>(false);
    ToolMode toolMode = ToolMode::SelectMove;
    std::uint32_t pageIndex = 0;
    std::uint64_t previewGeneration = 0;
    RECT canvasRect{};
    RECT hostImageRect{};
    bool hostImageRectValid = false;
    RECT topPanelRect{};
    RECT leftPanelRect{};
    RECT rightPanelRect{};
    RECT bottomPanelRect{};
    HFONT uiFont = nullptr;
    HFONT sectionFont = nullptr;
    HDC backbufferDc = nullptr;
    HBITMAP backbufferBitmap = nullptr;
    HGDIOBJ backbufferOldBitmap = nullptr;
    int backbufferWidth = 0;
    int backbufferHeight = 0;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> d2dTarget;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> d2dContext;
    Microsoft::WRL::ComPtr<ID2D1GdiInteropRenderTarget> d2dGdiInterop;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> d2dPreviewBitmap;
    bool d2dPreviewDirty = true;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> d2dDetailBitmap;
    bool d2dDetailDirty = true;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> d2dCanvasBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> d2dSelectionBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> d2dTransformBrush;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> d2dHandleFillBrush;
    double viewZoom = 1.0;
    int viewPanX = 0;
    int viewPanY = 0;
    bool panning = false;
    bool spaceDown = false;
    POINT lastPanPoint{};
    TransformDragKind transformDragKind = TransformDragKind::None;
    POINT transformStartClient{};
    float transformStartPageX = 0.0f;
    float transformStartPageY = 0.0f;
    AiRectF transformStartUnion{};
    AffineTransform liveTransform{};
    std::vector<std::uint64_t> transformRootIds;
    std::vector<TransformBoundsChange> transformBoundsChanges;
    std::uint64_t transformTransactionGeneration = 0;
    std::optional<PendingTransformTransaction> pendingTransformTransaction;
    AiColorRgba8 targetColor{};
    bool syncingColorText = false;
    bool colorApplyPending = false;
    int colorInputFormat = 0;
    std::uint64_t selectionAnchorId = 0;
    std::uint64_t clusterAnchorId = 0;
    AiColorRgba8 clusterBaseColor{};
    std::unordered_map<std::uint64_t, AiColorRgba8> clusterSourceColors;

    HWND tree = nullptr;
    HWND closeButton = nullptr;
    HWND exportButton = nullptr;
    HWND photoshopButton = nullptr;
    HWND undoButton = nullptr;
    HWND redoButton = nullptr;
    HWND prevButton = nullptr;
    HWND nextButton = nullptr;
    HWND scaleCombo = nullptr;
    HWND exposure = nullptr;
    HWND contrast = nullptr;
    HWND saturation = nullptr;
    HWND hue = nullptr;
    HWND opacity = nullptr;
    HWND resetButton = nullptr;
    HWND status = nullptr;
    HWND pageLabel = nullptr;
    HWND adjustmentTitle = nullptr;
    HWND selectToolButton = nullptr;
    HWND adjustToolButton = nullptr;
    HWND colorToolButton = nullptr;
    HWND clusterToolButton = nullptr;
    HWND transformToolButton = nullptr;
    HWND elementsTitle = nullptr;
    HWND searchEdit = nullptr;
    HWND colorFormatCombo = nullptr;
    HWND colorValueEdit = nullptr;
    HWND colorSwatchButton = nullptr;
    HWND clusterRange = nullptr;
    HWND clusterLabel = nullptr;
    HWND fitViewButton = nullptr;
    HWND fitArtworkButton = nullptr;
    HWND zoom100Button = nullptr;
    HWND exportGroupChildrenButton = nullptr;
    HWND selectionCount = nullptr;
    HWND propertyScrollBar = nullptr;
    HWND moreCommandsButton = nullptr;
    HWND hoveredOwnerDrawButton = nullptr;
    fasticc::PopupButtonToggleGuard popupToggleGuard{};
    editorshell::InspectorSplit inspectorSplit{};
    int historyHeight = editorshell::kHistoryHeight;
    int historyScroll = 0;
    bool historyCollapsed = false;
    bool historyDividerDragging = false;
    ULONGLONG entryAnimationStartedAt = 0u;
    bool animateEntry = true;
    int propertyScroll = 0;
    int propertyScrollMaximum = 0;
    RECT propertyViewportRect{};
    HWND exposureLabel = nullptr;
    HWND contrastLabel = nullptr;
    HWND saturationLabel = nullptr;
    HWND hueLabel = nullptr;
    HWND opacityLabel = nullptr;

    AiDocumentSnapshot snapshot{};
    AiBitmap preview{};
    bool previewIsEmbeddedFallback = false;
    AiBitmap detailPreview{};
    std::uint32_t detailPagePixelWidth = 0;
    std::uint32_t detailPagePixelHeight = 0;
    std::uint32_t detailViewX = 0;
    std::uint32_t detailViewY = 0;
    std::uint32_t detailViewWidth = 0;
    std::uint32_t detailViewHeight = 0;
    std::vector<std::uint64_t> selection;
    std::vector<std::unordered_map<std::uint64_t, std::size_t>> elementIndexByPage;
    std::vector<std::unordered_map<std::uint64_t, std::vector<std::uint64_t>>> childrenByPage;
    std::vector<HitGrid> hitGridByPage;
    std::unordered_set<std::uint64_t> treeLoadedChildren;
    std::unordered_map<std::uint64_t, HTREEITEM> itemById;
    std::unordered_map<HTREEITEM, std::uint64_t> idByItem;
    std::vector<HistoryEntry> history;
    std::size_t historyCursor = 0;
    std::optional<AiElementAdjustment> adjustmentDragStart;
    std::uint64_t adjustmentDragId = 0;
    std::shared_ptr<detail::AiExportMailbox> exportMailbox =
        std::make_shared<detail::AiExportMailbox>();
    std::unique_ptr<detail::AiElementWorker> worker;
};

// Native AI execution owns the worker thread and its export mailbox after a
// workspace detaches. This registry tracks only those in-process resources;
// it is not a session, history, generation, or UI-state owner.
struct AiTrackedStopper {
    std::unique_ptr<detail::AiElementWorker> worker;
    std::shared_ptr<detail::AiExportMailbox> exportMailbox;
    std::thread stopper;
    std::atomic_bool finished{false};
};

std::mutex g_aiTrackedStopperMutex;
std::vector<std::shared_ptr<AiTrackedStopper>> g_aiTrackedStoppers;

void CloseAiExportTransport(
    const std::shared_ptr<detail::AiExportMailbox>& exportMailbox) noexcept;

void ReapFinishedNativeExecution() noexcept {
    // Reap only workers whose native Stop() has already returned. Holding the
    // registry lock here is bounded to completed resources; an in-flight
    // stopper is never joined from Open()/UI work.
    std::lock_guard<std::mutex> lock(g_aiTrackedStopperMutex);
    for (auto iterator = g_aiTrackedStoppers.begin();
         iterator != g_aiTrackedStoppers.end();) {
        const auto& entry = *iterator;
        if (!entry || !entry->finished.load(std::memory_order_acquire)) {
            ++iterator;
            continue;
        }
        if (entry->stopper.joinable()) entry->stopper.join();
        entry->worker.reset();
        CloseAiExportTransport(entry->exportMailbox);
        entry->exportMailbox.reset();
        iterator = g_aiTrackedStoppers.erase(iterator);
    }
}

WorkspaceState* State(HWND hwnd) {
    return reinterpret_cast<WorkspaceState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

void StopExportCompletionTimer(WorkspaceState& s) noexcept {
    if (s.hwnd) KillTimer(s.hwnd, kTimerExportCompletion);
    s.exportCompletionTimerArmed = false;
}

bool ArmExportCompletionTimer(WorkspaceState& s) noexcept {
    if (s.exportCompletionTimerArmed) return true;
    if (s.closing || !s.hwnd || !IsWindow(s.hwnd) || !s.exportMailbox) return false;
    if (!SetTimer(s.hwnd, kTimerExportCompletion, kExportCompletionTimerMs, nullptr))
        return false;
    s.exportCompletionTimerArmed = true;
    return true;
}

void Layout(WorkspaceState& s);
void TrackOwnerDrawButton(WorkspaceState& s, HWND button) noexcept;
void InvalidateCanvasOnly(const WorkspaceState& s);
void EnsureSelectionVisible(WorkspaceState& s);
void ApplyWorkspaceFonts(WorkspaceState& s);

void SetFont(HWND control, HFONT font) {
    if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

UINT WorkspaceDpi(HWND hwnd) noexcept {
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96u;
    return dpi == 0u ? 96u : dpi;
}

int UiPx(HWND hwnd, int logical) noexcept {
    return MulDiv(logical, static_cast<int>(WorkspaceDpi(hwnd)), 96);
}

HFONT UiFont(const WorkspaceState& s) noexcept {
    return s.uiFont ? s.uiFont : reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

void RecreateUiFont(WorkspaceState& s) {
    const int fontHeight = -std::max(12, UiPx(s.hwnd, editorshell::kBodyFontLogicalPx));
    HFONT replacement = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        fasticc::UiTypography::family);
    if (!replacement) return;
    // Controls can still hold the old HFONT. Apply the replacement first so a
    // failed allocation never leaves a child referencing a deleted GDI object.
    HFONT section = CreateFontW(-std::max(12, UiPx(s.hwnd, fasticc::UiTypography::section)),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT previous = s.uiFont;
    HFONT previousSection = s.sectionFont;
    s.uiFont = replacement;
    s.sectionFont = section;
    ApplyWorkspaceFonts(s);
    if (previous) DeleteObject(previous);
    if (previousSection) DeleteObject(previousSection);
}

void SetStatus(WorkspaceState& s, const std::wstring& text) {
    if (s.status) SetWindowTextW(s.status, text.c_str());
}


bool SameColor(const AiColorRgba8& a, const AiColorRgba8& b) noexcept {
    return a.valid == b.valid && (!a.valid || (a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a));
}

struct RgbD { double r = 0.0, g = 0.0, b = 0.0; };
struct LabD { double l = 0.0, a = 0.0, b = 0.0; };
struct LchD { double l = 0.0, c = 0.0, h = 0.0; };

double Clamp01d(double v) noexcept { return std::clamp(v, 0.0, 1.0); }
double DegWrap(double v) noexcept {
    v = std::fmod(v, 360.0);
    return v < 0.0 ? v + 360.0 : v;
}

double SrgbToLinear(double v) noexcept {
    v = Clamp01d(v);
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

double LinearToSrgb(double v) noexcept {
    v = std::max(0.0, v);
    return Clamp01d(v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055);
}

RgbD ColorRgb(const AiColorRgba8& c) noexcept {
    return RgbD{c.r / 255.0, c.g / 255.0, c.b / 255.0};
}

AiColorRgba8 MakeColor(const RgbD& rgb, std::uint8_t alpha = 255) noexcept {
    AiColorRgba8 c;
    c.r = static_cast<std::uint8_t>(std::lround(Clamp01d(rgb.r) * 255.0));
    c.g = static_cast<std::uint8_t>(std::lround(Clamp01d(rgb.g) * 255.0));
    c.b = static_cast<std::uint8_t>(std::lround(Clamp01d(rgb.b) * 255.0));
    c.a = alpha;
    c.valid = true;
    return c;
}

LabD RgbToOklab(const RgbD& rgb) noexcept {
    const double r = SrgbToLinear(rgb.r), g = SrgbToLinear(rgb.g), b = SrgbToLinear(rgb.b);
    const double l = 0.4122214708*r + 0.5363325363*g + 0.0514459929*b;
    const double m = 0.2119034982*r + 0.6806995451*g + 0.1073969566*b;
    const double ss = 0.0883024619*r + 0.2817188376*g + 0.6299787005*b;
    const double l3 = std::cbrt(std::max(0.0, l));
    const double m3 = std::cbrt(std::max(0.0, m));
    const double s3 = std::cbrt(std::max(0.0, ss));
    return LabD{
        0.2104542553*l3 + 0.7936177850*m3 - 0.0040720468*s3,
        1.9779984951*l3 - 2.4285922050*m3 + 0.4505937099*s3,
        0.0259040371*l3 + 0.7827717662*m3 - 0.8086757660*s3};
}

RgbD OklabToRgb(const LabD& lab) noexcept {
    const double l3 = lab.l + 0.3963377774*lab.a + 0.2158037573*lab.b;
    const double m3 = lab.l - 0.1055613458*lab.a - 0.0638541728*lab.b;
    const double s3 = lab.l - 0.0894841775*lab.a - 1.2914855480*lab.b;
    const double l = l3*l3*l3, m = m3*m3*m3, ss = s3*s3*s3;
    return RgbD{
        LinearToSrgb(+4.0767416621*l - 3.3077115913*m + 0.2309699292*ss),
        LinearToSrgb(-1.2684380046*l + 2.6097574011*m - 0.3413193965*ss),
        LinearToSrgb(-0.0041960863*l - 0.7034186147*m + 1.7076147010*ss)};
}

LchD OklabToLch(const LabD& lab) noexcept {
    return LchD{lab.l, std::hypot(lab.a, lab.b), DegWrap(std::atan2(lab.b, lab.a) * 180.0 / 3.14159265358979323846)};
}

LabD LchToOklab(const LchD& lch) noexcept {
    const double rad = DegWrap(lch.h) * 3.14159265358979323846 / 180.0;
    return LabD{lch.l, lch.c * std::cos(rad), lch.c * std::sin(rad)};
}

double OklabDistance(const AiColorRgba8& a, const AiColorRgba8& b) noexcept {
    const auto x = RgbToOklab(ColorRgb(a));
    const auto y = RgbToOklab(ColorRgb(b));
    return std::sqrt((x.l-y.l)*(x.l-y.l) + (x.a-y.a)*(x.a-y.a) + (x.b-y.b)*(x.b-y.b));
}

void RgbToHsl(const RgbD& rgb, double& h, double& s, double& l) noexcept {
    const double mx = std::max({rgb.r, rgb.g, rgb.b});
    const double mn = std::min({rgb.r, rgb.g, rgb.b});
    const double d = mx - mn;
    l = (mx + mn) * 0.5;
    s = d <= 1e-12 ? 0.0 : d / (1.0 - std::fabs(2.0*l - 1.0));
    if (d <= 1e-12) h = 0.0;
    else if (mx == rgb.r) h = 60.0 * std::fmod((rgb.g-rgb.b)/d, 6.0);
    else if (mx == rgb.g) h = 60.0 * ((rgb.b-rgb.r)/d + 2.0);
    else h = 60.0 * ((rgb.r-rgb.g)/d + 4.0);
    h = DegWrap(h);
}

RgbD HslToRgb(double h, double s, double l) noexcept {
    h = DegWrap(h); s = Clamp01d(s); l = Clamp01d(l);
    const double c = (1.0 - std::fabs(2.0*l - 1.0))*s;
    const double x = c*(1.0-std::fabs(std::fmod(h/60.0,2.0)-1.0));
    const double m = l-c*0.5;
    RgbD out{};
    if (h < 60) out={c,x,0}; else if (h < 120) out={x,c,0}; else if (h < 180) out={0,c,x};
    else if (h < 240) out={0,x,c}; else if (h < 300) out={x,0,c}; else out={c,0,x};
    out.r += m; out.g += m; out.b += m; return out;
}

void RgbToHsvD(const RgbD& rgb, double& h, double& s, double& v) noexcept {
    const double mx=std::max({rgb.r,rgb.g,rgb.b}), mn=std::min({rgb.r,rgb.g,rgb.b}), d=mx-mn;
    v=mx; s=mx<=1e-12?0.0:d/mx;
    if(d<=1e-12) h=0.0; else if(mx==rgb.r) h=60.0*std::fmod((rgb.g-rgb.b)/d,6.0);
    else if(mx==rgb.g) h=60.0*((rgb.b-rgb.r)/d+2.0); else h=60.0*((rgb.r-rgb.g)/d+4.0);
    h=DegWrap(h);
}

RgbD HsvToRgbD(double h,double s,double v) noexcept {
    h=DegWrap(h); s=Clamp01d(s); v=Clamp01d(v);
    const double c=v*s, x=c*(1.0-std::fabs(std::fmod(h/60.0,2.0)-1.0)), m=v-c;
    RgbD out{};
    if(h<60) out={c,x,0}; else if(h<120) out={x,c,0}; else if(h<180) out={0,c,x};
    else if(h<240) out={0,x,c}; else if(h<300) out={x,0,c}; else out={c,0,x};
    out.r+=m; out.g+=m; out.b+=m; return out;
}

LabD RgbToLabD65(const RgbD& rgb) noexcept {
    const double r=SrgbToLinear(rgb.r), g=SrgbToLinear(rgb.g), b=SrgbToLinear(rgb.b);
    const double x=(0.4124564*r+0.3575761*g+0.1804375*b)/0.95047;
    const double y=(0.2126729*r+0.7151522*g+0.0721750*b);
    const double z=(0.0193339*r+0.1191920*g+0.9503041*b)/1.08883;
    const auto f=[](double t){ return t>0.008856451679 ? std::cbrt(t) : (7.787037037*t + 16.0/116.0); };
    const double fx=f(x), fy=f(y), fz=f(z);
    return LabD{116.0*fy-16.0, 500.0*(fx-fy), 200.0*(fy-fz)};
}

RgbD LabD65ToRgb(const LabD& lab) noexcept {
    const double fy=(lab.l+16.0)/116.0, fx=fy+lab.a/500.0, fz=fy-lab.b/200.0;
    const auto inv=[](double t){ const double t3=t*t*t; return t3>0.008856451679 ? t3 : (t-16.0/116.0)/7.787037037; };
    const double x=0.95047*inv(fx), y=inv(fy), z=1.08883*inv(fz);
    const double r= 3.2404542*x-1.5371385*y-0.4985314*z;
    const double g=-0.9692660*x+1.8760108*y+0.0415560*z;
    const double b= 0.0556434*x-0.2040259*y+1.0572252*z;
    return RgbD{LinearToSrgb(r),LinearToSrgb(g),LinearToSrgb(b)};
}

std::vector<double> ParseNumbers(std::wstring text) {
    for (auto& c : text) {
        if (!(std::iswdigit(c) || c==L'-' || c==L'+' || c==L'.' || c==L'e' || c==L'E')) c=L' ';
    }
    std::wistringstream in(text); std::vector<double> values; double v=0.0;
    while (in >> v) values.push_back(v);
    return values;
}

std::wstring FormatColor(const AiColorRgba8& color, int format) {
    if (!color.valid) return L"—";
    std::wostringstream out; out.setf(std::ios::fixed);
    const auto rgb=ColorRgb(color);
    switch(format) {
        case 0:
            out << L'#' << std::uppercase << std::hex << std::setfill(L'0')
                << std::setw(2) << static_cast<int>(color.r) << std::setw(2) << static_cast<int>(color.g)
                << std::setw(2) << static_cast<int>(color.b); break;
        case 1:
            out << static_cast<int>(color.r) << L", " << static_cast<int>(color.g) << L", " << static_cast<int>(color.b); break;
        case 2: { double h=0,s=0,l=0; RgbToHsl(rgb,h,s,l); out<<std::setprecision(1)<<h<<L"°, "<<s*100.0<<L"%, "<<l*100.0<<L'%'; break; }
        case 3: { double h=0,s=0,v=0; RgbToHsvD(rgb,h,s,v); out<<std::setprecision(1)<<h<<L"°, "<<s*100.0<<L"%, "<<v*100.0<<L'%'; break; }
        case 4: { const double k=1.0-std::max({rgb.r,rgb.g,rgb.b}); double c=0,m=0,y=0; if(k<0.999999){c=(1-rgb.r-k)/(1-k);m=(1-rgb.g-k)/(1-k);y=(1-rgb.b-k)/(1-k);} out<<std::setprecision(1)<<c*100<<L"%, "<<m*100<<L"%, "<<y*100<<L"%, "<<k*100<<L'%'; break; }
        case 5: { const auto lab=RgbToLabD65(rgb); out<<std::setprecision(2)<<lab.l<<L", "<<lab.a<<L", "<<lab.b; break; }
        default: { const auto lch=OklabToLch(RgbToOklab(rgb)); out<<std::setprecision(3)<<lch.l<<L", "<<lch.c<<L", "<<std::setprecision(1)<<lch.h<<L'°'; break; }
    }
    return out.str();
}

std::optional<AiColorRgba8> ParseColor(const std::wstring& text, int format, std::uint8_t alpha) {
    if (format == 0) {
        std::wstring hex;
        for (wchar_t c : text) if (std::iswxdigit(c)) hex.push_back(c);
        if (hex.size()!=6 && hex.size()!=8) return std::nullopt;
        unsigned long value=0;
        try { value=std::stoul(hex,nullptr,16); } catch (...) { return std::nullopt; }
        AiColorRgba8 c; c.valid=true;
        if(hex.size()==6){ c.r=static_cast<std::uint8_t>((value>>16)&0xffu); c.g=static_cast<std::uint8_t>((value>>8)&0xffu); c.b=static_cast<std::uint8_t>(value&0xffu); c.a=alpha; }
        else { c.r=static_cast<std::uint8_t>((value>>24)&0xffu); c.g=static_cast<std::uint8_t>((value>>16)&0xffu); c.b=static_cast<std::uint8_t>((value>>8)&0xffu); c.a=static_cast<std::uint8_t>(value&0xffu); }
        return c;
    }
    const auto v=ParseNumbers(text);
    RgbD rgb{};
    if(format==1 && v.size()>=3) rgb={v[0]/255.0,v[1]/255.0,v[2]/255.0};
    else if(format==2 && v.size()>=3) rgb=HslToRgb(v[0],v[1]/100.0,v[2]/100.0);
    else if(format==3 && v.size()>=3) rgb=HsvToRgbD(v[0],v[1]/100.0,v[2]/100.0);
    else if(format==4 && v.size()>=4) { const double c=Clamp01d(v[0]/100.0),m=Clamp01d(v[1]/100.0),y=Clamp01d(v[2]/100.0),k=Clamp01d(v[3]/100.0); rgb={1-std::min(1.0,c*(1-k)+k),1-std::min(1.0,m*(1-k)+k),1-std::min(1.0,y*(1-k)+k)}; }
    else if(format==5 && v.size()>=3) rgb=LabD65ToRgb(LabD{v[0],v[1],v[2]});
    else if(format==6 && v.size()>=3) rgb=OklabToRgb(LchToOklab(LchD{v[0],std::max(0.0,v[1]),v[2]}));
    else return std::nullopt;
    return MakeColor(rgb,alpha);
}

int CurrentColorFormat(const WorkspaceState& s) noexcept {
    if (!s.colorFormatCombo) return 0;
    const LRESULT index=SendMessageW(s.colorFormatCombo,CB_GETCURSEL,0,0);
    return index<0 ? 0 : static_cast<int>(index);
}

std::wstring WindowText(HWND h) {
    if (!h) return {};
    const int n = std::max(0, GetWindowTextLengthW(h));
    std::wstring text(static_cast<std::size_t>(n + 1), L'\0');
    if (n > 0) GetWindowTextW(h, text.data(), n + 1);
    text.resize(static_cast<std::size_t>(n));
    return text;
}

std::wstring LowerText(std::wstring text) {
    for (auto& c : text) c = static_cast<wchar_t>(std::towlower(c));
    return text;
}

AiPageSnapshot* CurrentPage(WorkspaceState& s) {
    if (s.pageIndex >= s.snapshot.pages.size()) return nullptr;
    return &s.snapshot.pages[s.pageIndex];
}
const AiPageSnapshot* CurrentPage(const WorkspaceState& s) {
    if (s.pageIndex >= s.snapshot.pages.size()) return nullptr;
    return &s.snapshot.pages[s.pageIndex];
}

AiElementSnapshot* FindElement(WorkspaceState& s, std::uint64_t id) {
    auto* page = CurrentPage(s);
    if (!page) return nullptr;
    if (s.pageIndex < s.elementIndexByPage.size()) {
        const auto it = s.elementIndexByPage[s.pageIndex].find(id);
        if (it != s.elementIndexByPage[s.pageIndex].end() && it->second < page->elements.size())
            return &page->elements[it->second];
    }
    for (auto& e : page->elements) if (e.id == id) return &e;
    return nullptr;
}
const AiElementSnapshot* FindElement(const WorkspaceState& s, std::uint64_t id) {
    const auto* page = CurrentPage(s);
    if (!page) return nullptr;
    if (s.pageIndex < s.elementIndexByPage.size()) {
        const auto it = s.elementIndexByPage[s.pageIndex].find(id);
        if (it != s.elementIndexByPage[s.pageIndex].end() && it->second < page->elements.size())
            return &page->elements[it->second];
    }
    for (const auto& e : page->elements) if (e.id == id) return &e;
    return nullptr;
}

AiRectF SnapshotArtboardBounds(const AiPageSnapshot& page) {
    if (page.artboardBounds.Valid()) return page.artboardBounds;
    if (page.widthPoints > 0.0f && page.heightPoints > 0.0f)
        return AiRectF{0.0f, 0.0f, page.widthPoints, page.heightPoints};
    return {};
}

AiRectF UnionRect(AiRectF a, const AiRectF& b) {
    if (!a.Valid()) return b;
    if (!b.Valid()) return a;
    a.left = std::min(a.left, b.left);
    a.bottom = std::min(a.bottom, b.bottom);
    a.right = std::max(a.right, b.right);
    a.top = std::max(a.top, b.top);
    return a;
}

void RebuildHitGridForPage(WorkspaceState& s, std::size_t pageIndex) {
    if (pageIndex >= s.snapshot.pages.size()) return;
    const auto& page=s.snapshot.pages[pageIndex];
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiHitGrid,
        AiMetricContext(s.generation, L"hit_grid", 0,
            static_cast<std::uint32_t>(pageIndex), s.snapshot.pages.size(), 0, 0,
            page.elements.size()));
    if (s.hitGridByPage.size() != s.snapshot.pages.size()) s.hitGridByPage.resize(s.snapshot.pages.size());
    HitGrid grid;
    grid.coordinateBounds = SnapshotArtboardBounds(page);
    for (const auto& element : page.elements) grid.coordinateBounds = UnionRect(grid.coordinateBounds, element.bounds);
    const double coordinateWidth = grid.coordinateBounds.right - grid.coordinateBounds.left;
    const double coordinateHeight = grid.coordinateBounds.top - grid.coordinateBounds.bottom;
    if (!(coordinateWidth > 0.0) || !(coordinateHeight > 0.0)) {
        s.hitGridByPage[pageIndex]=std::move(grid);
        return;
    }
    constexpr int kMaximumCellsPerElement=64;
    for (std::size_t i=0;i<page.elements.size();++i) {
        const auto& bounds=page.elements[i].bounds;
        if (!bounds.Valid()) continue;
        const auto cellX=[&](float x) {
            return std::clamp(static_cast<int>(std::floor(
                (static_cast<double>(x)-grid.coordinateBounds.left)/coordinateWidth*HitGrid::kColumns)),0,HitGrid::kColumns-1);
        };
        const auto cellY=[&](float y) {
            return std::clamp(static_cast<int>(std::floor(
                (static_cast<double>(y)-grid.coordinateBounds.bottom)/coordinateHeight*HitGrid::kRows)),0,HitGrid::kRows-1);
        };
        const int left=cellX(bounds.left), right=cellX(bounds.right);
        const int bottom=cellY(bounds.bottom), top=cellY(bounds.top);
        const int cellCount=(right-left+1)*(top-bottom+1);
        if (cellCount > kMaximumCellsPerElement) {
            grid.broadElements.push_back(i);
            continue;
        }
        for (int y=bottom;y<=top;++y) for (int x=left;x<=right;++x)
            grid.cells[static_cast<std::size_t>(y*HitGrid::kColumns+x)].push_back(i);
    }
    s.hitGridByPage[pageIndex]=std::move(grid);
}

void RebuildElementIndex(WorkspaceState& s) {
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiElementIndex,
        AiMetricContext(s.generation, L"index_rebuild", 0, s.pageIndex,
            s.snapshot.pages.size(), 0, 0, AiSnapshotElementCount(s.snapshot)));
    s.elementIndexByPage.clear();
    s.elementIndexByPage.resize(s.snapshot.pages.size());
    s.childrenByPage.clear();
    s.childrenByPage.resize(s.snapshot.pages.size());
    s.hitGridByPage.clear();
    s.hitGridByPage.resize(s.snapshot.pages.size());
    for (std::size_t pageIndex = 0; pageIndex < s.snapshot.pages.size(); ++pageIndex) {
        const auto& elements = s.snapshot.pages[pageIndex].elements;
        auto& index = s.elementIndexByPage[pageIndex];
        auto& children = s.childrenByPage[pageIndex];
        index.reserve(elements.size() * 2 + 1);
        children.reserve(std::min<std::size_t>(elements.size(),16384));
        for (std::size_t i = 0; i < elements.size(); ++i) {
            index[elements[i].id] = i;
            children[elements[i].parentId].push_back(elements[i].id);
        }
        RebuildHitGridForPage(s,pageIndex);
    }
}

void SetVisible(HWND h, bool visible) {
    if (!h) return;
    if (((GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0) == visible) return;
    if (!visible && GetFocus() == h) SetFocus(GetParent(h));
    ShowWindow(h, visible ? SW_SHOWNA : SW_HIDE);
}

void UpdateSelectionCount(WorkspaceState& s) {
    if (s.selectionCount) {
        const std::wstring text = s.selection.empty() ? L"未选择" : L"已选 " + std::to_wstring(s.selection.size()) + L" 项";
        SetWindowTextW(s.selectionCount, text.c_str());
    }
    if (s.exportButton) {
        const std::wstring text = s.selection.size() > 1 ? L"导出选中 (" + std::to_wstring(s.selection.size()) + L")" : L"导出选中";
        SetWindowTextW(s.exportButton, text.c_str());
    }
}

std::vector<std::uint64_t> VisibleDirectChildren(const WorkspaceState& s, std::uint64_t groupId) {
    std::vector<std::uint64_t> result;
    if (!groupId || s.pageIndex >= s.childrenByPage.size()) return result;
    const auto found = s.childrenByPage[s.pageIndex].find(groupId);
    if (found == s.childrenByPage[s.pageIndex].end()) return result;
    for (const auto id : found->second) {
        const auto* element = FindElement(s, id);
        if (element && element->visible && element->bounds.Valid()) result.push_back(id);
    }
    return result;
}

void SyncColorControls(WorkspaceState& s) {
    AiColorRgba8 color{};
    if (!s.selection.empty()) {
        if (const auto* e = FindElement(s, s.selection.front()); e && e->fillColor.valid) color = e->fillColor;
    }
    s.targetColor = color;
    if (s.colorValueEdit) {
        s.syncingColorText = true;
        s.colorInputFormat = CurrentColorFormat(s);
        const std::wstring text = FormatColor(color, s.colorInputFormat);
        SetWindowTextW(s.colorValueEdit, text.c_str());
        s.syncingColorText = false;
    }
    if (s.opacity) {
        const int percent = color.valid ? color.a * 100 / 255 : 100;
        SendMessageW(s.opacity, TBM_SETPOS, TRUE, percent);
        if (s.opacityLabel) SetWindowTextW(s.opacityLabel, (L"透明 " + std::to_wstring(percent) + L"%").c_str());
    }
    InvalidateRect(s.colorSwatchButton, nullptr, TRUE);
}

void ApplyToolMode(WorkspaceState& s, ToolMode mode) {
    s.toolMode = mode;
    const bool color = mode == ToolMode::SingleColor || mode == ToolMode::ColorCluster;
    const bool cluster = mode == ToolMode::ColorCluster;
    for (HWND h : {s.exposure, s.contrast, s.saturation, s.hue, s.exposureLabel, s.contrastLabel,
                   s.saturationLabel, s.hueLabel}) SetVisible(h, false);
    SetVisible(s.colorSwatchButton, color);
    SetVisible(s.colorValueEdit, color);
    SetVisible(s.colorFormatCombo, color);
    SetVisible(s.opacity, color);
    SetVisible(s.opacityLabel, color);
    SetVisible(s.clusterRange, cluster);
    SetVisible(s.clusterLabel, cluster);
    SetVisible(s.resetButton, color);
    if (s.adjustmentTitle) {
        const wchar_t* title = L"选择 / 移动";
        if (mode == ToolMode::SingleColor) title = L"单色修改";
        else if (mode == ToolMode::ColorCluster) title = L"颜色簇";
        else if (mode == ToolMode::Transform) title = L"移动 / 缩放";
        SetWindowTextW(s.adjustmentTitle, title);
    }
    for (HWND h : {s.selectToolButton, s.colorToolButton, s.clusterToolButton, s.transformToolButton})
        if (h) InvalidateRect(h, nullptr, TRUE);
    InvalidateRect(s.hwnd, &s.topPanelRect, FALSE);
}

void UpdateButtons(WorkspaceState& s) {
    const bool hasSelection = !s.selection.empty() && s.opened && !s.busy;
    const bool canIsolateSelection = hasSelection && s.supportsIsolation;
    bool hasEditableColor = false;
    if (hasSelection && s.supportsFillColorEditing) {
        for (const auto id : s.selection) {
            if (const auto* e = FindElement(s, id); e && e->fillColor.valid) { hasEditableColor = true; break; }
        }
    }
    EnableWindow(s.exportButton, canIsolateSelection);
    const bool canExportGroupChildren = canIsolateSelection && s.selection.size() == 1 &&
        FindElement(s, s.selection.front()) &&
        FindElement(s, s.selection.front())->type == AiElementType::Group &&
        !VisibleDirectChildren(s, s.selection.front()).empty();
    EnableWindow(s.exportGroupChildrenButton, canExportGroupChildren);
    EnableWindow(s.photoshopButton, canIsolateSelection);
    EnableWindow(s.undoButton, s.historyCursor > 0 && !s.busy);
    EnableWindow(s.redoButton, s.historyCursor < s.history.size() && !s.busy);
    EnableWindow(s.prevButton, s.opened && s.pageIndex > 0 && !s.busy);
    EnableWindow(s.nextButton, s.opened && s.pageIndex + 1 < s.snapshot.pages.size() && !s.busy);
    const bool hasElements = CurrentPage(s) && !CurrentPage(s)->elements.empty();
    EnableWindow(s.selectToolButton, s.opened && hasElements && !s.busy);
    for (HWND h : {s.colorToolButton, s.clusterToolButton})
        EnableWindow(h, s.opened && hasElements && s.supportsFillColorEditing && !s.busy);
    EnableWindow(s.transformToolButton, s.opened && s.supportsTransform && !s.busy);
    for (HWND h : {s.colorValueEdit, s.colorFormatCombo, s.colorSwatchButton, s.opacity,
                   s.clusterRange, s.resetButton, s.opacityLabel, s.clusterLabel})
        EnableWindow(h, hasEditableColor && !s.busy);
    UpdateSelectionCount(s);
    if (s.hwnd) InvalidateRect(s.hwnd,&s.rightPanelRect,FALSE);
}

void SetTreeCheck(HWND tree, HTREEITEM item, bool checked) {
    TVITEMW tvi{};
    tvi.mask = TVIF_HANDLE | TVIF_STATE;
    tvi.hItem = item;
    tvi.stateMask = TVIS_STATEIMAGEMASK;
    tvi.state = INDEXTOSTATEIMAGEMASK(checked ? 2 : 1);
    TreeView_SetItem(tree, &tvi);
}


void SyncAdjustmentControls(WorkspaceState& s) {
    s.syncingControls = true;
    AiElementAdjustment a{};
    if (s.selection.size() == 1) {
        if (const auto* e = FindElement(s, s.selection.front())) a = e->adjustment;
    }
    SendMessageW(s.exposure, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(a.exposure * 100.0f)));
    SendMessageW(s.contrast, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(a.contrast * 100.0f)));
    SendMessageW(s.saturation, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(a.saturation * 100.0f)));
    SendMessageW(s.hue, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::lround(a.hueDegrees)));
    s.syncingControls = false;
    SyncColorControls(s);
    UpdateButtons(s);
}

void PushHistory(WorkspaceState& s, HistoryEntry entry) {
    if (s.historyCursor < s.history.size()) s.history.erase(s.history.begin() + static_cast<std::ptrdiff_t>(s.historyCursor), s.history.end());
    if (s.history.size() >= 128) {
        s.history.erase(s.history.begin());
        if (s.historyCursor > 0) --s.historyCursor;
    }
    s.history.push_back(std::move(entry));
    s.historyCursor = s.history.size();
    UpdateButtons(s);
}

std::uint32_t InitialPreviewEdge(const WorkspaceState& s) {
    const int w = PositiveInt(RectWidthInt(s.canvasRect), 320);
    const int h = PositiveInt(RectHeightInt(s.canvasRect), 320);
    return static_cast<std::uint32_t>(std::clamp(std::max(w, h), 960, 2048));
}

struct PreviewViewport {
    AiRectF workspaceBounds{};
    std::uint32_t pagePixelWidth = 0;
    std::uint32_t pagePixelHeight = 0;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

RECT FitBitmapRect(const WorkspaceState& s);

AiRectF VisibleSubtreeBounds(const WorkspaceState& s, std::uint64_t id) {
    const auto* element = FindElement(s, id);
    if (!element || !element->visible) return {};
    AiRectF out = element->bounds;
    if (s.pageIndex < s.childrenByPage.size()) {
        const auto found = s.childrenByPage[s.pageIndex].find(id);
        if (found != s.childrenByPage[s.pageIndex].end()) {
            for (const auto child : found->second) out = UnionRect(out, VisibleSubtreeBounds(s, child));
        }
    }
    // Do not discard a Form's page-space bounds merely because it has children.
    // Older PDFium builds may not expose nested object matrices, and Illustrator
    // artwork would otherwise be fitted using child-local coordinates.
    return out;
}

AiRectF VisibleArtworkTreeBounds(const WorkspaceState& s) {
    if (s.pageIndex >= s.childrenByPage.size()) return {};
    AiRectF out{};
    const auto& children = s.childrenByPage[s.pageIndex];
    const auto roots = children.find(0);
    if (roots != children.end()) {
        for (const auto root : roots->second) out = UnionRect(out, VisibleSubtreeBounds(s, root));
    }

    // Illustrator/PDF object trees can contain an orphaned leaf when PDFium
    // omits a form/group wrapper. Restrict the fallback to effectively-visible
    // leaves so stale broad group bounds cannot inflate the workspace, while
    // real artwork never disappears merely because its parent wrapper is absent.
    const auto* page = CurrentPage(s);
    if (!page) return out;
    for (const auto& element : page->elements) {
        if (!element.visible || !element.bounds.Valid()) continue;
        const auto childIt = children.find(element.id);
        if (childIt != children.end() && !childIt->second.empty()) continue;
        bool effectivelyVisible = true;
        std::uint64_t parent = element.parentId;
        std::size_t guard = 0;
        while (parent && guard++ < page->elements.size()) {
            const auto* ancestor = FindElement(s, parent);
            if (!ancestor) break;
            if (!ancestor->visible) { effectivelyVisible = false; break; }
            parent = ancestor->parentId;
        }
        if (effectivelyVisible) out = UnionRect(out, element.bounds);
    }
    return out;
}

AiRectF CurrentWorkspaceBounds(const WorkspaceState& s) {
    const auto* page = CurrentPage(s);
    if (!page) return {};
    // AI edit mode is content-centric, not artboard-centric.  Illustrator files
    // can have a huge/empty artboard while the actual artwork occupies a small
    // region elsewhere.  Keep the stable native artwork envelope as the primary
    // viewport and only use the artboard when the file genuinely has no artwork.
    const AiRectF artwork = UnionRect(page->initialArtworkBounds, VisibleArtworkTreeBounds(s));
    if (artwork.Valid()) return artwork;
    return SnapshotArtboardBounds(*page);
}

PreviewViewport CurrentPreviewViewport(const WorkspaceState& s) {
    PreviewViewport out{};
    const auto* page = CurrentPage(s);
    if (!page) return out;
    out.workspaceBounds = CurrentWorkspaceBounds(s);
    if (!out.workspaceBounds.Valid()) return out;
    const RECT image = FitBitmapRect(s);
    if (image.right <= image.left || image.bottom <= image.top) return out;
    RECT visible{};
    if (!IntersectRect(&visible, &image, &s.canvasRect) || visible.right <= visible.left || visible.bottom <= visible.top)
        return out;

    // Render at slightly above device-pixel density. Unlike the previous 8K full-page
    // raster, zooming only increases the virtual page size; memory stays proportional
    // to the visible viewport.
    constexpr double oversample = 1.15;
    const double fullW = static_cast<double>(PositiveInt(RectWidthInt(image))) * oversample;
    const double fullH = static_cast<double>(PositiveInt(RectHeightInt(image))) * oversample;
    out.pagePixelWidth = static_cast<std::uint32_t>(std::clamp<long long>(std::llround(fullW), 1, 1000000));
    out.pagePixelHeight = static_cast<std::uint32_t>(std::clamp<long long>(std::llround(fullH), 1, 1000000));
    const auto mapX = [&](int clientX) {
        const double u = static_cast<double>(clientX - static_cast<int>(image.left)) / static_cast<double>(PositiveInt(RectWidthInt(image)));
        return static_cast<long long>(std::floor(std::clamp(u, 0.0, 1.0) * out.pagePixelWidth));
    };
    const auto mapY = [&](int clientY) {
        const double v = static_cast<double>(clientY - static_cast<int>(image.top)) / static_cast<double>(PositiveInt(RectHeightInt(image)));
        return static_cast<long long>(std::floor(std::clamp(v, 0.0, 1.0) * out.pagePixelHeight));
    };
    const auto mapXCeil = [&](int clientX) {
        const double u = static_cast<double>(clientX - static_cast<int>(image.left)) / static_cast<double>(PositiveInt(RectWidthInt(image)));
        return static_cast<long long>(std::ceil(std::clamp(u, 0.0, 1.0) * out.pagePixelWidth));
    };
    const auto mapYCeil = [&](int clientY) {
        const double v = static_cast<double>(clientY - static_cast<int>(image.top)) / static_cast<double>(PositiveInt(RectHeightInt(image)));
        return static_cast<long long>(std::ceil(std::clamp(v, 0.0, 1.0) * out.pagePixelHeight));
    };
    const std::uint32_t x0 = static_cast<std::uint32_t>(std::clamp<long long>(mapX(static_cast<int>(visible.left)), 0, out.pagePixelWidth - 1));
    const std::uint32_t y0 = static_cast<std::uint32_t>(std::clamp<long long>(mapY(static_cast<int>(visible.top)), 0, out.pagePixelHeight - 1));
    const std::uint32_t x1 = static_cast<std::uint32_t>(std::clamp<long long>(mapXCeil(static_cast<int>(visible.right)), x0 + 1, out.pagePixelWidth));
    const std::uint32_t y1 = static_cast<std::uint32_t>(std::clamp<long long>(mapYCeil(static_cast<int>(visible.bottom)), y0 + 1, out.pagePixelHeight));
    out.x = x0; out.y = y0; out.width = x1 - x0; out.height = y1 - y0;
    return out;
}

void RequestPreview(WorkspaceState& s) {
    if (!s.worker || !s.opened || s.previewIsEmbeddedFallback) return;
    const auto view = CurrentPreviewViewport(s);
    if (!view.width || !view.height) return;
    s.previewGeneration = s.worker->RequestPreview(s.pageIndex, view.workspaceBounds,
        view.pagePixelWidth, view.pagePixelHeight,
        view.x, view.y, view.width, view.height);
}

void ScheduleHiResPreview(WorkspaceState& s) {
    if (!s.hwnd || !s.opened) return;
    if (s.worker) s.worker->CancelPreview();
    KillTimer(s.hwnd, kTimerHiResPreview);
    SetTimer(s.hwnd, kTimerHiResPreview, 140, nullptr);
}


constexpr std::size_t kTreeMaterializeLimit = 1000;
constexpr std::size_t kTreeSearchMatchLimit = 3000;

std::wstring TreeElementLabel(const AiElementSnapshot& element) {
    std::wstring label = element.name + L"  ·  " + AiElementTypeLabel(element.type);
    if (element.fillColor.valid) label += L"  ·  " + FormatColor(element.fillColor,0);
    return label;
}

HTREEITEM InsertTreeElement(WorkspaceState& s, const AiElementSnapshot& element,
    HTREEITEM parentItem, bool lazyChildren) {
    if (const auto existing=s.itemById.find(element.id); existing!=s.itemById.end()) return existing->second;
    TVINSERTSTRUCTW insert{};
    insert.hParent=parentItem ? parentItem : TVI_ROOT;
    insert.hInsertAfter=TVI_LAST;
    insert.item.mask=TVIF_TEXT|TVIF_PARAM|TVIF_STATE|TVIF_CHILDREN;
    std::wstring label=TreeElementLabel(element);
    insert.item.pszText=label.data();
    insert.item.lParam=static_cast<LPARAM>(element.id);
    insert.item.stateMask=TVIS_STATEIMAGEMASK;
    insert.item.state=INDEXTOSTATEIMAGEMASK(element.visible ? 2 : 1);
    insert.item.cChildren=(lazyChildren && element.hasChildren) ? 1 : 0;
    HTREEITEM item=TreeView_InsertItem(s.tree,&insert);
    if (item) {
        s.itemById[element.id]=item;
        s.idByItem[item]=element.id;
    }
    return item;
}

void InsertTreeOverflowHint(WorkspaceState& s, HTREEITEM parent, std::size_t remaining) {
    if (!remaining) return;
    TVINSERTSTRUCTW insert{};
    insert.hParent=parent ? parent : TVI_ROOT;
    insert.hInsertAfter=TVI_LAST;
    insert.item.mask=TVIF_TEXT|TVIF_PARAM;
    std::wstring label=L"… 还有 " + std::to_wstring(remaining) + L" 项（使用搜索定位）";
    insert.item.pszText=label.data();
    insert.item.lParam=0;
    TreeView_InsertItem(s.tree,&insert);
}

void MaterializeTreeChildren(WorkspaceState& s, std::uint64_t parentId, HTREEITEM parentItem) {
    if (s.treeFilterActive || s.pageIndex>=s.childrenByPage.size()) return;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiTree,
        AiMetricContext(s.generation, L"tree_expand", 0, s.pageIndex,
            s.snapshot.pages.size(), 0, 0,
            CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
    if (!s.treeLoadedChildren.insert(parentId).second) return;
    const auto groupIt=s.childrenByPage[s.pageIndex].find(parentId);
    if (groupIt==s.childrenByPage[s.pageIndex].end()) return;
    std::size_t inserted=0;
    for (const auto childId : groupIt->second) {
        if (inserted>=kTreeMaterializeLimit) break;
        const auto* child=FindElement(s,childId);
        if (!child) continue;
        InsertTreeElement(s,*child,parentItem,true);
        ++inserted;
    }
    if (groupIt->second.size()>inserted)
        InsertTreeOverflowHint(s,parentItem,groupIt->second.size()-inserted);
}

HTREEITEM EnsureTreePath(WorkspaceState& s, std::uint64_t id) {
    if (!id || s.treeFilterActive) return nullptr;
    if (const auto found=s.itemById.find(id); found!=s.itemById.end()) return found->second;
    const auto* element=FindElement(s,id);
    if (!element) return nullptr;
    HTREEITEM parentItem=TVI_ROOT;
    if (element->parentId) {
        parentItem=EnsureTreePath(s,element->parentId);
        if (!parentItem) return nullptr;
    }
    HTREEITEM item=InsertTreeElement(s,*element,parentItem,true);
    if (element->parentId && parentItem) TreeView_Expand(s.tree,parentItem,TVE_EXPAND);
    return item;
}

void SelectIds(WorkspaceState& s, std::vector<std::uint64_t> ids) {
    s.adjustmentDragStart.reset(); s.adjustmentDragId = 0;
    ids.erase(std::remove_if(ids.begin(), ids.end(), [&s](std::uint64_t id){ return FindElement(s, id) == nullptr; }), ids.end());
    std::unordered_set<std::uint64_t> seen;
    seen.reserve(ids.size() * 2 + 1);
    ids.erase(std::remove_if(ids.begin(), ids.end(), [&seen](std::uint64_t id){ return !seen.insert(id).second; }), ids.end());
    s.selection = std::move(ids);
    if (s.selection.size() == 1) {
        s.selectionAnchorId = s.selection.front();
        HTREEITEM selectedItem=nullptr;
        if (const auto it=s.itemById.find(s.selection.front()); it!=s.itemById.end()) selectedItem=it->second;
        else selectedItem=EnsureTreePath(s,s.selection.front());
        if (selectedItem) {
            s.syncingTreeSelection = true;
            TreeView_SelectItem(s.tree, selectedItem);
            TreeView_EnsureVisible(s.tree,selectedItem);
            s.syncingTreeSelection = false;
        }
    }
    SyncAdjustmentControls(s);
    InvalidateRect(s.tree, nullptr, TRUE);
    EnsureSelectionVisible(s);
    InvalidateCanvasOnly(s);
}

void BuildTree(WorkspaceState& s) {
    const auto* page=CurrentPage(s);
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiTree,
        AiMetricContext(s.generation, L"tree", 0, s.pageIndex,
            s.snapshot.pages.size(), 0, 0, page ? page->elements.size() : 0));
    SendMessageW(s.tree,WM_SETREDRAW,FALSE,0);
    TreeView_DeleteAllItems(s.tree);
    s.itemById.clear();
    s.idByItem.clear();
    s.treeLoadedChildren.clear();
    if (!page) {
        s.treeFilterActive=false;
        SendMessageW(s.tree,WM_SETREDRAW,TRUE,0);
        InvalidateRect(s.tree,nullptr,TRUE);
        return;
    }

    const std::wstring query=LowerText(WindowText(s.searchEdit));
    s.treeFilterActive=!query.empty();
    bool truncated=false;
    if (query.empty()) {
        if (s.pageIndex < s.childrenByPage.size()) {
            const auto& childrenPage=s.childrenByPage[s.pageIndex];
            const auto rootIt=childrenPage.find(0);
            if (rootIt!=childrenPage.end()) {
                std::size_t inserted=0;
                for (const auto id : rootIt->second) {
                    if (inserted>=kTreeMaterializeLimit) { truncated=true; break; }
                    const auto* element=FindElement(s,id);
                    if (!element) continue;
                    InsertTreeElement(s,*element,TVI_ROOT,true);
                    ++inserted;
                }
                if (rootIt->second.size()>inserted)
                    InsertTreeOverflowHint(s,TVI_ROOT,rootIt->second.size()-inserted);
            }
        }
    } else {
        std::unordered_set<std::uint64_t> included;
        included.reserve(std::min<std::size_t>(page->elements.size()*2+1,200000));
        std::size_t matches=0;
        for (const auto& element : page->elements) {
            std::wstring searchable=element.name + L" " + AiElementTypeLabel(element.type);
            if (element.fillColor.valid) searchable += L" " + FormatColor(element.fillColor,0);
            if (LowerText(std::move(searchable)).find(query)==std::wstring::npos) continue;
            if (matches++>=kTreeSearchMatchLimit) { truncated=true; break; }
            included.insert(element.id);
            auto parent=element.parentId;
            while(parent) {
                included.insert(parent);
                const auto* node=FindElement(s,parent);
                if (!node) break;
                parent=node->parentId;
            }
        }
        for (const auto& element : page->elements) {
            if (!included.count(element.id)) continue;
            HTREEITEM parentItem=TVI_ROOT;
            if (element.parentId) {
                const auto parent=s.itemById.find(element.parentId);
                if (parent==s.itemById.end()) continue;
                parentItem=parent->second;
            }
            InsertTreeElement(s,element,parentItem,false);
        }
        for (const auto& element : page->elements) {
            if (!included.count(element.id) || !element.hasChildren) continue;
            const auto it=s.itemById.find(element.id);
            if (it!=s.itemById.end()) TreeView_Expand(s.tree,it->second,TVE_EXPAND);
        }
    }

    s.selection.erase(std::remove_if(s.selection.begin(),s.selection.end(),
        [&s](std::uint64_t id){ return FindElement(s,id)==nullptr; }),s.selection.end());
    const std::wstring pageText=L"画板 " + std::to_wstring(s.pageIndex+1) +
        L" / " + std::to_wstring(s.snapshot.pages.size());
    SetWindowTextW(s.pageLabel,pageText.c_str());
    if (s.elementsTitle) {
        const std::wstring title = s.indexingElements ? L"正在索引元素…" :
            L"当前页已观察 " + std::to_wstring(page->elements.size()) + L" 项" + (truncated ? L" · 按需加载" : L"");
        SetWindowTextW(s.elementsTitle,title.c_str());
    }
    SyncColorControls(s);
    UpdateButtons(s);
    SendMessageW(s.tree,WM_SETREDRAW,TRUE,0);
    InvalidateRect(s.tree,nullptr,TRUE);
}

void UpdateTreeElementLabels(WorkspaceState& s, const std::vector<ColorHistoryChange>& changes) {
    if (!s.tree || changes.empty()) return;
    for (const auto& change : changes) {
        const auto itemIt = s.itemById.find(change.id);
        const auto* element = FindElement(s, change.id);
        if (itemIt == s.itemById.end() || !element) continue;
        std::wstring label = element->name + L"  ·  " + AiElementTypeLabel(element->type);
        if (element->fillColor.valid) label += L"  ·  " + FormatColor(element->fillColor, 0);
        TVITEMW item{};
        item.mask = TVIF_HANDLE | TVIF_TEXT;
        item.hItem = itemIt->second;
        item.pszText = label.data();
        TreeView_SetItem(s.tree, &item);
    }
}

void ClearClusterSession(WorkspaceState& s) {
    s.clusterAnchorId = 0;
    s.clusterBaseColor = {};
    s.clusterSourceColors.clear();
}

void BeginClusterSession(WorkspaceState& s) {
    ClearClusterSession(s);
    if (s.toolMode != ToolMode::ColorCluster || s.selection.empty()) return;
    const auto* anchor = FindElement(s, s.selection.front());
    const auto* page = CurrentPage(s);
    if (!anchor || !anchor->fillColor.valid || !page) return;
    s.clusterAnchorId = anchor->id;
    s.clusterBaseColor = anchor->fillColor;
    s.clusterSourceColors.reserve(page->elements.size());
    for (const auto& element : page->elements) {
        if (element.fillColor.valid && !element.hasChildren)
            s.clusterSourceColors.emplace(element.id, element.fillColor);
    }
}

void EnsureClusterSession(WorkspaceState& s) {
    if (s.toolMode != ToolMode::ColorCluster) return;
    const std::uint64_t anchorId = s.selection.empty() ? 0 : s.selection.front();
    if (!anchorId || anchorId != s.clusterAnchorId || !s.clusterBaseColor.valid || s.clusterSourceColors.empty())
        BeginClusterSession(s);
}


void UpdateClusterLabel(WorkspaceState& s) {
    if (!s.clusterLabel || !s.clusterRange) return;
    const int pos = static_cast<int>(SendMessageW(s.clusterRange, TBM_GETPOS, 0, 0));
    const std::wstring text = L"范围 " + std::to_wstring(pos);
    SetWindowTextW(s.clusterLabel, text.c_str());
}

void ApplyFillChanges(WorkspaceState& s, std::vector<ColorHistoryChange> changes, bool pushHistory, const wchar_t* statusPrefix) {
    if (!s.worker || changes.empty()) return;
    std::vector<std::pair<std::uint64_t, AiColorRgba8>> batch;
    batch.reserve(changes.size());
    for (const auto& change : changes) {
        if (auto* e = FindElement(s, change.id)) e->fillColor = change.after;
        batch.emplace_back(change.id, change.after);
    }
    s.worker->SetFillColors(s.pageIndex, std::move(batch));
    if (pushHistory) {
        HistoryEntry entry;
        entry.kind = HistoryEntry::Kind::FillColorBatch;
        entry.pageIndex = s.pageIndex;
        entry.colorChanges = changes;
        PushHistory(s, std::move(entry));
    }
    RequestPreview(s);
    UpdateTreeElementLabels(s, changes);
    InvalidateRect(s.colorSwatchButton, nullptr, TRUE);
    UpdateButtons(s);
    const std::wstring status = std::wstring(statusPrefix ? statusPrefix : L"已修改颜色") + L" · " + std::to_wstring(changes.size()) + L" 个元素";
    SetStatus(s, status);
}

AiColorRgba8 RelativeClusterColor(const AiColorRgba8& source, const AiColorRgba8& base, const AiColorRgba8& target) {
    const auto srcLab = RgbToOklab(ColorRgb(source));
    const auto baseLab = RgbToOklab(ColorRgb(base));
    const auto targetLab = RgbToOklab(ColorRgb(target));
    const auto baseLch = OklabToLch(baseLab);
    const auto targetLch = OklabToLch(targetLab);
    LabD outLab{};
    if (baseLch.c < 0.015) {
        outLab = LabD{Clamp01d(srcLab.l + (targetLab.l - baseLab.l)), srcLab.a + (targetLab.a - baseLab.a), srcLab.b + (targetLab.b - baseLab.b)};
    } else {
        auto srcLch = OklabToLch(srcLab);
        double hueDelta = targetLch.h - baseLch.h;
        if (hueDelta > 180.0) hueDelta -= 360.0;
        if (hueDelta < -180.0) hueDelta += 360.0;
        const double cScale = targetLch.c / baseLch.c;
        srcLch.l = Clamp01d(srcLch.l + (targetLch.l - baseLch.l));
        srcLch.c = std::clamp(srcLch.c * cScale, 0.0, 0.45);
        srcLch.h = DegWrap(srcLch.h + hueDelta);
        outLab = LchToOklab(srcLch);
    }
    return MakeColor(OklabToRgb(outLab), target.a);
}

void ApplyTargetColor(WorkspaceState& s, const AiColorRgba8& target, bool pushHistory) {
    if (!target.valid || !s.supportsFillColorEditing || s.selection.empty()) return;
    std::vector<ColorHistoryChange> changes;
    if (s.toolMode == ToolMode::ColorCluster) {
        EnsureClusterSession(s);
        if (!s.clusterBaseColor.valid || s.clusterSourceColors.empty()) return;
        const AiColorRgba8 base = s.clusterBaseColor;
        const int range = s.clusterRange ? static_cast<int>(SendMessageW(s.clusterRange, TBM_GETPOS, 0, 0)) : 35;
        const double threshold = 0.003 + static_cast<double>(std::clamp(range, 0, 100)) / 100.0 * 0.35;
        if (const auto* page = CurrentPage(s)) {
            for (const auto& e : page->elements) {
                const auto sourceIt = s.clusterSourceColors.find(e.id);
                if (sourceIt == s.clusterSourceColors.end() || e.hasChildren) continue;
                const bool included = OklabDistance(sourceIt->second, base) <= threshold;
                const AiColorRgba8 after = included
                    ? RelativeClusterColor(sourceIt->second, base, target)
                    : sourceIt->second;
                if (!SameColor(e.fillColor, after)) changes.push_back(ColorHistoryChange{e.id, e.fillColor, after});
            }
        }
        ApplyFillChanges(s, std::move(changes), pushHistory, L"颜色簇已更新");
        s.targetColor = target;
        InvalidateRect(s.colorSwatchButton, nullptr, TRUE);
        return;
    }
    for (const auto id : s.selection) {
        const auto* e = FindElement(s, id);
        if (!e || !e->fillColor.valid || e->hasChildren || SameColor(e->fillColor, target)) continue;
        changes.push_back(ColorHistoryChange{id, e->fillColor, target});
    }
    ApplyFillChanges(s, std::move(changes), pushHistory, L"颜色已更新");
    s.targetColor = target;
    InvalidateRect(s.colorSwatchButton, nullptr, TRUE);
}

void ApplyColorFromControls(WorkspaceState& s, bool pushHistory) {
    s.colorApplyPending = false;
    if (s.syncingColorText || !s.colorValueEdit || !s.targetColor.valid) return;
    auto parsed = ParseColor(WindowText(s.colorValueEdit), s.colorInputFormat, s.targetColor.a);
    if (!parsed) {
        SetStatus(s, L"颜色格式无效");
        return;
    }
    if (s.opacity) {
        const int alphaPercent = std::clamp(static_cast<int>(SendMessageW(s.opacity, TBM_GETPOS, 0, 0)), 0, 100);
        parsed->a = static_cast<std::uint8_t>(std::lround(alphaPercent * 255.0 / 100.0));
    }
    ApplyTargetColor(s, *parsed, pushHistory);
}

void FlushPendingColorEdit(WorkspaceState& s) {
    if (!s.colorApplyPending) return;
    if (s.hwnd) KillTimer(s.hwnd, kTimerColorApply);
    ApplyColorFromControls(s, true);
}

bool CancelPendingColorEdit(WorkspaceState& s) {
    if (!s.colorApplyPending) return false;
    if (s.hwnd) KillTimer(s.hwnd, kTimerColorApply);
    s.colorApplyPending = false;
    // Esc cancels the not-yet-committed text/debounce transaction.  Restore the
    // controls from the current element state instead of committing a value the
    // user explicitly cancelled.
    SyncColorControls(s);
    SetStatus(s, L"已取消当前颜色输入");
    return true;
}

void SwitchToolMode(WorkspaceState& s, ToolMode mode) {
    if (mode == s.toolMode) {
        SetFocus(s.hwnd);
        return;
    }
    FlushPendingColorEdit(s);
    if (s.toolMode == ToolMode::ColorCluster && mode != ToolMode::ColorCluster) ClearClusterSession(s);
    s.propertyScroll = 0;
    ApplyToolMode(s, mode);
    if (mode == ToolMode::ColorCluster) BeginClusterSession(s);
    if (mode == ToolMode::SingleColor || mode == ToolMode::ColorCluster) SyncColorControls(s);
    if (mode == ToolMode::ColorCluster) UpdateClusterLabel(s);
    Layout(s);
    SetFocus(s.hwnd);
}

void ChooseTargetColor(WorkspaceState& s) {
    FlushPendingColorEdit(s);
    if (!s.targetColor.valid) return;
    static COLORREF custom[16]{};
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = s.hwnd;
    cc.rgbResult = RGB(s.targetColor.r, s.targetColor.g, s.targetColor.b);
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&cc)) return;
    AiColorRgba8 color = s.targetColor;
    color.r = GetRValue(cc.rgbResult); color.g = GetGValue(cc.rgbResult); color.b = GetBValue(cc.rgbResult); color.valid = true;
    s.targetColor = color;
    s.syncingColorText = true;
    s.colorInputFormat = CurrentColorFormat(s);
    const std::wstring text = FormatColor(color, s.colorInputFormat);
    SetWindowTextW(s.colorValueEdit, text.c_str());
    s.syncingColorText = false;
    s.colorApplyPending = false;
    ApplyTargetColor(s, color, true);
}

void ResetSelectedColors(WorkspaceState& s) {
    FlushPendingColorEdit(s);
    std::vector<ColorHistoryChange> changes;
    if (s.toolMode == ToolMode::ColorCluster && !s.clusterSourceColors.empty()) {
        for (const auto& [id, original] : s.clusterSourceColors) {
            const auto* e = FindElement(s, id);
            if (!e || !original.valid || SameColor(e->fillColor, original)) continue;
            changes.push_back(ColorHistoryChange{id, e->fillColor, original});
        }
    } else {
        for (const auto id : s.selection) {
            const auto* e = FindElement(s, id);
            if (!e || !e->originalFillColor.valid || SameColor(e->fillColor, e->originalFillColor)) continue;
            changes.push_back(ColorHistoryChange{id, e->fillColor, e->originalFillColor});
        }
    }
    ApplyFillChanges(s, std::move(changes), true, L"颜色已重置");
    if (s.toolMode == ToolMode::ColorCluster) BeginClusterSession(s);
}

std::vector<std::uint64_t> VisibleTreeRange(const WorkspaceState& s, HTREEITEM from, HTREEITEM to) {
    std::vector<std::uint64_t> ids;
    if (!from || !to) return ids;
    HTREEITEM item = TreeView_GetRoot(s.tree);
    bool collecting = false;
    int endpoints = 0;
    while (item) {
        const bool endpoint = item == from || item == to;
        if (endpoint) {
            ++endpoints;
            collecting = true;
        }
        if (collecting) {
            const auto it = s.idByItem.find(item);
            if (it != s.idByItem.end()) ids.push_back(it->second);
        }
        if ((from == to && endpoint) || endpoints >= 2) break;
        item = TreeView_GetNextVisible(s.tree, item);
    }
    return ids;
}

void Layout(WorkspaceState& s) {
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const int clientW = PositiveInt(RectWidthInt(rc));
    const int clientH = PositiveInt(RectHeightInt(rc));
    const UINT dpi = WorkspaceDpi(s.hwnd);
    const auto px = [dpi](int logical) noexcept {
        return MulDiv(logical, static_cast<int>(dpi), 96);
    };
    const auto makeRect = [&px](int left, int top, int right, int bottom) noexcept {
        return RECT{px(left), px(top), px(right), px(bottom)};
    };
    HDWP deferred = BeginDeferWindowPos(40);
    const auto move = [&px, &deferred](HWND control, int x, int y, int width, int height, BOOL) {
        if (!control) return;
        const int pxX = px(x), pxY = px(y), pxW = std::max(1, px(width)), pxH = std::max(1, px(height));
        if (deferred) {
            deferred = DeferWindowPos(deferred, control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        } else {
            SetWindowPos(control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        }
    };
    std::vector<std::pair<HWND, bool>> visibility;
    const auto setVisible = [&visibility](HWND control, bool visible) {
        if (!control) return;
        for (auto& item : visibility) {
            if (item.first == control) { item.second = visible; return; }
        }
        visibility.emplace_back(control, visible);
    };
    // Author the workspace in 96-DPI logical units, exactly like Qiewer's main
    // UI, and convert once at the HWND boundary. This keeps AI editor controls
    // readable and aligned on 150-250% / 4K displays.
    const int w = std::max(1, MulDiv(clientW, 96, static_cast<int>(dpi)));
    const int h = std::max(1, MulDiv(clientH, 96, static_cast<int>(dpi)));
    const int bottomH = editorshell::kBottomPanelHeight;
    const int bottomY = std::max(0, h - bottomH);

    // The canvas is the hollow middle of one contiguous editor shell. Keep the
    // three fixed sides in the same coordinate space as the child HWNDs so Fit,
    // hit testing, preview requests, and invalidation all avoid the docked
    // chrome rather than merely painting over it.
    constexpr int leftW = editorshell::kRailWidth;
    const int rightW = std::min(editorshell::kInspectorWidth,
        std::max(160, w - leftW - 1));
    const int leftX = 0;
    const int rightX = std::max(leftW + 1, w - rightW);
    s.canvasRect = makeRect(leftX + leftW, 0, rightX, bottomY);

    const bool colorMode = s.toolMode == ToolMode::SingleColor || s.toolMode == ToolMode::ColorCluster;
    // Properties are projected into the lower inspector, using the same
    // native controls and the existing color/transform owners.
    s.topPanelRect = RECT{};
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton, s.adjustmentTitle,
            s.colorSwatchButton, s.colorValueEdit, s.colorFormatCombo, s.opacityLabel,
            s.opacity, s.clusterLabel, s.clusterRange, s.resetButton, s.scaleCombo,
            s.exposureLabel, s.contrastLabel, s.saturationLabel, s.hueLabel,
            s.exposure, s.contrast, s.saturation, s.hue}) setVisible(control, false);

    s.leftPanelRect = makeRect(0, 0, leftX + leftW, bottomY);
    int ly = 5;
    move(s.selectToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.colorToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.clusterToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.transformToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);

    const int rightTop = 0;
    const auto split = editorshell::BuildInspectorSplit(RECT{rightX, rightTop, rightX+rightW, bottomY},
        s.historyHeight, s.historyCollapsed, 1.0f, 316);
    s.inspectorSplit = {makeRect(split.upper.left,split.upper.top,split.upper.right,split.upper.bottom),
        makeRect(split.divider.left,split.divider.top,split.divider.right,split.divider.bottom),
        makeRect(split.header.left,split.header.top,split.header.right,split.header.bottom),
        makeRect(split.history.left,split.history.top,split.history.right,split.history.bottom)};
    const int rightBottom = split.upper.bottom;
    const int rightH = std::max(1, rightBottom - rightTop);
    s.rightPanelRect = makeRect(rightX, rightTop, rightX + rightW, bottomY);
    move(s.elementsTitle, rightX + 12, rightTop + 7, rightW - 24, 22, TRUE);
    move(s.prevButton, rightX + 12, rightTop + 32, 30, 28, TRUE);
    move(s.pageLabel, rightX + 48, rightTop + 34, rightW - 96, 24, TRUE);
    move(s.nextButton, rightX + rightW - 42, rightTop + 32, 30, 28, TRUE);
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton}) setVisible(control, true);
    move(s.searchEdit, rightX + 12, rightTop + 66, rightW - 24, editorshell::kInputHeight, TRUE);
    const int treeHeight = std::clamp(rightH * 2 / 5 - 68, 36, std::max(36, rightH - 228));
    move(s.tree, rightX + 12, rightTop + 100, rightW - 24, treeHeight, TRUE);
    const int propertyTop = rightTop + 108 + treeHeight;
    const int propertyBottom = rightBottom - 78;
    const int propertyViewport = std::max(1, propertyBottom - propertyTop);
    s.propertyViewportRect = makeRect(rightX, propertyTop, rightX + rightW, std::max(propertyTop, propertyBottom));
    if (!s.propertyScrollBar)
        s.propertyScrollBar = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
            0, 0, 0, 0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPropertyScroll)), s.instance, nullptr);
    struct PropertyRow { HWND control; int height; HWND label = nullptr; HWND swatch = nullptr; };
    std::vector<PropertyRow> properties{{s.adjustmentTitle, 24}};
    if (colorMode) {
        // Keep the actual editable color value and its swatch on one row.
        // The format selector remains native and owns its existing input route.
        properties.insert(properties.end(), {{s.colorValueEdit, editorshell::kInputHeight, nullptr, s.colorSwatchButton},
            {s.colorFormatCombo, editorshell::kInputHeight}, {s.opacity, editorshell::kInputHeight, s.opacityLabel}});
        if (s.toolMode == ToolMode::ColorCluster)
            properties.push_back({s.clusterRange, editorshell::kInputHeight, s.clusterLabel});
        properties.push_back({s.resetButton, 32});
    }
    properties.push_back({s.scaleCombo, editorshell::kInputHeight});
    properties.push_back({s.status, 48});
    int propertyContent = 8;
    for (const auto& row : properties) propertyContent += row.height + 6;
    s.propertyScrollMaximum = std::max(0, propertyContent - propertyViewport);
    s.propertyScroll = std::clamp(s.propertyScroll, 0, s.propertyScrollMaximum);
    int propertyY = propertyTop - s.propertyScroll;
    const int propertyWidth = rightW - 24 - (s.propertyScrollMaximum > 0 ? 20 : 0);
    for (const auto& [control, height, label, swatch] : properties) {
        const bool fits = propertyY >= propertyTop && propertyY + height <= propertyBottom;
        const bool combo = control == s.colorFormatCombo || control == s.scaleCombo;
        const int labelWidth = label ? std::min(104, propertyWidth / 2) : 0;
        if (label) {
            move(label, rightX + 12, propertyY, labelWidth - 6, height, TRUE);
            setVisible(label, fits);
        }
        const int swatchWidth = swatch ? std::min(editorshell::kInputHeight, std::max(1, propertyWidth / 3)) : 0;
        const int swatchGap = swatch ? editorshell::kControlGap : 0;
        if (swatch) {
            move(swatch, rightX + 12, propertyY, swatchWidth, height, TRUE);
            setVisible(swatch, fits);
        }
        move(control, rightX + 12 + labelWidth + swatchWidth + swatchGap, propertyY,
            propertyWidth - labelWidth - swatchWidth - swatchGap, combo ? 220 : height, TRUE);
        setVisible(control, fits);
        propertyY += height + 6;
    }
    move(s.propertyScrollBar, rightX + rightW - 24, propertyTop, 14, propertyViewport, TRUE);
    setVisible(s.propertyScrollBar, s.propertyScrollMaximum > 0);
    SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMin = 0; info.nMax = propertyContent - 1; info.nPage = propertyViewport; info.nPos = s.propertyScroll;
    SetScrollInfo(s.propertyScrollBar, SB_CTL, &info, TRUE);
    const int contextActionY = rightTop + rightH - 70;
    const int contextActionW = std::max(76, (rightW - 30) / 2);
    move(s.exportGroupChildrenButton, rightX + 12, contextActionY, contextActionW,
         editorshell::kControlHeight, TRUE);
    move(s.photoshopButton, rightX + 18 + contextActionW, contextActionY, contextActionW,
         editorshell::kControlHeight, TRUE);
    move(s.selectionCount, rightX + 12, rightTop + rightH - 31, rightW - 24, 22, TRUE);

    s.bottomPanelRect = RECT{};
    for (HWND control : {s.exportGroupChildrenButton, s.photoshopButton, s.fitViewButton,
            s.fitArtworkButton, s.zoom100Button, s.exportButton}) setVisible(control, false);
    if (!s.moreCommandsButton) {
        s.moreCommandsButton = CreateWindowExW(0,L"BUTTON",L"更多",WS_CHILD|BS_OWNERDRAW,
            0,0,0,0,s.hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMoreCommands)),s.instance,nullptr);
        TrackOwnerDrawButton(s, s.moreCommandsButton);
    }
    SetFont(s.moreCommandsButton,UiFont(s));
    const HWND actions[]{s.undoButton,s.redoButton,s.moreCommandsButton,s.closeButton};
    int actionY = bottomY - 8 - 4*(editorshell::kToolButtonHeight+editorshell::kControlGap) + editorshell::kControlGap;
    for (HWND control : actions) {
        move(control,6,actionY,leftW-12,editorshell::kToolButtonHeight,TRUE);
        setVisible(control,actionY >= ly+editorshell::kToolButtonHeight+editorshell::kControlGap);
        actionY += editorshell::kToolButtonHeight+editorshell::kControlGap;
    }
    if (deferred) EndDeferWindowPos(deferred);
    for (const auto& [control, visible] : visibility) SetVisible(control, visible);
    // Child controls were positioned with SWP_NOREDRAW. Repaint only their own
    // bounds and the docked frame; never erase/redraw the whole workspace.
    // Property rows can occupy a previous control's pixels after a tool switch.
    // Invalidate every visible row, including the newly shown color controls.
    for (const auto& row : properties) {
        for (HWND control : {row.control, row.label, row.swatch})
            if (control && IsWindowVisible(control))
                RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE);
    }
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton,
                         s.selectToolButton, s.colorToolButton, s.clusterToolButton, s.transformToolButton,
                         s.elementsTitle, s.searchEdit, s.tree, s.selectionCount, s.closeButton,
                         s.undoButton, s.redoButton, s.fitViewButton, s.fitArtworkButton, s.zoom100Button,
                         s.exportButton, s.exportGroupChildrenButton, s.photoshopButton, s.propertyScrollBar, s.moreCommandsButton}) {
        // A resized tree needs its native background erase; other fixed controls
        // retain the original no-erase repaint to avoid unnecessary flicker.
        const UINT repaintFlags = RDW_INVALIDATE | (control == s.tree ? RDW_ERASE : RDW_NOERASE);
        if (control && IsWindowVisible(control)) RedrawWindow(control, nullptr, nullptr, repaintFlags);
    }
    for (const RECT* panel : {&s.topPanelRect, &s.leftPanelRect, &s.rightPanelRect, &s.bottomPanelRect})
        InvalidateRect(s.hwnd, panel, FALSE);
}

RECT BaseBitmapRect(const WorkspaceState& s) {
    // Host geometry is only an entry-transition hint. Once the AI document is
    // parsed, the real visible artwork envelope owns the aspect ratio. The
    // Illustrator artboard is metadata/fallback only and must not pull the
    // zoom center toward an otherwise empty canvas.
    if (!s.opened && s.hostImageRectValid && s.hostImageRect.right > s.hostImageRect.left &&
        s.hostImageRect.bottom > s.hostImageRect.top) {
        const double sourceW = static_cast<double>(s.hostImageRect.right - s.hostImageRect.left);
        const double sourceH = static_cast<double>(s.hostImageRect.bottom - s.hostImageRect.top);
        const double canvasW = static_cast<double>(PositiveInt(RectWidthInt(s.canvasRect)));
        const double canvasH = static_cast<double>(PositiveInt(RectHeightInt(s.canvasRect)));
        const double scale = std::min(canvasW / sourceW, canvasH / sourceH);
        const int width = std::max(1, static_cast<int>(std::lround(sourceW * scale)));
        const int height = std::max(1, static_cast<int>(std::lround(sourceH * scale)));
        const int x = s.canvasRect.left + (RectWidthInt(s.canvasRect) - width) / 2;
        const int y = s.canvasRect.top + (RectHeightInt(s.canvasRect) - height) / 2;
        return RECT{x, y, x + width, y + height};
    }
    RECT out = s.canvasRect;
    double sourceW = 0.0;
    double sourceH = 0.0;
    if (s.previewIsEmbeddedFallback && !s.preview.Empty()) {
        sourceW = s.preview.width;
        sourceH = s.preview.height;
    } else if (const AiRectF workspace = CurrentWorkspaceBounds(s); workspace.Valid()) {
        sourceW = workspace.right - workspace.left;
        sourceH = workspace.top - workspace.bottom;
    } else if (!s.preview.Empty()) {
        sourceW = s.preview.width;
        sourceH = s.preview.height;
    } else {
        return out;
    }
    const double cw = static_cast<double>(PositiveInt(RectWidthInt(s.canvasRect)));
    const double ch = static_cast<double>(PositiveInt(RectHeightInt(s.canvasRect)));
    const double scale = std::min(cw / sourceW, ch / sourceH);
    const int width = std::max(1, static_cast<int>(std::lround(sourceW * scale)));
    const int height = std::max(1, static_cast<int>(std::lround(sourceH * scale)));
    const int x = s.canvasRect.left + ((s.canvasRect.right - s.canvasRect.left) - width) / 2;
    const int y = s.canvasRect.top + ((s.canvasRect.bottom - s.canvasRect.top) - height) / 2;
    return RECT{x, y, x + width, y + height};
}

RECT FitBitmapRect(const WorkspaceState& s) {
    if (s.exitAnimationActive && s.hostImageRectValid &&
        s.exitAnimationStartRect.right > s.exitAnimationStartRect.left &&
        s.exitAnimationStartRect.bottom > s.exitAnimationStartRect.top) {
        return editorshell::EntryAnimatedRect(
            s.hostImageRect, s.exitAnimationStartRect, s.exitAnimationStartedAt);
    }
    const RECT base = BaseBitmapRect(s);
    const double width = static_cast<double>(PositiveInt(RectWidthInt(base))) * s.viewZoom;
    const double height = static_cast<double>(PositiveInt(RectHeightInt(base))) * s.viewZoom;
    const double cx = (static_cast<double>(base.left) + base.right) * 0.5 + s.viewPanX;
    const double cy = (static_cast<double>(base.top) + base.bottom) * 0.5 + s.viewPanY;
    const int left = static_cast<int>(std::lround(cx - width * 0.5));
    const int top = static_cast<int>(std::lround(cy - height * 0.5));
    return editorshell::EntryAnimatedRect(
        RECT{left, top, left + static_cast<int>(std::lround(width)), top + static_cast<int>(std::lround(height))},
        s.hostImageRect, s.entryAnimationStartedAt);
}


bool ClientToPagePoint(const WorkspaceState& s, POINT p, float& pageX, float& pageY) {
    const AiRectF workspace = CurrentWorkspaceBounds(s);
    if (!workspace.Valid() || s.preview.Empty()) return false;
    const RECT image = FitBitmapRect(s);
    const int width = image.right - image.left;
    const int height = image.bottom - image.top;
    if (width <= 0 || height <= 0) return false;
    const float u = static_cast<float>(p.x - image.left) / static_cast<float>(width);
    const float v = static_cast<float>(p.y - image.top) / static_cast<float>(height);
    pageX = workspace.left + u * (workspace.right - workspace.left);
    pageY = workspace.top - v * (workspace.top - workspace.bottom);
    return true;
}

POINT PageToClientPoint(const WorkspaceState& s, float pageX, float pageY) {
    POINT out{};
    const AiRectF workspace = CurrentWorkspaceBounds(s);
    const RECT image = FitBitmapRect(s);
    if (!workspace.Valid()) return out;
    out.x = image.left + static_cast<int>(std::lround(
        static_cast<double>(pageX - workspace.left) / (workspace.right - workspace.left) * (image.right - image.left)));
    out.y = image.top + static_cast<int>(std::lround(
        static_cast<double>(workspace.top - pageY) / (workspace.top - workspace.bottom) * (image.bottom - image.top)));
    return out;
}

AiRectF TransformRect(const AiRectF& r, const AffineTransform& m) {
    if (!r.Valid()) return r;
    const auto tx = [&](double x, double y) { return m.a*x + m.c*y + m.e; };
    const auto ty = [&](double x, double y) { return m.b*x + m.d*y + m.f; };
    const double x0=tx(r.left,r.bottom), y0=ty(r.left,r.bottom);
    const double x1=tx(r.right,r.bottom), y1=ty(r.right,r.bottom);
    const double x2=tx(r.left,r.top), y2=ty(r.left,r.top);
    const double x3=tx(r.right,r.top), y3=ty(r.right,r.top);
    return AiRectF{
        static_cast<float>(std::min({x0,x1,x2,x3})),
        static_cast<float>(std::min({y0,y1,y2,y3})),
        static_cast<float>(std::max({x0,x1,x2,x3})),
        static_cast<float>(std::max({y0,y1,y2,y3}))};
}

std::optional<AffineTransform> InverseTransform(const AffineTransform& m) {
    const double det = m.a*m.d - m.b*m.c;
    if (std::fabs(det) < 1e-12) return std::nullopt;
    AffineTransform inv;
    inv.a = m.d / det;
    inv.b = -m.b / det;
    inv.c = -m.c / det;
    inv.d = m.a / det;
    inv.e = -(inv.a*m.e + inv.c*m.f);
    inv.f = -(inv.b*m.e + inv.d*m.f);
    return inv;
}

bool IsIdentityTransform(const AffineTransform& m) noexcept {
    return std::fabs(m.a-1.0) < 1e-8 && std::fabs(m.b) < 1e-8 &&
        std::fabs(m.c) < 1e-8 && std::fabs(m.d-1.0) < 1e-8 &&
        std::fabs(m.e) < 1e-7 && std::fabs(m.f) < 1e-7;
}

std::vector<std::uint64_t> NormalizeTransformRoots(const WorkspaceState& s,
    const std::vector<std::uint64_t>& ids) {
    std::unordered_set<std::uint64_t> selected(ids.begin(), ids.end());
    std::vector<std::uint64_t> roots;
    roots.reserve(ids.size());
    for (const auto id : ids) {
        const auto* element = FindElement(s, id);
        if (!element) continue;
        bool hasSelectedAncestor = false;
        auto parent = element->parentId;
        while (parent) {
            if (selected.find(parent) != selected.end()) { hasSelectedAncestor = true; break; }
            const auto* p = FindElement(s, parent);
            if (!p) break;
            parent = p->parentId;
        }
        if (!hasSelectedAncestor) roots.push_back(id);
    }
    return roots;
}

AiRectF SelectionUnionBounds(const WorkspaceState& s) {
    AiRectF out{};
    // Group/Form bounds reported by PDFium can be stale or much broader than the
    // pixels the user actually sees.  Use the same visible-descendant union as
    // Fit Artwork/export so selecting a group outside the artboard focuses and
    // transforms the visible group content instead of an unrelated parent box.
    for (const auto id : s.selection) {
        out = UnionRect(out, VisibleSubtreeBounds(s, id));
    }
    return out;
}

RECT PageBoundsToClientRect(const WorkspaceState& s, const AiRectF& bounds) {
    if (!bounds.Valid()) return RECT{};
    const POINT topLeft = PageToClientPoint(s, bounds.left, bounds.top);
    const POINT bottomRight = PageToClientPoint(s, bounds.right, bounds.bottom);
    return RECT{std::min(topLeft.x,bottomRight.x), std::min(topLeft.y,bottomRight.y),
        std::max(topLeft.x,bottomRight.x), std::max(topLeft.y,bottomRight.y)};
}

TransformDragKind TransformHandleAt(const WorkspaceState& s, POINT p) {
    if (!s.supportsTransform || s.selection.empty()) return TransformDragKind::None;
    const AiRectF bounds = SelectionUnionBounds(s);
    if (!bounds.Valid()) return TransformDragKind::None;
    const RECT box = PageBoundsToClientRect(s, bounds);
    const int radius = std::max(5, UiPx(s.hwnd, 7));
    const auto hit = [&](int x, int y) {
        RECT r{x-radius,y-radius,x+radius+1,y+radius+1};
        return PtInRect(&r,p) != FALSE;
    };
    if (hit(box.left, box.top)) return TransformDragKind::ScaleTopLeft;
    if (hit(box.right, box.top)) return TransformDragKind::ScaleTopRight;
    if (hit(box.left, box.bottom)) return TransformDragKind::ScaleBottomLeft;
    if (hit(box.right, box.bottom)) return TransformDragKind::ScaleBottomRight;
    return TransformDragKind::None;
}

bool BelongsToTransformRoot(const WorkspaceState& s, std::uint64_t id,
    const std::unordered_set<std::uint64_t>& roots) {
    auto current = id;
    while (current) {
        if (roots.find(current) != roots.end()) return true;
        const auto* node = FindElement(s, current);
        if (!node) break;
        current = node->parentId;
    }
    return false;
}

void CaptureTransformBounds(WorkspaceState& s) {
    s.transformBoundsChanges.clear();
    const auto* page = CurrentPage(s);
    if (!page) return;
    const std::unordered_set<std::uint64_t> roots(s.transformRootIds.begin(), s.transformRootIds.end());
    s.transformBoundsChanges.reserve(page->elements.size());
    for (const auto& element : page->elements) {
        if (!element.bounds.Valid() || !BelongsToTransformRoot(s, element.id, roots)) continue;
        s.transformBoundsChanges.push_back(TransformBoundsChange{element.id, element.bounds, element.bounds});
    }
}

void ApplyLiveTransformBounds(WorkspaceState& s, const AffineTransform& transform) {
    s.liveTransform = transform;
    for (auto& change : s.transformBoundsChanges) {
        change.after = TransformRect(change.before, transform);
        if (auto* element = FindElement(s, change.id)) element->bounds = change.after;
    }
}

void RestoreTransformBounds(WorkspaceState& s,
    const std::vector<TransformBoundsChange>& changes) {
    for (const auto& change : changes) {
        if (auto* element = FindElement(s, change.id)) element->bounds = change.before;
    }
}

bool BeginTransformDrag(WorkspaceState& s, POINT p, TransformDragKind kind) {
    if (s.pendingTransformTransaction.has_value()) return false;
    if (!s.supportsTransform || s.selection.empty() || kind == TransformDragKind::None) return false;
    float pageX=0.0f, pageY=0.0f;
    if (!ClientToPagePoint(s,p,pageX,pageY)) return false;
    s.transformRootIds = NormalizeTransformRoots(s,s.selection);
    if (s.transformRootIds.empty()) return false;
    s.transformStartUnion = SelectionUnionBounds(s);
    if (!s.transformStartUnion.Valid()) return false;
    s.transformStartClient = p;
    s.transformStartPageX = pageX;
    s.transformStartPageY = pageY;
    s.transformDragKind = kind;
    s.liveTransform = {};
    CaptureTransformBounds(s);
    SetCapture(s.hwnd);
    return true;
}

AffineTransform CurrentTransformForDrag(const WorkspaceState& s, POINT p) {
    AffineTransform result{};
    float x=0.0f,y=0.0f;
    if (!ClientToPagePoint(s,p,x,y)) return result;
    if (s.transformDragKind == TransformDragKind::Move) {
        result.e = static_cast<double>(x - s.transformStartPageX);
        result.f = static_cast<double>(y - s.transformStartPageY);
        return result;
    }

    const auto& r=s.transformStartUnion;
    double hx=0.0,hy=0.0,px=0.0,py=0.0;
    switch(s.transformDragKind) {
        case TransformDragKind::ScaleTopLeft:     hx=r.left;  hy=r.top;    px=r.right; py=r.bottom; break;
        case TransformDragKind::ScaleTopRight:    hx=r.right; hy=r.top;    px=r.left;  py=r.bottom; break;
        case TransformDragKind::ScaleBottomLeft:  hx=r.left;  hy=r.bottom; px=r.right; py=r.top;    break;
        case TransformDragKind::ScaleBottomRight: hx=r.right; hy=r.bottom; px=r.left;  py=r.top;    break;
        default: return result;
    }

    if ((GetKeyState(VK_MENU) & 0x8000) != 0) {
        px=(r.left+r.right)*0.5;
        py=(r.bottom+r.top)*0.5;
    }
    const double dx0=hx-px, dy0=hy-py;
    double sx=std::fabs(dx0)>1e-9 ? (static_cast<double>(x)-px)/dx0 : 1.0;
    double sy=std::fabs(dy0)>1e-9 ? (static_cast<double>(y)-py)/dy0 : 1.0;
    // Avoid accidental object inversion while dragging through the opposite handle.
    sx=std::max(0.02,sx);
    sy=std::max(0.02,sy);
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) {
        const double factor=std::fabs(sx-1.0)>=std::fabs(sy-1.0)?sx:sy;
        sx=sy=std::max(0.02,factor);
    }
    result.a=sx; result.d=sy;
    result.e=px*(1.0-sx);
    result.f=py*(1.0-sy);
    return result;
}

void UpdateTransformDrag(WorkspaceState& s, POINT p) {
    if (s.transformDragKind == TransformDragKind::None) return;
    ApplyLiveTransformBounds(s,CurrentTransformForDrag(s,p));
    InvalidateCanvasOnly(s);
}

void EndTransformDrag(WorkspaceState& s, bool commit) {
    if (s.transformDragKind == TransformDragKind::None) return;
    // Clear the drag state before ReleaseCapture(): WM_CAPTURECHANGED is delivered
    // synchronously and must not treat our normal mouse-up as an external cancel.
    s.transformDragKind = TransformDragKind::None;
    if (GetCapture() == s.hwnd) ReleaseCapture();
    const AffineTransform transform = s.liveTransform;
    const auto roots = s.transformRootIds;
    auto changes = s.transformBoundsChanges;
    s.transformRootIds.clear();
    s.transformBoundsChanges.clear();
    s.liveTransform = {};

    if (!commit || IsIdentityTransform(transform)) {
        // The live preview is held in the element model while the pointer is
        // captured. Replay the saved changes after clearing the live drag
        // state; that state no longer contains the original bounds.
        RestoreTransformBounds(s, changes);
        InvalidateCanvasOnly(s);
        return;
    }

    const std::uint64_t tx = ++s.transformTransactionGeneration;
    PendingTransformTransaction pending;
    pending.transactionGeneration = tx;
    pending.pageIndex = s.pageIndex;
    pending.roots = roots;
    pending.changes = std::move(changes);
    pending.transform = transform;
    pending.isHistoryStep = true;
    s.pendingTransformTransaction = std::move(pending);

    if (s.worker) {
        s.worker->TransformElements(tx, s.pageIndex, roots,
            transform.a, transform.b, transform.c, transform.d, transform.e, transform.f);
    } else {
        RestoreTransformBounds(s, s.pendingTransformTransaction->changes);
        s.pendingTransformTransaction.reset();
        SetStatus(s, L"工作线程不可用");
    }
    InvalidateCanvasOnly(s);
}

void NudgeSelection(WorkspaceState& s, double dx, double dy) {
    if (s.pendingTransformTransaction.has_value()) return;
    if (!s.supportsTransform || s.selection.empty()) return;
    s.transformRootIds = NormalizeTransformRoots(s, s.selection);
    if (s.transformRootIds.empty()) return;
    CaptureTransformBounds(s);
    AffineTransform transform{};
    transform.e = dx; transform.f = dy;
    ApplyLiveTransformBounds(s, transform);
    auto roots = s.transformRootIds;
    auto changes = s.transformBoundsChanges;
    s.transformRootIds.clear();
    s.transformBoundsChanges.clear();

    const std::uint64_t tx = ++s.transformTransactionGeneration;
    PendingTransformTransaction pending;
    pending.transactionGeneration = tx;
    pending.pageIndex = s.pageIndex;
    pending.roots = roots;
    pending.changes = std::move(changes);
    pending.transform = transform;
    pending.isHistoryStep = true;
    s.pendingTransformTransaction = std::move(pending);

    if (s.worker) {
        s.worker->TransformElements(tx, s.pageIndex, roots, 1.0, 0.0, 0.0, 1.0, dx, dy);
    } else {
        RestoreTransformBounds(s, s.pendingTransformTransaction->changes);
        s.pendingTransformTransaction.reset();
        SetStatus(s, L"工作线程不可用");
    }
    InvalidateCanvasOnly(s);
}

void HandleTransformResult(WorkspaceState& s, const detail::AiTransformResult& result) {
    if (result.sessionGeneration != s.generation) return;
    if (!s.pendingTransformTransaction.has_value()) return;
    if (s.pendingTransformTransaction->transactionGeneration != result.transactionGeneration) return;

    auto pending = std::move(*s.pendingTransformTransaction);
    s.pendingTransformTransaction.reset();

    if (result.success) {
        if (pending.isHistoryStep) {
            HistoryEntry entry;
            entry.kind = HistoryEntry::Kind::Transform;
            entry.pageIndex = pending.pageIndex;
            entry.transformRootIds = std::move(pending.roots);
            entry.transformBoundsChanges = std::move(pending.changes);
            entry.transform = pending.transform;
            PushHistory(s, std::move(entry));
        }
        RebuildHitGridForPage(s, s.pageIndex);
        RequestPreview(s);
        SetStatus(s, L"已更新对象位置 / 尺寸");
        UpdateButtons(s);
    } else {
        // Rollback model bounds to pre-transform state!
        for (const auto& change : pending.changes) {
            if (auto* element = FindElement(s, change.id)) {
                element->bounds = change.before;
            }
        }
        RebuildHitGridForPage(s, s.pageIndex);
        SetStatus(s, result.error.empty() ? L"对象变换失败" : result.error);
        InvalidateCanvasOnly(s);
    }
}

bool PointOverPanel(const WorkspaceState& s, POINT p) noexcept {
    return PtInRect(&s.topPanelRect, p) || PtInRect(&s.leftPanelRect, p) ||
        PtInRect(&s.rightPanelRect, p) || PtInRect(&s.bottomPanelRect, p);
}

void InvalidateCanvasOnly(const WorkspaceState& s) {
    if (!s.hwnd) return;
    HRGN dirty = CreateRectRgn(s.canvasRect.left, s.canvasRect.top, s.canvasRect.right, s.canvasRect.bottom);
    if (!dirty) { InvalidateRect(s.hwnd, &s.canvasRect, FALSE); return; }
    for (const RECT* panel : {&s.topPanelRect, &s.leftPanelRect, &s.rightPanelRect, &s.bottomPanelRect}) {
        HRGN cut = CreateRectRgn(panel->left, panel->top, panel->right, panel->bottom);
        if (cut) { CombineRgn(dirty, dirty, cut, RGN_DIFF); DeleteObject(cut); }
    }
    InvalidateRgn(s.hwnd, dirty, FALSE);
    DeleteObject(dirty);
}

AiRectF VisibleArtworkBounds(const WorkspaceState& s);
void FitBounds(WorkspaceState& s, const AiRectF& bounds);

void FitView(WorkspaceState& s) {
    const AiRectF artwork = VisibleArtworkBounds(s);
    if (artwork.Valid()) { FitBounds(s, artwork); return; }
    s.viewZoom = 1.0; s.viewPanX = 0; s.viewPanY = 0;
    InvalidateCanvasOnly(s); ScheduleHiResPreview(s);
}

AiRectF ArtboardBounds(const WorkspaceState& s) {
    const auto* page = CurrentPage(s);
    return page ? SnapshotArtboardBounds(*page) : AiRectF{};
}

AiRectF VisibleArtworkBounds(const WorkspaceState& s) {
    const auto* page = CurrentPage(s);
    return page ? UnionRect(page->initialArtworkBounds, VisibleArtworkTreeBounds(s)) : AiRectF{};
}

void FitBounds(WorkspaceState& s, const AiRectF& bounds) {
    const AiRectF workspace = CurrentWorkspaceBounds(s);
    const RECT base = BaseBitmapRect(s);
    if (!workspace.Valid() || !bounds.Valid() ||
        RectWidthInt(base) <= 0 || RectHeightInt(base) <= 0) {
        s.viewZoom = 1.0;
        s.viewPanX = 0;
        s.viewPanY = 0;
        InvalidateCanvasOnly(s);
        ScheduleHiResPreview(s);
        return;
    }
    const int canvasW = PositiveInt(RectWidthInt(s.canvasRect));
    const int canvasH = PositiveInt(RectHeightInt(s.canvasRect));
    constexpr double kPadding = 0.88;
    const double targetScale = std::min(canvasW * kPadding / (bounds.right - bounds.left),
                                        canvasH * kPadding / (bounds.top - bounds.bottom));
    const double workspaceW = workspace.right-workspace.left;
    const double workspaceH = workspace.top-workspace.bottom;
    const double baseScale = std::min(static_cast<double>(RectWidthInt(base)) / workspaceW,
                                      static_cast<double>(RectHeightInt(base)) / workspaceH);
    s.viewZoom = std::clamp(targetScale / std::max(0.0001, baseScale), 0.01, 4096.0);
    const double boundCenterX = (bounds.left + bounds.right) * 0.5;
    const double boundCenterY = (bounds.bottom + bounds.top) * 0.5;
    const double baseCenterX = (static_cast<double>(base.left) + base.right) * 0.5;
    const double baseCenterY = (static_cast<double>(base.top) + base.bottom) * 0.5;
    const double canvasCenterX = (static_cast<double>(s.canvasRect.left) + s.canvasRect.right) * 0.5;
    const double canvasCenterY = (static_cast<double>(s.canvasRect.top) + s.canvasRect.bottom) * 0.5;
    const double workspaceCenterX=(workspace.left+workspace.right)*0.5;
    const double workspaceCenterY=(workspace.bottom+workspace.top)*0.5;
    s.viewPanX = static_cast<int>(std::lround(canvasCenterX - baseCenterX -
        (boundCenterX - workspaceCenterX) * baseScale * s.viewZoom));
    s.viewPanY = static_cast<int>(std::lround(canvasCenterY - baseCenterY +
        (boundCenterY - workspaceCenterY) * baseScale * s.viewZoom));
    InvalidateCanvasOnly(s);
    ScheduleHiResPreview(s);
}

void FitArtboard(WorkspaceState& s) { FitBounds(s, ArtboardBounds(s)); }
void FitArtwork(WorkspaceState& s) {
    const AiRectF artwork = VisibleArtworkBounds(s);
    if (artwork.Valid()) FitBounds(s, artwork);
    else FitArtboard(s);
}

void ChooseInitialView(WorkspaceState& s) {
    const AiRectF artwork = VisibleArtworkBounds(s);
    if (artwork.Valid()) {
        FitBounds(s, artwork);
        return;
    }
    FitArtboard(s);
}

void EnsureSelectionVisible(WorkspaceState& s) {
    const AiRectF selected = SelectionUnionBounds(s);
    if (!selected.Valid()) return;
    const RECT selectedRect = PageBoundsToClientRect(s, selected);
    const RECT canvas = s.canvasRect;
    if (selectedRect.left >= canvas.left && selectedRect.top >= canvas.top &&
        selectedRect.right <= canvas.right && selectedRect.bottom <= canvas.bottom) return;
    FitBounds(s, selected);
}

void Zoom100(WorkspaceState& s) {
    const AiRectF workspace = CurrentWorkspaceBounds(s);
    const RECT base = BaseBitmapRect(s);
    if (!workspace.Valid()) { FitView(s); return; }
    const double baseWidthScale = static_cast<double>(PositiveInt(RectWidthInt(base))) / static_cast<double>(workspace.right-workspace.left);
    const double baseHeightScale = static_cast<double>(PositiveInt(RectHeightInt(base))) / static_cast<double>(workspace.top-workspace.bottom);
    const double baseScale = baseWidthScale < baseHeightScale ? baseWidthScale : baseHeightScale;
    const double targetScale = static_cast<double>(WorkspaceDpi(s.hwnd)) / 72.0;
    s.viewZoom = std::clamp(targetScale / std::max(0.0001, baseScale), 0.01, 4096.0);
    s.viewPanX = 0; s.viewPanY = 0;
    InvalidateCanvasOnly(s); ScheduleHiResPreview(s);
}

void ZoomAt(WorkspaceState& s, POINT clientPoint, double factor) {
    if (factor <= 0.0 || s.preview.Empty()) return;
    const RECT before = FitBitmapRect(s);
    if (before.right <= before.left || before.bottom <= before.top) return;
    const double u = static_cast<double>(clientPoint.x - before.left) / static_cast<double>(before.right - before.left);
    const double v = static_cast<double>(clientPoint.y - before.top) / static_cast<double>(before.bottom - before.top);
    const double oldZoom = s.viewZoom;
    s.viewZoom = std::clamp(oldZoom * factor, 0.01, 4096.0);
    if (std::fabs(s.viewZoom - oldZoom) < 1e-9) return;
    const RECT after = FitBitmapRect(s);
    const double anchoredX = after.left + u * (after.right - after.left);
    const double anchoredY = after.top + v * (after.bottom - after.top);
    s.viewPanX += static_cast<int>(std::lround(clientPoint.x - anchoredX));
    s.viewPanY += static_cast<int>(std::lround(clientPoint.y - anchoredY));
    InvalidateCanvasOnly(s);
    ScheduleHiResPreview(s);
}

constexpr double kLoadingLogoViewSize = 197.006135;

int LogoCoord(int origin, int size, double value) noexcept {
    return origin + static_cast<int>(std::lround(
        static_cast<double>(size) * value / kLoadingLogoViewSize));
}

HRGN CreateLoadingLogoRegion(int left, int top, int size) {
    // Geometry is the white Q mark from resources/qiwer_logo2_final.svg.
    // The orange rounded-square background is intentionally excluded.
    HRGN outer = CreateEllipticRgn(
        LogoCoord(left, size, 13.874233), LogoCoord(top, size, 13.901411),
        LogoCoord(left, size, 157.874233), LogoCoord(top, size, 157.901411));
    HRGN inner = CreateEllipticRgn(
        LogoCoord(left, size, 34.263820), LogoCoord(top, size, 29.595136),
        LogoCoord(left, size, 106.484646), LogoCoord(top, size, 101.815962));
    HRGN mark = CreateRectRgn(0, 0, 0, 0);
    if (!outer || !inner || !mark) {
        if (mark) DeleteObject(mark);
        if (inner) DeleteObject(inner);
        if (outer) DeleteObject(outer);
        return nullptr;
    }
    CombineRgn(mark, outer, inner, RGN_DIFF);
    POINT tail[] = {
        {LogoCoord(left, size, 118.674847), LogoCoord(top, size, 172.564417)},
        {LogoCoord(left, size, 171.975460), LogoCoord(top, size, 117.791411)},
        {LogoCoord(left, size, 171.975460), LogoCoord(top, size, 172.564417)},
    };
    HRGN tailRegion = CreatePolygonRgn(tail, ARRAYSIZE(tail), WINDING);
    if (tailRegion) {
        CombineRgn(mark, mark, tailRegion, RGN_OR);
        DeleteObject(tailRegion);
    }
    DeleteObject(inner);
    DeleteObject(outer);
    return mark;
}

double LoadingLogoProgress(const WorkspaceState& s, ULONGLONG now = GetTickCount64()) noexcept {
    if (s.loadingStartedAt == 0u || now < s.loadingStartedAt) return 0.0;
    const double elapsed = static_cast<double>(now - s.loadingStartedAt);
    // Opening the PDF-compatible source is the first real stage.  Keep this
    // portion below 62%; it is time-shaped feedback, not a claimed PDFium %.
    double progress = 0.62 * (1.0 - std::exp(-elapsed / 900.0));
    progress = std::clamp(progress, 0.0, 0.62);
    if (s.loadingVectorOpenedAt != 0u && now >= s.loadingVectorOpenedAt) {
        const double renderElapsed = static_cast<double>(now - s.loadingVectorOpenedAt);
        const double t = std::clamp(renderElapsed / 240.0, 0.0, 1.0);
        const double eased = 1.0 - std::pow(1.0 - t, 3.0);
        // The first viewport bitmap is the completion signal.  Never paint a
        // fully-filled logo while PDFium is still rendering; the loading mark
        // is removed as soon as that first preview is adopted.
        progress = std::max(progress, 0.62 + 0.35 * eased);
    }
    return std::clamp(progress, 0.0, 0.97);
}

void CompositePreviewOntoEditorBackground(AiBitmap& bitmap) {
    if (bitmap.Empty()) return;
    const COLORREF background = editorshell::kCanvasColor;
    // Avoid Win32 Get*Value macros here: with a constexpr COLORREF, MSVC 19.44
    // can diagnose the macro's internal BYTE cast as C4310 under /WX. Extract
    // channels in COLORREF's 0x00BBGGRR layout without any narrowing cast.
    const float bgR = static_cast<float>(background & 0xFFu) / 255.0f;
    const float bgG = static_cast<float>((background >> 8u) & 0xFFu) / 255.0f;
    const float bgB = static_cast<float>((background >> 16u) & 0xFFu) / 255.0f;
    for (std::size_t i = 0; i + 3 < bitmap.bgra.size(); i += 4) {
        const float a = bitmap.bgra[i + 3] / 255.0f;
        const float inv = 1.0f - a;
        bitmap.bgra[i] = static_cast<std::uint8_t>(std::lround(
            std::clamp(bitmap.bgra[i] / 255.0f * a + bgB * inv, 0.0f, 1.0f) * 255.0f));
        bitmap.bgra[i + 1] = static_cast<std::uint8_t>(std::lround(
            std::clamp(bitmap.bgra[i + 1] / 255.0f * a + bgG * inv, 0.0f, 1.0f) * 255.0f));
        bitmap.bgra[i + 2] = static_cast<std::uint8_t>(std::lround(
            std::clamp(bitmap.bgra[i + 2] / 255.0f * a + bgR * inv, 0.0f, 1.0f) * 255.0f));
        bitmap.bgra[i + 3] = 255u;
    }
}

void DrawLoadingLogoMark(WorkspaceState& s, HDC dc, const RECT& rc) {
    const int size = std::max(UiPx(s.hwnd, 72), 52);
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2 - UiPx(s.hwnd, 18);
    const int left = cx - size / 2;
    const int top = cy - size / 2;
    HRGN mark = CreateLoadingLogoRegion(left, top, size);
    if (!mark) return;

    HBRUSH gray = CreateSolidBrush(RGB(143, 143, 143));
    if (gray) {
        FillRgn(dc, mark, gray);
        DeleteObject(gray);
    }

    const double progress = LoadingLogoProgress(s);
    if (progress > 0.0) {
        const int fillTop = top + static_cast<int>(std::floor(
            static_cast<double>(size) * (1.0 - progress)));
        const int saved = SaveDC(dc);
        SelectClipRgn(dc, mark);
        IntersectClipRect(dc, left, std::max(top, fillTop), left + size, top + size);
        // Match the official SVG's vertical #FFD373 -> #D98700 gradient. The
        // gradient is anchored to the complete mark while only the revealed
        // lower portion is clipped in, so the final 100% state matches the logo.
        TRIVERTEX vertices[2] = {
            {left, top, 0xFF00, 0xD300, 0x7300, 0xFF00},
            {left + size, top + size, 0xD900, 0x8700, 0x0000, 0xFF00},
        };
        GRADIENT_RECT gradient{0, 1};
        GradientFill(dc, vertices, ARRAYSIZE(vertices), &gradient, 1, GRADIENT_FILL_RECT_V);
        RestoreDC(dc, saved);
    }
    DeleteObject(mark);

    RECT textRect{rc.left, cy + size / 2 + UiPx(s.hwnd, 18), rc.right,
        cy + size / 2 + UiPx(s.hwnd, 50)};
    const wchar_t* text = s.opened ? L"正在渲染 AI 矢量内容…" : L"正在打开 AI 矢量源…";
    DrawTextW(dc, text, -1, &textRect, DT_CENTER | DT_TOP | DT_SINGLELINE);
}

void ReleasePaintBackbuffer(WorkspaceState& s) noexcept {
    if (s.backbufferDc) {
        if (s.backbufferOldBitmap) SelectObject(s.backbufferDc, s.backbufferOldBitmap);
        s.backbufferOldBitmap = nullptr;
        if (s.backbufferBitmap) DeleteObject(s.backbufferBitmap);
        s.backbufferBitmap = nullptr;
        DeleteDC(s.backbufferDc);
        s.backbufferDc = nullptr;
    }
    s.backbufferWidth = 0;
    s.backbufferHeight = 0;
}

void ReleaseD2DResources(WorkspaceState& s) noexcept {
    s.d2dHandleFillBrush.Reset();
    s.d2dTransformBrush.Reset();
    s.d2dSelectionBrush.Reset();
    s.d2dCanvasBrush.Reset();
    s.d2dDetailBitmap.Reset();
    s.d2dPreviewBitmap.Reset();
    s.d2dGdiInterop.Reset();
    s.d2dContext.Reset();
    s.d2dTarget.Reset();
    s.d2dPreviewDirty = true;
    s.d2dDetailDirty = true;
}

bool EnsureD2DTarget(WorkspaceState& s) noexcept {
    if (!s.hwnd || !IsWindow(s.hwnd)) return false;
    if (!s.d2dFactory) {
        if (FAILED(D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                s.d2dFactory.ReleaseAndGetAddressOf()))) {
            return false;
        }
    }
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
    if (!s.d2dTarget) {
        const auto hwndProps = D2D1::HwndRenderTargetProperties(
            s.hwnd, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_NONE);
        const auto pixelFmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);
        HRESULT hr = s.d2dFactory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_HARDWARE, pixelFmt, 96.0f, 96.0f,
                D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE),
            hwndProps, s.d2dTarget.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            hr = s.d2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(
                    D2D1_RENDER_TARGET_TYPE_DEFAULT, pixelFmt, 96.0f, 96.0f,
                    D2D1_RENDER_TARGET_USAGE_GDI_COMPATIBLE),
                hwndProps, s.d2dTarget.ReleaseAndGetAddressOf());
        }
        if (FAILED(hr) || !s.d2dTarget) return false;
        s.d2dTarget->SetDpi(96.0f, 96.0f);
        s.d2dContext.Reset();
        s.d2dTarget.As(&s.d2dContext);
        if (FAILED(s.d2dTarget.As(&s.d2dGdiInterop)) || !s.d2dGdiInterop) {
            ReleaseD2DResources(s);
            return false;
        }
        const COLORREF canvasRef = editorshell::kCanvasColor;
        const auto d2dColor = [](COLORREF c) {
            return D2D1::ColorF(static_cast<float>(c & 0xFFu) / 255.0f, static_cast<float>((c >> 8u) & 0xFFu) / 255.0f, static_cast<float>((c >> 16u) & 0xFFu) / 255.0f);
        };
        if (FAILED(s.d2dTarget->CreateSolidColorBrush(d2dColor(canvasRef), s.d2dCanvasBrush.ReleaseAndGetAddressOf())) ||
            FAILED(s.d2dTarget->CreateSolidColorBrush(d2dColor(editorshell::kBrandAccent), s.d2dSelectionBrush.ReleaseAndGetAddressOf())) ||
            FAILED(s.d2dTarget->CreateSolidColorBrush(D2D1::ColorF(47.0f / 255.0f, 111.0f / 255.0f, 235.0f / 255.0f), s.d2dTransformBrush.ReleaseAndGetAddressOf())) ||
            FAILED(s.d2dTarget->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f), s.d2dHandleFillBrush.ReleaseAndGetAddressOf()))) {
            ReleaseD2DResources(s);
            return false;
        }
        s.d2dPreviewDirty = true;
        s.d2dDetailDirty = true;
    } else {
        const D2D1_SIZE_U current = s.d2dTarget->GetPixelSize();
        if (current.width != width || current.height != height) {
            if (FAILED(s.d2dTarget->Resize(D2D1::SizeU(width, height)))) {
                ReleaseD2DResources(s);
                return EnsureD2DTarget(s);
            }
        }
    }
    return true;
}

bool EnsureD2DAiBitmap(WorkspaceState& s, const AiBitmap& src,
    Microsoft::WRL::ComPtr<ID2D1Bitmap>& out, bool& dirty) noexcept {
    if (!s.d2dTarget || src.Empty() || src.width == 0u || src.height == 0u ||
        src.bgra.size() != static_cast<std::size_t>(src.width) * src.height * 4u) {
        out.Reset();
        dirty = false;
        return false;
    }
    if (!dirty && out) {
        const D2D1_SIZE_U sz = out->GetPixelSize();
        if (sz.width == src.width && sz.height == src.height) return true;
    }
    const auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    const HRESULT hr = s.d2dTarget->CreateBitmap(
        D2D1::SizeU(src.width, src.height), src.bgra.data(), src.width * 4u,
        props, out.ReleaseAndGetAddressOf());
    dirty = FAILED(hr);
    return SUCCEEDED(hr);
}

void DrawAiBitmapD2D(WorkspaceState& s, ID2D1Bitmap* bmp, const RECT& dstRect, bool interactive) noexcept {
    if (!bmp || dstRect.right <= dstRect.left || dstRect.bottom <= dstRect.top) return;
    const D2D1_RECT_F destF = D2D1::RectF(
        static_cast<float>(dstRect.left), static_cast<float>(dstRect.top),
        static_cast<float>(dstRect.right), static_cast<float>(dstRect.bottom));
    const D2D1_SIZE_U srcSize = bmp->GetPixelSize();
    const float scale = std::max(
        (destF.right - destF.left) / std::max(1.0f, static_cast<float>(srcSize.width)),
        (destF.bottom - destF.top) / std::max(1.0f, static_cast<float>(srcSize.height)));
    if (s.d2dContext) {
        const D2D1_INTERPOLATION_MODE interp = interactive
            ? D2D1_INTERPOLATION_MODE_LINEAR
            : (scale >= 3.0f ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                             : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        s.d2dContext->DrawBitmap(bmp, &destF, 1.0f, interp);
    } else if (s.d2dTarget) {
        const D2D1_BITMAP_INTERPOLATION_MODE interp = (!interactive && scale >= 3.0f)
            ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
            : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        s.d2dTarget->DrawBitmap(bmp, &destF, 1.0f, interp);
    }
}

bool PaintWithD2D(WorkspaceState& s) {
    if (!EnsureD2DTarget(s) || !s.d2dTarget || !s.d2dGdiInterop) return false;
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    if (rc.right <= rc.left || rc.bottom <= rc.top) return true;

    RECT imageRect{};
    const bool hasCanvas = s.canvasRect.right > s.canvasRect.left && s.canvasRect.bottom > s.canvasRect.top;
    const COLORREF bg = editorshell::kCanvasColor;
    const bool interactive = s.panning || s.transformDragKind != TransformDragKind::None ||
        s.entryAnimationStartedAt != 0u || s.exitAnimationActive;

    s.d2dTarget->BeginDraw();
    s.d2dTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    s.d2dTarget->Clear(D2D1::ColorF(static_cast<float>(bg & 0xFFu) / 255.0f, static_cast<float>((bg >> 8u) & 0xFFu) / 255.0f, static_cast<float>((bg >> 16u) & 0xFFu) / 255.0f));

    if (!s.preview.Empty() && hasCanvas) {
        const D2D1_RECT_F canvasClip = D2D1::RectF(
            static_cast<float>(s.canvasRect.left), static_cast<float>(s.canvasRect.top),
            static_cast<float>(s.canvasRect.right), static_cast<float>(s.canvasRect.bottom));
        s.d2dTarget->PushAxisAlignedClip(canvasClip, D2D1_ANTIALIAS_MODE_ALIASED);
        imageRect = FitBitmapRect(s);
        if (EnsureD2DAiBitmap(s, s.preview, s.d2dPreviewBitmap, s.d2dPreviewDirty)) {
            DrawAiBitmapD2D(s, s.d2dPreviewBitmap.Get(), imageRect, interactive);
        }
        if (!s.detailPreview.Empty() && s.detailPagePixelWidth && s.detailPagePixelHeight &&
            s.detailViewWidth && s.detailViewHeight) {
            const double sx = static_cast<double>(imageRect.right - imageRect.left) / s.detailPagePixelWidth;
            const double sy = static_cast<double>(imageRect.bottom - imageRect.top) / s.detailPagePixelHeight;
            const RECT detailRect{
                imageRect.left + static_cast<int>(std::lround(s.detailViewX * sx)),
                imageRect.top + static_cast<int>(std::lround(s.detailViewY * sy)),
                imageRect.left + static_cast<int>(std::lround((s.detailViewX + s.detailViewWidth) * sx)),
                imageRect.top + static_cast<int>(std::lround((s.detailViewY + s.detailViewHeight) * sy))
            };
            if (EnsureD2DAiBitmap(s, s.detailPreview, s.d2dDetailBitmap, s.d2dDetailDirty)) {
                DrawAiBitmapD2D(s, s.d2dDetailBitmap.Get(), detailRect, interactive);
            }
        }
        const auto* page = CurrentPage(s);
        if (page) {
            const float selStroke = std::max(1.0f, static_cast<float>(UiPx(s.hwnd, 2)));
            if (s.d2dSelectionBrush) {
                for (const auto id : s.selection) {
                    const auto* e = FindElement(s, id);
                    if (!e || !e->bounds.Valid()) continue;
                    const RECT box = PageBoundsToClientRect(s, e->bounds);
                    s.d2dTarget->DrawRectangle(
                        D2D1::RectF(static_cast<float>(box.left), static_cast<float>(box.top),
                                    static_cast<float>(box.right), static_cast<float>(box.bottom)),
                        s.d2dSelectionBrush.Get(), selStroke);
                }
            }
            if (s.toolMode == ToolMode::Transform && s.supportsTransform && !s.selection.empty() &&
                s.d2dTransformBrush && s.d2dHandleFillBrush) {
                const AiRectF unionBounds = SelectionUnionBounds(s);
                if (unionBounds.Valid()) {
                    const RECT box = PageBoundsToClientRect(s, unionBounds);
                    const float xformStroke = std::max(1.0f, static_cast<float>(UiPx(s.hwnd, 1)));
                    s.d2dTarget->DrawRectangle(
                        D2D1::RectF(static_cast<float>(box.left), static_cast<float>(box.top),
                                    static_cast<float>(box.right), static_cast<float>(box.bottom)),
                        s.d2dTransformBrush.Get(), xformStroke);
                    const float radius = static_cast<float>(std::max(3, UiPx(s.hwnd, 4)));
                    const auto drawHandle = [&](int hx, int hy) {
                        const D2D1_RECT_F hr = D2D1::RectF(
                            static_cast<float>(hx) - radius, static_cast<float>(hy) - radius,
                            static_cast<float>(hx) + radius + 1.0f, static_cast<float>(hy) + radius + 1.0f);
                        s.d2dTarget->FillRectangle(hr, s.d2dHandleFillBrush.Get());
                        s.d2dTarget->DrawRectangle(hr, s.d2dTransformBrush.Get(), xformStroke);
                    };
                    drawHandle(box.left, box.top);
                    drawHandle(box.right, box.top);
                    drawHandle(box.left, box.bottom);
                    drawHandle(box.right, box.bottom);
                }
            }
        }
        s.d2dTarget->PopAxisAlignedClip();
    }

    if (s.preview.Empty() || !s.exitAnimationActive) {
        HDC interopDc = nullptr;
        if (SUCCEEDED(s.d2dGdiInterop->GetDC(D2D1_DC_INITIALIZE_MODE_COPY, &interopDc)) && interopDc) {
            if (s.preview.Empty()) {
                SetBkMode(interopDc, TRANSPARENT);
                SetTextColor(interopDc, editorshell::kTextSecondary);
                SelectObject(interopDc, UiFont(s));
                RECT messageRect = s.canvasRect;
                const bool openTimedOut = s.openWatchdogExpired &&
                    s.openWatchdogExpired->load(std::memory_order_acquire);
                if (!s.canvasError.empty() || openTimedOut) {
                    const std::wstring reason = !s.canvasError.empty() ? s.canvasError :
                        L"解析超过 8 秒，文件的 PDF 对象结构过于复杂或 PDFium 未能返回";
                    const std::wstring text = L"无法显示 AI / PDF 编辑内容\n" + reason +
                        L"\n\n请退出编辑后重试";
                    const int inset = std::max(24, UiPx(s.hwnd, 80));
                    InflateRect(&messageRect, -inset, -inset);
                    DrawTextW(interopDc, text.c_str(), -1, &messageRect,
                        DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
                } else {
                    DrawLoadingLogoMark(s, interopDc, s.canvasRect);
                }
            }
            if (!s.exitAnimationActive) {
                editorshell::DrawDockedFrame(interopDc, rc, s.canvasRect);
                const float scale = static_cast<float>(WorkspaceDpi(s.hwnd)) / 96.0f;
                editorshell::DrawHistoryPane(interopDc, s.inspectorSplit, s.uiFont, s.historyCollapsed,
                    static_cast<int>(s.history.size() + 1), static_cast<int>(s.historyCursor),
                    s.historyScroll, scale,
                    [&s](int i) -> std::wstring {
                        if (i == 0) return L"原始状态";
                        switch (s.history[static_cast<std::size_t>(i - 1)].kind) {
                            case HistoryEntry::Kind::Visibility: return L"图层可见性";
                            case HistoryEntry::Kind::Adjustment: return L"色彩调整";
                            case HistoryEntry::Kind::FillColorBatch: return L"修改颜色";
                            case HistoryEntry::Kind::Transform: return L"变换元素";
                        }
                        return L"编辑操作";
                    });
            }
            s.d2dGdiInterop->ReleaseDC(nullptr);
        }
    }

    const HRESULT endHr = s.d2dTarget->EndDraw();
    if (endHr == D2DERR_RECREATE_TARGET) {
        ReleaseD2DResources(s);
        return false;
    }
    return SUCCEEDED(endHr);
}

bool EnsurePaintBackbuffer(WorkspaceState& s, HDC target, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (s.backbufferDc && s.backbufferBitmap && s.backbufferWidth == width && s.backbufferHeight == height)
        return true;
    ReleasePaintBackbuffer(s);
    s.backbufferDc = CreateCompatibleDC(target);
    if (!s.backbufferDc) return false;
    s.backbufferBitmap = CreateCompatibleBitmap(target, width, height);
    if (!s.backbufferBitmap) { ReleasePaintBackbuffer(s); return false; }
    s.backbufferOldBitmap = SelectObject(s.backbufferDc, s.backbufferBitmap);
    s.backbufferWidth = width;
    s.backbufferHeight = height;
    return true;
}

void PaintToSurface(WorkspaceState& s, HDC dc) {
    RECT rc{}; GetClientRect(s.hwnd, &rc);
    RECT imageRect{};
    {
        fasticc::ScopedPerformanceStage timing(
            fasticc::PerformanceStage::AiPaintBase,
            AiMetricContext(s.generation, L"paint_base", s.previewGeneration, s.pageIndex,
                s.snapshot.pages.size(), s.preview.width, s.preview.height,
                CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
        // Keep the editor on Qiewer's normal light canvas instead of switching to
        // a separate dark application surface when edit mode starts.
        HBRUSH bg = CreateSolidBrush(editorshell::kCanvasColor);
        FillRect(dc, &rc, bg); DeleteObject(bg);

        if (s.preview.Empty()) {
            // Never paint a captured browser/XMP bitmap in AI edit mode.  Until the
            // first PDFium vector-source render is ready, show an explicit loading
            // state so a raster preview can never masquerade as editable artwork.
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, editorshell::kTextSecondary);
            SelectObject(dc, UiFont(s));
            RECT messageRect = s.canvasRect;
            const bool openTimedOut = s.openWatchdogExpired &&
                s.openWatchdogExpired->load(std::memory_order_acquire);
            if (!s.canvasError.empty() || openTimedOut) {
                const std::wstring reason = !s.canvasError.empty() ? s.canvasError :
                    L"解析超过 8 秒，文件的 PDF 对象结构过于复杂或 PDFium 未能返回";
                const std::wstring text = L"无法显示 AI / PDF 编辑内容\n" + reason +
                    L"\n\n请退出编辑后重试";
                const int inset = std::max(24, UiPx(s.hwnd, 80));
                InflateRect(&messageRect, -inset, -inset);
                DrawTextW(dc, text.c_str(), -1, &messageRect,
                    DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
            } else {
                DrawLoadingLogoMark(s, dc, s.canvasRect);
            }
        } else {
            imageRect = FitBitmapRect(s);
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = static_cast<LONG>(s.preview.width);
            bmi.bmiHeader.biHeight = -static_cast<LONG>(s.preview.height);
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            StretchDIBits(dc, imageRect.left, imageRect.top, imageRect.right - imageRect.left, imageRect.bottom - imageRect.top,
                0, 0, static_cast<int>(s.preview.width), static_cast<int>(s.preview.height), s.preview.bgra.data(), &bmi,
                DIB_RGB_COLORS, SRCCOPY);
        }
    }

    if (!s.preview.Empty()) {
        if (!s.detailPreview.Empty() && s.detailPagePixelWidth && s.detailPagePixelHeight &&
            s.detailViewWidth && s.detailViewHeight) {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::AiPaintDetail,
                AiMetricContext(s.generation, L"paint_detail", s.previewGeneration, s.pageIndex,
                    s.snapshot.pages.size(), s.detailPreview.width, s.detailPreview.height,
                    CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
            const double sx = static_cast<double>(imageRect.right - imageRect.left) / s.detailPagePixelWidth;
            const double sy = static_cast<double>(imageRect.bottom - imageRect.top) / s.detailPagePixelHeight;
            RECT detailRect{
                imageRect.left + static_cast<int>(std::lround(s.detailViewX * sx)),
                imageRect.top + static_cast<int>(std::lround(s.detailViewY * sy)),
                imageRect.left + static_cast<int>(std::lround((s.detailViewX + s.detailViewWidth) * sx)),
                imageRect.top + static_cast<int>(std::lround((s.detailViewY + s.detailViewHeight) * sy))
            };
            BITMAPINFO detailInfo{};
            detailInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            detailInfo.bmiHeader.biWidth = static_cast<LONG>(s.detailPreview.width);
            detailInfo.bmiHeader.biHeight = -static_cast<LONG>(s.detailPreview.height);
            detailInfo.bmiHeader.biPlanes = 1;
            detailInfo.bmiHeader.biBitCount = 32;
            detailInfo.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            StretchDIBits(dc, detailRect.left, detailRect.top, detailRect.right - detailRect.left,
                detailRect.bottom - detailRect.top, 0, 0, static_cast<int>(s.detailPreview.width),
                static_cast<int>(s.detailPreview.height), s.detailPreview.bgra.data(), &detailInfo,
                DIB_RGB_COLORS, SRCCOPY);
        }

        {
            fasticc::ScopedPerformanceStage timing(
                fasticc::PerformanceStage::AiPaintOverlay,
                AiMetricContext(s.generation, L"paint_overlay", s.previewGeneration, s.pageIndex,
                    s.snapshot.pages.size(), 0, 0,
                    CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
            const auto* page = CurrentPage(s);
            if (page) {
            HPEN pen = CreatePen(PS_SOLID, std::max(1, UiPx(s.hwnd, 2)), editorshell::kBrandAccent);
            const HGDIOBJ oldPen = SelectObject(dc, pen);
            const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
            for (const auto id : s.selection) {
                const auto* e = FindElement(s, id);
                if (!e || !e->bounds.Valid()) continue;
                const RECT box = PageBoundsToClientRect(s, e->bounds);
                Rectangle(dc, box.left, box.top, box.right, box.bottom);
            }
            if (s.toolMode == ToolMode::Transform && s.supportsTransform && !s.selection.empty()) {
                const AiRectF unionBounds = SelectionUnionBounds(s);
                if (unionBounds.Valid()) {
                    const RECT box = PageBoundsToClientRect(s, unionBounds);
                    HPEN transformPen = CreatePen(PS_SOLID, std::max(1, UiPx(s.hwnd, 1)), RGB(47, 111, 235));
                    const HGDIOBJ previousPen = SelectObject(dc, transformPen);
                    Rectangle(dc, box.left, box.top, box.right, box.bottom);
                    const int radius = std::max(3, UiPx(s.hwnd, 4));
                    HBRUSH handleBrush = CreateSolidBrush(RGB(255,255,255));
                    const HGDIOBJ previousBrush = SelectObject(dc, handleBrush);
                    const auto handle = [&](int x, int y) {
                        Rectangle(dc, x-radius, y-radius, x+radius+1, y+radius+1);
                    };
                    handle(box.left,box.top); handle(box.right,box.top);
                    handle(box.left,box.bottom); handle(box.right,box.bottom);
                    SelectObject(dc, previousBrush);
                    SelectObject(dc, previousPen);
                    DeleteObject(handleBrush);
                    DeleteObject(transformPen);
                }
            }
            SelectObject(dc, oldBrush); SelectObject(dc, oldPen); DeleteObject(pen);
            }
        }
    }

    if (!s.exitAnimationActive) {
        // Paint one square, contiguous shell around the hollow canvas. Child HWNDs
        // remain the owners of their controls; this is presentation only.
        editorshell::DrawDockedFrame(dc, rc, s.canvasRect);
        const float scale = static_cast<float>(WorkspaceDpi(s.hwnd))/96.0f;
        editorshell::DrawHistoryPane(dc,s.inspectorSplit,s.uiFont,s.historyCollapsed,
            static_cast<int>(s.history.size()+1),static_cast<int>(s.historyCursor),s.historyScroll,scale,
            [&s](int i) -> std::wstring {
                if (i==0) return L"原始状态";
                switch (s.history[static_cast<std::size_t>(i-1)].kind) {
                    case HistoryEntry::Kind::Visibility: return L"图层可见性";
                    case HistoryEntry::Kind::Adjustment: return L"色彩调整";
                    case HistoryEntry::Kind::FillColorBatch: return L"修改颜色";
                    case HistoryEntry::Kind::Transform: return L"变换元素";
                }
                return L"编辑操作";
            });
    }
}

void Paint(WorkspaceState& s, HDC dc) {
    RECT rc{}; GetClientRect(s.hwnd, &rc);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiPaint,
        AiMetricContext(s.generation, L"paint", s.previewGeneration, s.pageIndex,
            s.snapshot.pages.size(), static_cast<std::uint32_t>(std::max(width, 0)),
            static_cast<std::uint32_t>(std::max(height, 0)),
            CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
    if (PaintWithD2D(s)) return;
    if (!EnsurePaintBackbuffer(s, dc, width, height)) {
        PaintToSurface(s, dc);
        return;
    }
    // Compose background, vector bitmap and selection chrome off-screen, then
    // publish one BitBlt.  This removes the visible background->bitmap flash
    // that previously happened on every click/drag/slider interaction.
    PaintToSurface(s, s.backbufferDc);
    {
        fasticc::ScopedPerformanceStage bitBltTiming(
            fasticc::PerformanceStage::AiBitBlt,
            AiMetricContext(s.generation, L"bitblt", s.previewGeneration, s.pageIndex,
                s.snapshot.pages.size(), static_cast<std::uint32_t>(std::max(width, 0)),
                static_cast<std::uint32_t>(std::max(height, 0)),
                CurrentPage(s) ? CurrentPage(s)->elements.size() : 0));
        BitBlt(dc, 0, 0, width, height, s.backbufferDc, 0, 0, SRCCOPY);
    }
}

std::uint64_t HitTest(const WorkspaceState& s, POINT p) {
    const auto* page = CurrentPage(s);
    if (!page || s.preview.Empty()) return 0;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::AiHitGrid,
        AiMetricContext(s.generation, L"hit_test", s.previewGeneration, s.pageIndex,
            s.snapshot.pages.size(), s.preview.width, s.preview.height,
            page->elements.size()));
    const RECT image = FitBitmapRect(s);
    if (!PtInRect(&image, p)) return 0;
    float x=0.0f,y=0.0f;
    if (!ClientToPagePoint(s,p,x,y)) return 0;
    const AiElementSnapshot* best = nullptr;
    const auto consider=[&](std::size_t index) {
        if (index>=page->elements.size()) return;
        const auto& e=page->elements[index];
        if (!e.visible || !e.bounds.Valid() || x < e.bounds.left || x > e.bounds.right ||
            y < e.bounds.bottom || y > e.bounds.top) return;
        bool ancestorsVisible=true;
        auto parent=e.parentId;
        while(parent) {
            const auto* ancestor=FindElement(s,parent);
            if (!ancestor || !ancestor->visible) { ancestorsVisible=false; break; }
            parent=ancestor->parentId;
        }
        if (!ancestorsVisible) return;
        if (!best || e.depth>best->depth || (e.depth==best->depth && e.paintOrder>best->paintOrder)) best=&e;
    };
    if (s.pageIndex < s.hitGridByPage.size()) {
        const auto& grid=s.hitGridByPage[s.pageIndex];
        const double gridW=grid.coordinateBounds.right-grid.coordinateBounds.left;
        const double gridH=grid.coordinateBounds.top-grid.coordinateBounds.bottom;
        if (grid.coordinateBounds.Valid() && gridW>0.0 && gridH>0.0) {
            const int cellX=std::clamp(static_cast<int>(std::floor(
                (static_cast<double>(x)-grid.coordinateBounds.left)/gridW*HitGrid::kColumns)),0,HitGrid::kColumns-1);
            const int cellY=std::clamp(static_cast<int>(std::floor(
                (static_cast<double>(y)-grid.coordinateBounds.bottom)/gridH*HitGrid::kRows)),0,HitGrid::kRows-1);
            for (const auto index : grid.cells[static_cast<std::size_t>(cellY*HitGrid::kColumns+cellX)]) consider(index);
        }
        for (const auto index : grid.broadElements) consider(index);
    } else {
        for (std::size_t i=0;i<page->elements.size();++i) consider(i);
    }
    return best ? best->id : 0;
}

std::uint32_t ExportDpi(const WorkspaceState& s) {
    const int index = static_cast<int>(SendMessageW(s.scaleCombo, CB_GETCURSEL, 0, 0));
    // PDF/AI coordinates are 72 points per inch, so 72/144/288 map exactly to 1x/2x/4x.
    return index == 2 ? 288u : (index == 1 ? 144u : 72u);
}

struct ScopedTargetHandle final {
    HANDLE value = INVALID_HANDLE_VALUE;
    ScopedTargetHandle() = default;
    explicit ScopedTargetHandle(HANDLE handle) noexcept : value(handle) {}
    ScopedTargetHandle(const ScopedTargetHandle&) = delete;
    ScopedTargetHandle& operator=(const ScopedTargetHandle&) = delete;
    ~ScopedTargetHandle() {
        if (value != INVALID_HANDLE_VALUE && value != nullptr) CloseHandle(value);
    }
};

bool CaptureProtectedFileIdentity(
    const std::wstring& path, fasticc::FileIdentityRecord& identity, DWORD& error,
    ScopedTargetHandle* retainedHandle = nullptr) {
    identity = {};
    error = ERROR_SUCCESS;
    ScopedTargetHandle file(CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr));
    if (file.value == INVALID_HANDLE_VALUE) {
        error = GetLastError();
        return false;
    }
    identity = fasticc::QueryFileHandleIdentity(file.value);
    if (!identity.valid || !identity.hasStableFileId) {
        error = ERROR_INVALID_DATA;
        identity = {};
        return false;
    }
    if (retainedHandle) {
        retainedHandle->value = file.value;
        file.value = INVALID_HANDLE_VALUE;
    }
    return true;
}

bool SamePhysicalFileObject(
    const fasticc::FileIdentityRecord& left,
    const fasticc::FileIdentityRecord& right) noexcept {
    return left.valid && right.valid && left.hasStableFileId && right.hasStableFileId &&
        left.volumeSerialNumber == right.volumeSerialNumber &&
        left.fileIndex == right.fileIndex;
}

std::optional<detail::AiExportTarget> SavePngPath(
    HWND owner, const std::wstring& sourcePath) {
    std::vector<wchar_t> buffer(32768, L'\0');
    std::wstring initial = (std::filesystem::path(sourcePath).parent_path() /
        (std::filesystem::path(sourcePath).stem().wstring() + L"_元素.png")).wstring();
    wcsncpy_s(buffer.data(), buffer.size(), initial.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{}; ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = owner;
    ofn.lpstrFile = buffer.data(); ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrFilter = L"PNG 图片 (*.png)\0*.png\0\0"; ofn.lpstrDefExt = L"png";
    // The common dialog's overwrite prompt has no object identity.  Capture
    // and briefly protect the selected object below, then ask the explicit
    // confirmation that travels with its expected identity to the worker.
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = L"导出 AI 元素";
    if (!GetSaveFileNameW(&ofn)) return std::nullopt;

    detail::AiExportTarget target;
    target.destination = std::wstring(buffer.data());
    ScopedTargetHandle protectedTarget;
    fasticc::FileIdentityRecord existingIdentity;
    DWORD existingError = ERROR_SUCCESS;
    if (!CaptureProtectedFileIdentity(
        target.destination, existingIdentity, existingError, &protectedTarget)) {
        if (existingError == ERROR_FILE_NOT_FOUND || existingError == ERROR_PATH_NOT_FOUND) {
            // No object was present at authorization time.  PublishNew will
            // refuse a later occupant rather than silently replacing it.
            return target;
        }
        MessageBoxW(owner, L"无法确认导出目标的对象身份，已取消导出。",
            L"导出 AI 元素", MB_OK | MB_ICONWARNING);
        return std::nullopt;
    }

    fasticc::FileIdentityRecord sourceIdentity;
    DWORD sourceError = ERROR_SUCCESS;
    if (!CaptureProtectedFileIdentity(sourcePath, sourceIdentity, sourceError)) {
        MessageBoxW(owner, L"无法确认 AI 源文件身份，已取消覆盖。",
            L"导出 AI 元素", MB_OK | MB_ICONWARNING);
        return std::nullopt;
    }
    if (SamePhysicalFileObject(sourceIdentity, existingIdentity)) {
        MessageBoxW(owner, L"导出目标与当前 AI 源文件是同一个文件，已拒绝覆盖。",
            L"导出 AI 元素", MB_OK | MB_ICONWARNING);
        return std::nullopt;
    }

    const std::wstring prompt = L"目标文件已存在：\n\n" + target.destination +
        L"\n\n确认覆盖当前已核验的目标对象吗？";
    if (MessageBoxW(owner, prompt.c_str(), L"覆盖导出目标",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return std::nullopt;
    target.expectedIdentity = existingIdentity;
    target.allowReplace = true;
    return target;
}

bool SourceIdentityStillCurrent(const WorkspaceState& s, std::wstring& error) {
    if (!s.sourceIdentity.valid || !s.sourceIdentity.hasStableFileId) {
        error = L"无法确认 AI 源文件身份，未导出";
        return false;
    }
    const auto current = fasticc::QueryFileIdentity(
        s.path, fasticc::FileIdentityQuerySite::Ui, false);
    if (!current.valid || !current.hasStableFileId ||
        !fasticc::SameFileIdentity(s.sourceIdentity, current)) {
        error = L"AI 源文件身份已变化，未导出";
        return false;
    }
    return true;
}

std::optional<std::wstring> ChooseFolder(HWND owner) {
    BROWSEINFOW bi{}; bi.hwndOwner = owner; bi.lpszTitle = L"选择 AI 元素导出目录";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return std::nullopt;
    std::vector<wchar_t> path(32768, L'\0');
    const bool ok = SHGetPathFromIDListW(pidl, path.data()) != FALSE;
    CoTaskMemFree(pidl);
    return ok ? std::optional<std::wstring>(path.data()) : std::nullopt;
}

void BeginExportIds(WorkspaceState& s, std::vector<std::uint64_t> ids) {
    FlushPendingColorEdit(s);
    if (!s.worker || ids.empty() || s.busy) return;
    const auto dpi = ExportDpi(s);
    if (ids.size() > 1) {
        const int choice = MessageBoxW(s.hwnd,
            L"多选元素如何导出？\n\n“是” = 合并为一个透明 PNG\n“否” = 每个元素分别导出",
            L"导出 AI 元素", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (choice == IDCANCEL) return;
        if (choice == IDNO) {
            auto folder = ChooseFolder(s.hwnd); if (!folder) return;
            std::wstring sourceError;
            if (!SourceIdentityStillCurrent(s, sourceError)) {
                SetStatus(s, sourceError); return;
            }
            if (!ArmExportCompletionTimer(s)) {
                SetStatus(s, L"无法建立导出结果回收定时器，已取消导出");
                return;
            }
            s.busy = true; SetStatus(s, L"正在分别导出元素…"); UpdateButtons(s);
            s.worker->ExportSeparate(s.pageIndex, std::move(ids), dpi, *folder); return;
        }
    }
    std::wstring sourceError;
    if (!SourceIdentityStillCurrent(s, sourceError)) {
        SetStatus(s, sourceError); return;
    }
    auto target = SavePngPath(s.hwnd, s.path); if (!target) return;
    if (!ArmExportCompletionTimer(s)) {
        SetStatus(s, L"无法建立导出结果回收定时器，已取消导出");
        return;
    }
    s.busy = true; SetStatus(s, L"正在导出透明 PNG…"); UpdateButtons(s);
    s.worker->ExportMerged(s.pageIndex, std::move(ids), dpi, std::move(*target));
}

void BeginExport(WorkspaceState& s) {
    BeginExportIds(s, s.selection);
}

void BeginExportGroupChildren(WorkspaceState& s) {
    FlushPendingColorEdit(s);
    if (!s.worker || s.busy || s.selection.size() != 1 || !s.supportsIsolation) return;
    const auto* group = FindElement(s, s.selection.front());
    if (!group || group->type != AiElementType::Group) return;
    auto children = VisibleDirectChildren(s, group->id);
    if (children.empty()) {
        SetStatus(s, L"当前组没有可导出的可见子元素");
        return;
    }
    auto folder = ChooseFolder(s.hwnd);
    if (!folder) return;
    std::wstring sourceError;
    if (!SourceIdentityStillCurrent(s, sourceError)) {
        SetStatus(s, sourceError); return;
    }
    if (!ArmExportCompletionTimer(s)) {
        SetStatus(s, L"无法建立导出结果回收定时器，已取消导出");
        return;
    }
    s.busy = true;
    SetStatus(s, L"正在分别导出组内子元素…");
    UpdateButtons(s);
    s.worker->ExportSeparate(s.pageIndex, std::move(children), ExportDpi(s), *folder);
}

void BeginPhotoshop(WorkspaceState& s) {
    FlushPendingColorEdit(s);
    if (!s.worker || s.selection.empty() || s.busy) return;
    std::wstring sourceError;
    if (!SourceIdentityStillCurrent(s, sourceError)) {
        SetStatus(s, sourceError); return;
    }
    if (!ArmExportCompletionTimer(s)) {
        SetStatus(s, L"无法建立导出结果回收定时器，已取消发送");
        return;
    }
    s.busy = true; SetStatus(s, L"正在准备 300 DPI 元素并发送 Photoshop…"); UpdateButtons(s);
    s.worker->PreparePhotoshop(s.pageIndex, s.selection, 300u);
}

AiElementAdjustment ControlsAdjustment(const WorkspaceState& s) {
    AiElementAdjustment a{};
    a.exposure = static_cast<float>(SendMessageW(s.exposure, TBM_GETPOS, 0, 0)) / 100.0f;
    a.contrast = static_cast<float>(SendMessageW(s.contrast, TBM_GETPOS, 0, 0)) / 100.0f;
    a.saturation = static_cast<float>(SendMessageW(s.saturation, TBM_GETPOS, 0, 0)) / 100.0f;
    a.hueDegrees = static_cast<float>(SendMessageW(s.hue, TBM_GETPOS, 0, 0));
    a.opacity = static_cast<float>(SendMessageW(s.opacity, TBM_GETPOS, 0, 0)) / 100.0f;
    return a;
}

void ApplyAdjustmentFromControls(WorkspaceState& s, bool pushHistory) {
    if (s.syncingControls || s.selection.size() != 1 || !s.worker) return;
    auto* element = FindElement(s, s.selection.front()); if (!element) return;
    const auto before = element->adjustment;
    const auto after = ControlsAdjustment(s);
    if (before.exposure == after.exposure && before.contrast == after.contrast && before.saturation == after.saturation &&
        before.hueDegrees == after.hueDegrees && before.opacity == after.opacity) return;
    element->adjustment = after;
    s.worker->SetAdjustment(s.pageIndex, element->id, after);
    if (pushHistory) {
        HistoryEntry entry; entry.kind = HistoryEntry::Kind::Adjustment; entry.pageIndex = s.pageIndex; entry.id = element->id;
        entry.beforeAdjustment = before; entry.afterAdjustment = after; PushHistory(s, entry);
    }
    RequestPreview(s);
}

void ApplyHistoryEntry(WorkspaceState& s, const HistoryEntry& entry, bool forward) {
    if (entry.pageIndex >= s.snapshot.pages.size() || !s.worker) return;
    const auto previousPage = s.pageIndex;
    s.pageIndex = entry.pageIndex;
    if (entry.kind == HistoryEntry::Kind::Visibility) {
        auto* e = FindElement(s, entry.id); if (!e) return;
        e->visible = forward ? entry.afterVisible : entry.beforeVisible;
        s.worker->SetVisibility(s.pageIndex, entry.id, e->visible);
    } else if (entry.kind == HistoryEntry::Kind::Adjustment) {
        auto* e = FindElement(s, entry.id); if (!e) return;
        e->adjustment = forward ? entry.afterAdjustment : entry.beforeAdjustment;
        s.worker->SetAdjustment(s.pageIndex, entry.id, e->adjustment);
    } else if (entry.kind == HistoryEntry::Kind::FillColorBatch) {
        std::vector<std::pair<std::uint64_t, AiColorRgba8>> colors;
        colors.reserve(entry.colorChanges.size());
        for (const auto& change : entry.colorChanges) {
            const AiColorRgba8 color = forward ? change.after : change.before;
            if (auto* e = FindElement(s, change.id)) e->fillColor = color;
            colors.emplace_back(change.id, color);
        }
        s.worker->SetFillColors(s.pageIndex, std::move(colors));
    } else if (entry.kind == HistoryEntry::Kind::Transform) {
        const auto inverse = InverseTransform(entry.transform);
        if (!forward && !inverse) return;
        const AffineTransform transform = forward ? entry.transform : *inverse;
        std::vector<TransformBoundsChange> rollbackChanges;
        rollbackChanges.reserve(entry.transformBoundsChanges.size());
        for (const auto& change : entry.transformBoundsChanges) {
            const AiRectF current = forward ? change.before : change.after;
            const AiRectF target = forward ? change.after : change.before;
            if (auto* e = FindElement(s, change.id)) e->bounds = target;
            rollbackChanges.push_back(TransformBoundsChange{change.id, current, target});
        }
        const std::uint64_t tx = ++s.transformTransactionGeneration;
        PendingTransformTransaction pending;
        pending.transactionGeneration = tx;
        pending.pageIndex = s.pageIndex;
        pending.roots = entry.transformRootIds;
        pending.changes = std::move(rollbackChanges);
        pending.transform = transform;
        pending.isHistoryStep = false;
        s.pendingTransformTransaction = std::move(pending);

        if (s.worker) {
            s.worker->TransformElements(tx, s.pageIndex, entry.transformRootIds,
                transform.a, transform.b, transform.c, transform.d, transform.e, transform.f);
        }
        RebuildHitGridForPage(s, s.pageIndex);
    }
    if (previousPage != s.pageIndex) BuildTree(s);
    else if (entry.kind == HistoryEntry::Kind::FillColorBatch) {
        UpdateTreeElementLabels(s, entry.colorChanges);
    } else if (entry.kind == HistoryEntry::Kind::Visibility) {
        if (auto it = s.itemById.find(entry.id); it != s.itemById.end()) {
            if (const auto* e = FindElement(s, entry.id)) SetTreeCheck(s.tree, it->second, e->visible);
        }
    }
    RequestPreview(s); SyncAdjustmentControls(s);
}

void Undo(WorkspaceState& s) {
    FlushPendingColorEdit(s);
    if (!s.historyCursor || s.busy) return;
    --s.historyCursor; ApplyHistoryEntry(s, s.history[s.historyCursor], false); UpdateButtons(s);
}
void Redo(WorkspaceState& s) {
    FlushPendingColorEdit(s);
    if (s.historyCursor >= s.history.size() || s.busy) return;
    ApplyHistoryEntry(s, s.history[s.historyCursor], true); ++s.historyCursor; UpdateButtons(s);
}

void ChangePage(WorkspaceState& s, int delta) {
    FlushPendingColorEdit(s);
    if (!s.opened || s.busy) return;
    const int next = static_cast<int>(s.pageIndex) + delta;
    if (next < 0 || next >= static_cast<int>(s.snapshot.pages.size())) return;
    s.pageIndex = static_cast<std::uint32_t>(next);
    s.selection.clear(); s.selectionAnchorId = 0; s.viewZoom = 1.0; s.viewPanX = 0; s.viewPanY = 0;
    s.detailPreview = {}; s.d2dDetailDirty = true; s.detailPagePixelWidth = s.detailPagePixelHeight = 0;
    s.detailViewX = s.detailViewY = s.detailViewWidth = s.detailViewHeight = 0;
    ClearClusterSession(s);
    BuildTree(s); SyncAdjustmentControls(s); ChooseInitialView(s);
}

void ToggleTreeVisibility(WorkspaceState& s, HTREEITEM item) {
    const auto found = s.idByItem.find(item); if (found == s.idByItem.end()) return;
    auto* e = FindElement(s, found->second); if (!e || !s.worker) return;
    if (!s.supportsIsolation) {
        SetTreeCheck(s.tree, item, e->visible);
        SetStatus(s, L"当前 PDFium 不支持元素隔离，无法切换元素可见性");
        return;
    }
    const bool before = e->visible;
    const bool after = !before;
    e->visible = after; SetTreeCheck(s.tree, item, after); s.worker->SetVisibility(s.pageIndex, e->id, after);
    HistoryEntry entry; entry.kind = HistoryEntry::Kind::Visibility; entry.pageIndex = s.pageIndex; entry.id = e->id;
    entry.beforeVisible = before; entry.afterVisible = after; PushHistory(s, entry);
    RequestPreview(s);
}

detail::AiExportMailbox::Id ExportResultId(LPARAM value) noexcept {
    return static_cast<detail::AiExportMailbox::Id>(static_cast<std::uintptr_t>(value));
}

void DiagnoseClosedExportResult(const detail::AiExportResult& result) noexcept {
    try {
        std::wstring context = AiMetricContext(result.sessionGeneration, L"closed_export");
        context += L" temp=" + result.tempDirectory;
        for (const auto& path : result.paths) context += L" path=" + path;
        for (const auto& path : result.retainedPaths) context += L" retained=" + path;
        if (!result.error.empty()) context += L" error=" + result.error;
        if (!result.warning.empty()) context += L" warning=" + result.warning;
        fasticc::PerformanceMetrics::Global().EmitEvent(
            fasticc::PerformanceStage::AiResultReceive, context, L"closed_transport");
    } catch (...) {
    }
}

void DiscardClosedExportResult(std::unique_ptr<detail::AiExportResult> result) noexcept {
    if (result) DiagnoseClosedExportResult(*result);
}

void DiscardWorkerResult(UINT message, LPARAM lParam) noexcept {
    switch (message) {
        case detail::kMessageAiOpenReady:
            delete reinterpret_cast<detail::AiOpenResult*>(lParam);
            break;
        case detail::kMessageAiPreviewReady:
            delete reinterpret_cast<detail::AiPreviewResult*>(lParam);
            break;
        case detail::kMessageAiIndexReady:
            delete reinterpret_cast<detail::AiIndexResult*>(lParam);
            break;
        case detail::kMessageAiTransformReady:
            delete reinterpret_cast<detail::AiTransformResult*>(lParam);
            break;
        default:
            break;
    }
}

void DrainPostedWorkerResults(HWND hwnd) {
    MSG msg{};
    auto* state = State(hwnd);
    while (PeekMessageW(&msg, hwnd, detail::kMessageAiOpenReady, detail::kMessageAiTransformReady, PM_REMOVE)) {
        if (msg.message == detail::kMessageAiExportReady) {
            auto result = state && state->exportMailbox
                ? state->exportMailbox->Take(ExportResultId(msg.lParam)) : nullptr;
            DiscardClosedExportResult(std::move(result));
        } else {
            DiscardWorkerResult(msg.message, msg.lParam);
        }
    }
}

void CloseAiExportTransport(
    const std::shared_ptr<detail::AiExportMailbox>& exportMailbox) noexcept {
    if (!exportMailbox) return;
    try {
        auto retained = exportMailbox->CloseAndTake();
        for (auto& entry : retained) DiscardClosedExportResult(std::move(entry.second));
    } catch (...) {
    }
}

void StopWorkerForClose(WorkspaceState& s) {
    StopExportCompletionTimer(s);
    auto worker = std::move(s.worker);
    if (worker) worker->DetachTarget();
    if (s.hwnd) DrainPostedWorkerResults(s.hwnd);
    if (!worker) return;

    // DetachTarget and the HWND drain are intentionally before the stopper is
    // registered. Producers may still finish native work, but they cannot
    // publish a new HWND result; export payloads remain in the open mailbox
    // until the stopper has joined.
    auto tracked = std::shared_ptr<AiTrackedStopper>();
    const auto closeSynchronously = [&]() noexcept {
        if (tracked && tracked->stopper.joinable()) tracked->stopper.join();
        if (tracked && tracked->worker) tracked->worker->Stop();
        if (!tracked && worker) worker->Stop();
        CloseAiExportTransport(s.exportMailbox);
    };
    try {
        tracked = std::make_shared<AiTrackedStopper>();
        tracked->worker = std::move(worker);
        tracked->exportMailbox = s.exportMailbox;
        tracked->stopper = std::thread([tracked] {
            if (tracked->worker) tracked->worker->Stop();
            tracked->finished.store(true, std::memory_order_release);
        });
        std::lock_guard<std::mutex> lock(g_aiTrackedStopperMutex);
        g_aiTrackedStoppers.push_back(std::move(tracked));
    } catch (...) {
        // Allocation/thread creation failure is rare, but it must not leave a
        // joinable worker or an open transport behind. The normal close path
        // remains non-blocking; this is the bounded ownership fallback.
        closeSynchronously();
    }
}

void HandleAiExportPayload(
    WorkspaceState& s, std::unique_ptr<detail::AiExportResult> result) {
    StopExportCompletionTimer(s);
    const std::uint64_t resultSession = result ? result->sessionGeneration : s.generation;
    const std::wstring receiveContext = AiMetricContextAppend(
        AiMetricContext(resultSession, L"receive_export"), s.generation);
    fasticc::ScopedPerformanceStage receiveTiming(
        fasticc::PerformanceStage::AiResultReceive, receiveContext);
    if (!result) {
        fasticc::PerformanceMetrics::Global().EmitEvent(
            fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_null");
        s.busy = false;
        SetStatus(s, L"导出结果消息无效；已完成文件保留，请检查目标文件夹");
        UpdateButtons(s);
        return;
    }
    if (result->sessionGeneration != s.generation) {
        fasticc::PerformanceMetrics::Global().EmitEvent(
            fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_stale");
        s.busy = false;
        UpdateButtons(s);
        return;
    }
    fasticc::PerformanceMetrics::Global().EmitEvent(
        fasticc::PerformanceStage::AiResultReceive, receiveContext,
        result->error.empty() ? L"success" : L"failure");
    s.busy = false;
    UpdateButtons(s);
    if (!result->error.empty()) {
        std::wstring status = result->error;
        if (!result->paths.empty()) {
            status += L" · 已保留已发布文件 " +
                std::to_wstring(result->paths.size()) + L" 个";
        }
        if (!result->warning.empty()) status += L" · " + result->warning;
        SetStatus(s, status);
        return;
    }
    if (result->photoshop) {
        auto request = std::make_unique<PhotoshopSendRequest>();
        request->generation = s.generation; request->sourcePath = s.path;
        request->tempDirectory = std::move(result->tempDirectory);
        request->paths = std::move(result->paths);
        if (!request->paths.empty() && PostMessageW(s.parent, kMessageAiSendToPhotoshop,
            static_cast<WPARAM>(s.generation), reinterpret_cast<LPARAM>(request.get()))) {
            request.release();
            SetStatus(s, result->warning.empty()
                ? L"已交给 Photoshop 启动链"
                : L"已交给 Photoshop 启动链 · " + result->warning);
        } else {
            std::wstring status = L"无法发送到 Photoshop；暂存目录已保留：" +
                request->tempDirectory;
            if (!result->warning.empty()) status += L" · " + result->warning;
            SetStatus(s, status);
        }
    } else {
        std::wstring status = L"已导出 " +
            std::to_wstring(result->paths.size()) + L" 个文件";
        if (!result->warning.empty()) status += L" · " + result->warning;
        SetStatus(s, status);
    }
}

void SetHoveredOwnerDrawButton(WorkspaceState& s, HWND button) noexcept;

void BeginAiExitAnimation(WorkspaceState& s) {
    if (s.closing || !s.hwnd || !IsWindow(s.hwnd)) return;

    const RECT currentRect = FitBitmapRect(s);
    const bool currentRectValid = currentRect.right > currentRect.left &&
        currentRect.bottom > currentRect.top;

    s.closing = true;
    s.exitAnimationActive = false;
    s.entryAnimationStartedAt = 0u;
    KillTimer(s.hwnd, kTimerEntryAnimation);
    KillTimer(s.hwnd, kTimerHiResPreview);
    KillTimer(s.hwnd, kTimerColorApply);
    KillTimer(s.hwnd, kTimerTreeFilter);
    KillTimer(s.hwnd, kTimerLogoLoading);
    s.colorApplyPending = false;
    s.panning = false;
    s.spaceDown = false;
    s.historyDividerDragging = false;
    if (s.transformDragKind != TransformDragKind::None) EndTransformDrag(s, false);
    if (GetCapture() == s.hwnd) ReleaseCapture();
    SetHoveredOwnerDrawButton(s, nullptr);
    EnumChildWindows(s.hwnd, [](HWND child, LPARAM) -> BOOL {
        ShowWindow(child, SW_HIDE);
        return TRUE;
    }, 0);

    // Detach the worker delivery target before the transition starts. The worker's stop
    // join remains on its reaper thread so the first reverse frame is not held
    // behind a native PDFium operation.
    StopWorkerForClose(s);

    if (!s.closeAnimate || !s.animateEntry || !s.hostImageRectValid ||
        !currentRectValid || s.preview.Empty()) {
        DestroyWindow(s.hwnd);
        return;
    }

    // The host image rectangle is in the parent-view coordinate space. Expand
    // the editor canvas before the first frame so its fixed rails cannot cover
    // the image while it contracts back toward the host rectangle.
    RECT fullClient{};
    GetClientRect(s.hwnd, &fullClient);
    s.canvasRect = fullClient;
    s.topPanelRect = RECT{};
    s.leftPanelRect = RECT{};
    s.rightPanelRect = RECT{};
    s.bottomPanelRect = RECT{};
    s.inspectorSplit = {};
    s.exitAnimationStartRect = currentRect;
    s.exitAnimationStartedAt = editorshell::MonotonicMillisecondsNow();
    s.exitAnimationActive = true;
    SetFocus(s.hwnd);
    SetTimer(s.hwnd, kTimerExitAnimation, 16, nullptr);
    InvalidateRect(s.hwnd, nullptr, FALSE);
}

void SetHoveredOwnerDrawButton(WorkspaceState& s, HWND button) noexcept {
    if (s.hoveredOwnerDrawButton == button) return;
    const HWND previous = s.hoveredOwnerDrawButton;
    s.hoveredOwnerDrawButton = button;
    if (previous && IsWindow(previous)) InvalidateRect(previous, nullptr, FALSE);
    if (button && IsWindow(button)) InvalidateRect(button, nullptr, FALSE);
}

LRESULT CALLBACK OwnerDrawButtonHoverSubclassProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    auto* s = State(GetParent(hwnd));
    if (s) {
        if ((message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK || message == WM_LBUTTONUP) &&
            s->popupToggleGuard.HandleButtonMouseMessage(hwnd, message)) {
            return 0;
        }
        switch (message) {
            case WM_MOUSEMOVE: {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                SetHoveredOwnerDrawButton(*s, hwnd);
                break;
            }
            case WM_MOUSELEAVE:
                if (s->hoveredOwnerDrawButton == hwnd) SetHoveredOwnerDrawButton(*s, nullptr);
                break;
            case WM_NCDESTROY:
                if (s->hoveredOwnerDrawButton == hwnd) SetHoveredOwnerDrawButton(*s, nullptr);
                RemoveWindowSubclass(hwnd, OwnerDrawButtonHoverSubclassProc, subclassId);
                break;
            default:
                break;
        }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void TrackOwnerDrawButton(WorkspaceState&, HWND button) noexcept {
    if (button) SetWindowSubclass(button, OwnerDrawButtonHoverSubclassProc,
                                  kOwnerDrawButtonHoverSubclassId, 0);
}

LRESULT CALLBACK ColorInputSubclassProc(
    HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR subclassId, DWORD_PTR) {
    auto* s = State(GetParent(hwnd));
    // Use the same native-control marker observed by ViewerApp's message
    // loop, so its IME bypass cannot be intercepted again by this subclass.
    if (message == WM_IME_STARTCOMPOSITION)
        SetPropW(hwnd, L"QiewerImeComposing", reinterpret_cast<HANDLE>(1));
    if (message == WM_IME_ENDCOMPOSITION || message == WM_NCDESTROY)
        RemovePropW(hwnd, L"QiewerImeComposing");
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE && s) {
        if (GetPropW(hwnd, L"QiewerImeComposing"))
            return DefSubclassProc(hwnd, message, wParam, lParam);
        // A native combo owns Escape while its list is open. Let the control
        // close that list first; the next Escape reaches the editor action.
        if (hwnd == s->colorFormatCombo &&
            SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != FALSE) {
            return DefSubclassProc(hwnd, message, wParam, lParam);
        }
        if (s->transformDragKind != TransformDragKind::None) {
            // Transformation capture remains higher priority than the color
            // editor, even if focus was moved to a native child.
            SendMessageW(s->hwnd, WM_KEYDOWN, wParam, lParam);
            return 0;
        }
        if (CancelPendingColorEdit(*s)) return 0;
        // Preserve the parent route (including transform-drag priority) for a
        // second Escape after the pending color transaction was cancelled.
        SendMessageW(s->hwnd, WM_KEYDOWN, wParam, lParam);
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ColorInputSubclassProc, subclassId);
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void CreateControls(WorkspaceState& s) {
    const HFONT font = UiFont(s);
    auto button = [&](int id, const wchar_t* text) {
        HWND h = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr);
        SetFont(h, font); TrackOwnerDrawButton(s, h); return h; };
    auto label = [&](int id, const wchar_t* text) {
        // Status is a multiline summary; SS_CENTERIMAGE would force a single line.
        const DWORD style = id == kIdStatus ? SS_LEFT :
            (id == kIdPage ? SS_CENTER | SS_CENTERIMAGE : SS_LEFT | SS_CENTERIMAGE);
        HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_NOPREFIX | style,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr); SetFont(h, font); return h; };
    auto slider = [&](int id, int lo, int hi, int pos) {
        HWND h = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr);
        SendMessageW(h, TBM_SETRANGE, TRUE, MAKELONG(lo, hi)); SendMessageW(h, TBM_SETPOS, TRUE, pos); return h; };
    auto edit = [&](int id) {
        HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr); SetFont(h, font); return h; };

    // Keep the full action names on the HWND for accessibility. The compact
    // rail paints the directional glyph through the shared Lucide renderer.
    s.prevButton = button(kIdPrevPage, L"上一页"); s.nextButton = button(kIdNextPage, L"下一页");
    s.pageLabel = label(kIdPage, L"画板"); s.adjustmentTitle = label(kIdAdjustmentTitle, L"选择 / 移动");
    s.selectToolButton = button(kIdSelectTool, L"选择 / 移动");
    s.colorToolButton = button(kIdColorTool, L"单色修改");
    s.clusterToolButton = button(kIdClusterTool, L"颜色簇");
    s.transformToolButton = button(kIdTransformTool, L"移动 / 缩放");
    SetWindowTextW(s.selectToolButton, L"选择");
    SetWindowTextW(s.colorToolButton, L"单色");
    SetWindowTextW(s.clusterToolButton, L"色簇");
    SetWindowTextW(s.transformToolButton, L"变换");

    s.elementsTitle = label(kIdElementsTitle, L"图层 / 分组");
    s.searchEdit = edit(kIdSearch);
    SendMessageW(s.searchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层 / 分组 / 颜色"));

    // Legacy adjustment controls are retained but hidden so existing saved/history
    // behavior is not silently removed while the AI editor moves to the PSD hierarchy.
    s.exposureLabel = label(0, L"曝光"); s.contrastLabel = label(0, L"对比");
    s.saturationLabel = label(0, L"饱和"); s.hueLabel = label(0, L"色相");
    s.exposure = slider(kIdExposure, -200, 200, 0); s.contrast = slider(kIdContrast, -100, 100, 0);
    s.saturation = slider(kIdSaturation, 0, 200, 100); s.hue = slider(kIdHue, -180, 180, 0);

    s.colorSwatchButton = button(kIdColorSwatch, L"选择颜色");
    s.colorValueEdit = edit(kIdColorValue);
    s.colorFormatCombo = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdColorFormat)), s.instance, nullptr); SetFont(s.colorFormatCombo, font);
    SetWindowSubclass(s.colorValueEdit, ColorInputSubclassProc, kColorInputSubclassId, 0);
    SetWindowSubclass(s.colorFormatCombo, ColorInputSubclassProc, kColorInputSubclassId, 0);
    for (const wchar_t* text : {L"HEX", L"RGB", L"HSL", L"HSV", L"CMYK*", L"Lab D65", L"OKLCH"})
        SendMessageW(s.colorFormatCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(s.colorFormatCombo, CB_SETCURSEL, 0, 0);
    s.opacityLabel = label(0, L"透明 100%");
    s.opacity = slider(kIdOpacity, 0, 100, 100);
    s.clusterLabel = label(kIdClusterLabel, L"范围 35");
    s.clusterRange = slider(kIdClusterRange, 0, 100, 35);
    s.resetButton = button(kIdReset, L"重置");

    s.tree = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
        TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_CHECKBOXES | TVS_FULLROWSELECT | TVS_INFOTIP,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTree)), s.instance, nullptr);
    SetFont(s.tree, font);
    TreeView_SetBkColor(s.tree, editorshell::kPanelColor);
    TreeView_SetTextColor(s.tree, editorshell::kTextColor);
    TreeView_SetItemHeight(s.tree, std::max(28, UiPx(s.hwnd, 36)));
    s.selectionCount = label(kIdSelectionCount, L"未选择");

    s.closeButton = button(kIdClose, L"退出"); s.undoButton = button(kIdUndo, L"撤回"); s.redoButton = button(kIdRedo, L"重做");
    s.fitViewButton = button(kIdFitView, L"内容居中");
    s.fitArtworkButton = button(kIdFitArtwork, L"适应内容");
    s.zoom100Button = button(kIdZoom100, L"100%");
    s.scaleCombo = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdScale)), s.instance, nullptr); SetFont(s.scaleCombo, font);
    for (const wchar_t* text : {L"导出 1×", L"导出 2×", L"导出 4×"}) SendMessageW(s.scaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(s.scaleCombo, CB_SETCURSEL, 0, 0);
    s.exportButton = button(kIdExport, L"导出选中");
    s.exportGroupChildrenButton = button(kIdExportGroupChildren, L"导出子项");
    s.photoshopButton = button(kIdPhotoshop, L"Photoshop");
    s.status = label(kIdStatus, L"正在解析 AI 元素…");
    ApplyWorkspaceFonts(s);
    UpdateClusterLabel(s);
    ApplyToolMode(s, ToolMode::SelectMove);
    UpdateButtons(s);
}

bool DrawOwnerButton(const WorkspaceState& s, DRAWITEMSTRUCT* dis) {
    if (!dis || dis->CtlType != ODT_BUTTON || !dis->hDC) return false;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const int id = GetDlgCtrlID(dis->hwndItem);
    const bool activeTool =
        (id == kIdSelectTool && s.toolMode == ToolMode::SelectMove) ||
        (id == kIdColorTool && s.toolMode == ToolMode::SingleColor) ||
        (id == kIdClusterTool && s.toolMode == ToolMode::ColorCluster) ||
        (id == kIdTransformTool && s.toolMode == ToolMode::Transform);
    RECT r = dis->rcItem;
    const bool hovered = !disabled &&
        (s.hoveredOwnerDrawButton == dis->hwndItem ||
         (dis->itemState & ODS_HOTLIGHT) != 0 || GetCapture() == dis->hwndItem);
    wchar_t caption[128]{};
    GetWindowTextW(dis->hwndItem, caption, static_cast<int>(std::size(caption)));
    const bool exitAction = wcsncmp(caption, L"退出", 2) == 0;
    const auto visual = editorshell::ResolveButtonVisual(
        !disabled, pressed, activeTool, hovered, exitAction);
    const int buttonRadius = std::max(4, UiPx(s.hwnd, 10));
    editorshell::DrawButtonFrame(dis->hDC, r, buttonRadius, visual);

    if (id == kIdColorSwatch && s.targetColor.valid) {
        RECT swatch = r;
        const int inset = std::max(3, UiPx(s.hwnd, 5));
        InflateRect(&swatch, -inset, -inset);
        HBRUSH brush = CreateSolidBrush(RGB(s.targetColor.r, s.targetColor.g, s.targetColor.b));
        const HGDIOBJ oldBrush = SelectObject(dis->hDC, brush);
        const HGDIOBJ oldPen = SelectObject(dis->hDC, GetStockObject(NULL_PEN));
        RoundRect(dis->hDC, swatch.left, swatch.top, swatch.right, swatch.bottom,
                  std::max(3, buttonRadius / 2), std::max(3, buttonRadius / 2));
        SelectObject(dis->hDC, oldPen);
        SelectObject(dis->hDC, oldBrush);
        DeleteObject(brush);
    }

    if (id == kIdColorSwatch && !s.targetColor.valid) {
        const int extent = UiPx(s.hwnd, 18);
        RECT glyph{(r.left+r.right-extent)/2, (r.top+r.bottom-extent)/2,
            (r.left+r.right+extent)/2, (r.top+r.bottom+extent)/2};
        editorshell::DrawToolGlyph(dis->hDC, glyph, visual.text, editorshell::ToolGlyph::Color);
    }
    if (id != kIdColorSwatch) {
        editorshell::ToolGlyph glyph = editorshell::ToolGlyph::Select;
        bool drawGlyph = true;
        switch (id) {
            case kIdSelectTool: glyph = editorshell::ToolGlyph::Select; break;
            case kIdColorTool: glyph = editorshell::ToolGlyph::Color; break;
            case kIdClusterTool: glyph = editorshell::ToolGlyph::Cluster; break;
            case kIdTransformTool: glyph = editorshell::ToolGlyph::Transform; break;
            case kIdUndo: glyph = editorshell::ToolGlyph::Undo; break;
            case kIdRedo: glyph = editorshell::ToolGlyph::Redo; break;
            case kIdMoreCommands: glyph = editorshell::ToolGlyph::Menu; break;
            case kIdClose: glyph = editorshell::ToolGlyph::Exit; break;
            case kIdPrevPage: glyph = editorshell::ToolGlyph::ChevronLeft; break;
            case kIdNextPage: glyph = editorshell::ToolGlyph::ChevronRight; break;
            default: drawGlyph = false; break;
        }
        if (drawGlyph) {
            const int glyphSize = UiPx(s.hwnd, (id == kIdPrevPage || id == kIdNextPage) ? 18 : editorshell::kToolGlyphExtent);
            RECT glyphRect{(r.left+r.right-glyphSize)/2,(r.top+r.bottom-glyphSize)/2,
                (r.left+r.right+glyphSize)/2,(r.top+r.bottom+glyphSize)/2};
            editorshell::DrawToolGlyph(dis->hDC,glyphRect,visual.text,glyph);
        }
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, visual.text);
        SelectObject(dis->hDC, UiFont(s));
        if (!drawGlyph) DrawTextW(dis->hDC, caption, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if ((dis->itemState & ODS_FOCUS) != 0 && !disabled) {
        RECT focus = r; const int focusInset = std::max(2, UiPx(s.hwnd, 4));
        InflateRect(&focus, -focusInset, -focusInset); DrawFocusRect(dis->hDC, &focus);
    }
    return true;
}

void ApplyWorkspaceFonts(WorkspaceState& s) {
    const HFONT font = UiFont(s);
    for (HWND h : {s.tree, s.closeButton, s.exportButton, s.photoshopButton, s.undoButton, s.redoButton,
                   s.prevButton, s.nextButton, s.scaleCombo, s.exposure, s.contrast, s.saturation, s.hue,
                   s.opacity, s.resetButton, s.status, s.pageLabel, s.adjustmentTitle, s.selectToolButton,
                   s.colorToolButton, s.clusterToolButton, s.transformToolButton, s.elementsTitle, s.searchEdit,
                   s.colorFormatCombo, s.colorValueEdit, s.colorSwatchButton, s.clusterRange, s.clusterLabel,
                   s.fitViewButton, s.fitArtworkButton, s.zoom100Button, s.exportGroupChildrenButton,
                   s.moreCommandsButton, s.selectionCount, s.exposureLabel, s.contrastLabel,
                   s.saturationLabel, s.hueLabel, s.opacityLabel}) SetFont(h, font);
    for (HWND title : {s.elementsTitle, s.adjustmentTitle}) SetFont(title, s.sectionFont ? s.sectionFont : font);
    const int margin = std::max(1, UiPx(s.hwnd, 6));
    for (HWND edit : {s.searchEdit, s.colorValueEdit})
        if (edit) SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
    if (s.tree) TreeView_SetItemHeight(s.tree, std::max(28, UiPx(s.hwnd, 36)));
}

RECT TreeExportRect(const WorkspaceState& s, HTREEITEM item) {
    RECT row{};
    if (!s.tree || !item || !TreeView_GetItemRect(s.tree, item, &row, FALSE)) return RECT{};
    RECT client{}; GetClientRect(s.tree, &client);
    const int size = std::max(22, UiPx(s.hwnd, 24));
    const int inset = std::max(3, UiPx(s.hwnd, 4));
    const int rowTop = static_cast<int>(row.top);
    const int rowHeight = static_cast<int>(row.bottom - row.top);
    const int topInset = PositiveInt((rowHeight - size) / 2);
    const int top = rowTop + topInset;
    return RECT{client.right - size - inset, top, client.right - inset, top + size};
}

bool TreeHighContrastEnabled() noexcept {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

void DrawTreeRowActions(const WorkspaceState& s, NMTVCUSTOMDRAW* draw) {
    if (!draw || !draw->nmcd.hdc) return;
    const auto item = reinterpret_cast<HTREEITEM>(draw->nmcd.dwItemSpec);
    const auto it = s.idByItem.find(item);
    if (it == s.idByItem.end()) return;
    const bool selected = std::find(s.selection.begin(), s.selection.end(), it->second) != s.selection.end();
    RECT action = TreeExportRect(s, item);
    if (action.right <= action.left || action.bottom <= action.top) return;
    // The export affordance is a real existing row action, not a text glyph.
    const bool highContrast = TreeHighContrastEnabled();
    const COLORREF background = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW) :
        (selected ? editorshell::kToolSelectedFill : editorshell::kPanelColor);
    const COLORREF ink = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT) :
        (selected ? editorshell::kToolSelectedText : editorshell::kTextPrimary);
    // Native tree labels can extend underneath the existing row-export action.
    // Ellipsize only the text rectangle; leave disclosure/checkbox hit areas intact.
    RECT labelRect{};
    if (TreeView_GetItemRect(s.tree, item, &labelRect, TRUE) &&
        labelRect.left < action.left && labelRect.right > action.left) {
        const auto* element = FindElement(s, it->second);
        if (element) {
            labelRect.right = action.left;
            const int saved = SaveDC(draw->nmcd.hdc);
            if (saved) {
                IntersectClipRect(draw->nmcd.hdc, labelRect.left, labelRect.top, labelRect.right, labelRect.bottom);
                HBRUSH labelBg = CreateSolidBrush(background);
                if (labelBg) { FillRect(draw->nmcd.hdc, &labelRect, labelBg); DeleteObject(labelBg); }
                SetBkMode(draw->nmcd.hdc, TRANSPARENT);
                SelectObject(draw->nmcd.hdc, UiFont(s));
                SetTextColor(draw->nmcd.hdc, ink);
                labelRect.right = std::max(labelRect.left, labelRect.right - UiPx(s.hwnd, 3));
                const auto label = TreeElementLabel(*element);
                DrawTextW(draw->nmcd.hdc, label.c_str(), -1, &labelRect,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if ((draw->nmcd.uItemState & CDIS_FOCUS) && GetFocus() == s.tree)
                    DrawFocusRect(draw->nmcd.hdc, &labelRect);
                RestoreDC(draw->nmcd.hdc, saved);
            }
        }
    }
    HBRUSH bg = CreateSolidBrush(background);
    FillRect(draw->nmcd.hdc, &action, bg); DeleteObject(bg);
    RECT glyph = action;
    const int pad = std::max(2, UiPx(s.hwnd, 4));
    InflateRect(&glyph, -pad, -pad);
    qiewer::lucide::Draw(draw->nmcd.hdc, glyph, qiewer::lucide::Icon::Download,
        highContrast ? ink : (selected ? editorshell::kToolSelectedText : editorshell::kNeutralIcon));
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* s = State(hwnd);
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* state = reinterpret_cast<WorkspaceState*>(create->lpCreateParams);
        state->hwnd = hwnd; SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        g_workspaceHwnd = hwnd;
        s = state;
    }
    if (!s) return DefWindowProcW(hwnd, message, wParam, lParam);
    if (s->closing && (message == detail::kMessageAiOpenReady ||
                       message == detail::kMessageAiPreviewReady ||
                       message == detail::kMessageAiExportReady ||
                       message == detail::kMessageAiIndexReady ||
                       message == detail::kMessageAiTransformReady)) {
        if (message == detail::kMessageAiExportReady) {
            auto result = s->exportMailbox
                ? s->exportMailbox->Take(ExportResultId(lParam)) : nullptr;
            DiscardClosedExportResult(std::move(result));
        } else {
            DiscardWorkerResult(message, lParam);
        }
        return 0;
    }
    if (s->closing && message != WM_PAINT && message != WM_ERASEBKGND &&
        message != WM_TIMER && message != WM_CLOSE && message != WM_DESTROY &&
        message != WM_NCDESTROY) {
        return 0;
    }
    switch (message) {
        case WM_CREATE:
            s->loadingStartedAt = GetTickCount64();
            s->loadingVectorOpenedAt = 0u;
            RecreateUiFont(*s);
            CreateControls(*s); Layout(*s);
            try {
                s->worker = std::make_unique<detail::AiElementWorker>(
                    hwnd, s->generation, s->exportMailbox);
                s->worker->Open(s->path, InitialPreviewEdge(*s));
                SetTimer(hwnd, kTimerLogoLoading, 60, nullptr);
            } catch (...) {
                SetStatus(*s, L"AI 元素后台线程启动失败");
                UpdateButtons(*s);
            }
            return 0;
        case WM_SIZE:
            Layout(*s);
            ScheduleHiResPreview(*s);
            return 0;
        case WM_SHOWWINDOW:
            if (wParam && !s->closing && !s->preview.Empty() && s->animateEntry && s->hostImageRectValid && !s->entryAnimationStartedAt) {
                s->entryAnimationStartedAt=editorshell::MonotonicMillisecondsNow(); SetTimer(hwnd,kTimerEntryAnimation,16,nullptr);
            }
            break;
        case WM_TIMER:
            if (wParam == kTimerExitAnimation) {
                if (!s->exitAnimationActive) {
                    KillTimer(hwnd, kTimerExitAnimation);
                    return 0;
                }
                if (editorshell::MonotonicMillisecondsNow() - s->exitAnimationStartedAt >= editorshell::kEntryAnimationDurationMs) {
                    KillTimer(hwnd, kTimerExitAnimation);
                    s->exitAnimationActive = false;
                    DestroyWindow(hwnd);
                    return 0;
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == kTimerExportCompletion) {
                if (s->worker && s->worker->ConsumeExportTerminalFallback()) {
                    HandleAiExportPayload(*s, nullptr);
                    return 0;
                }
                if (s->exportMailbox) {
                    if (auto result = s->exportMailbox->TakeOldest()) {
                        HandleAiExportPayload(*s, std::move(result));
                    }
                }
                return 0;
            }
            if (s->closing) return 0;
            if (wParam==kTimerEntryAnimation) {
                if (editorshell::MonotonicMillisecondsNow()-s->entryAnimationStartedAt>=editorshell::kEntryAnimationDurationMs)
                    KillTimer(hwnd,kTimerEntryAnimation);
                InvalidateCanvasOnly(*s); return 0;
            }
            if (wParam == kTimerHiResPreview) {
                KillTimer(hwnd, kTimerHiResPreview);
                RequestPreview(*s);
                return 0;
            }
            if (wParam == kTimerColorApply) {
                KillTimer(hwnd, kTimerColorApply);
                if (!s->colorApplyPending) return 0;
                s->colorApplyPending = false;
                ApplyColorFromControls(*s, true);
                return 0;
            }
            if (wParam == kTimerTreeFilter) {
                KillTimer(hwnd, kTimerTreeFilter);
                BuildTree(*s);
                return 0;
            }
            if (wParam == kTimerLogoLoading) {
                if (s->preview.Empty() && s->canvasError.empty()) {
                    if (s->openWatchdogExpired && s->loadingStartedAt != 0u &&
                        GetTickCount64() - s->loadingStartedAt >= 8000u)
                        s->openWatchdogExpired->store(true, std::memory_order_release);
                    InvalidateCanvasOnly(*s);
                } else KillTimer(hwnd, kTimerLogoLoading);
                return 0;
            }
            break;
#ifdef WM_DPICHANGED_AFTERPARENT
        case WM_DPICHANGED_AFTERPARENT:
            RecreateUiFont(*s);
            Layout(*s);
            InvalidateCanvasOnly(*s);
            return 0;
#endif
        case WM_ERASEBKGND: return 1;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, IsWindowEnabled(reinterpret_cast<HWND>(lParam)) ?
                editorshell::kTextPrimary : editorshell::kTextDisabled);
            SetBkColor(dc, editorshell::kSurfaceCard);
            return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            const HWND control = reinterpret_cast<HWND>(lParam);
            const bool secondary = control == s->status || control == s->selectionCount;
            SetTextColor(dc, IsWindowEnabled(control) ?
                (secondary ? editorshell::kTextSecondary : editorshell::kTextPrimary) : editorshell::kTextDisabled);
            if (control == s->searchEdit || control == s->colorValueEdit) {
                SetBkColor(dc, editorshell::kSurfaceCard);
                return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
            }
            SetBkColor(dc, editorshell::kPanelColor);
            SetBkMode(dc, TRANSPARENT);
            static HBRUSH panelBrush = CreateSolidBrush(editorshell::kPanelColor);
            return reinterpret_cast<LRESULT>(panelBrush);
        }
        case WM_DRAWITEM:
            if (DrawOwnerButton(*s, reinterpret_cast<DRAWITEMSTRUCT*>(lParam))) return TRUE;
            break;
        case WM_PAINT: { PAINTSTRUCT ps{}; HDC dc = BeginPaint(hwnd, &ps); Paint(*s, dc); EndPaint(hwnd, &ps); return 0; }
        case WM_MOUSEWHEEL: {
            POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &p);
            if (PtInRect(&s->inspectorSplit.history,p)) {
                const int maximum=std::max(0,UiPx(hwnd,static_cast<int>(s->history.size()+1)*30+8)-RectHeightInt(s->inspectorSplit.history));
                s->historyScroll=std::clamp(s->historyScroll-(GET_WHEEL_DELTA_WPARAM(wParam)>0?UiPx(hwnd,60):-UiPx(hwnd,60)),0,maximum);
                InvalidateRect(hwnd,&s->rightPanelRect,FALSE); return 0;
            }
            if (s->propertyScrollMaximum > 0 && PtInRect(&s->propertyViewportRect, p)) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                if (delta) {
                    const int steps = std::max(1, std::abs(delta) / WHEEL_DELTA);
                    s->propertyScroll += (delta > 0 ? -36 : 36) * steps;
                    Layout(*s);
                }
                return 0;
            }
            if (PointOverPanel(*s, p)) break;
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (delta) ZoomAt(*s, p, std::pow(1.12, static_cast<double>(delta) / WHEEL_DELTA));
            return 0;
        }
        case WM_MBUTTONDOWN: {
            POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PointOverPanel(*s, p)) break;
            s->panning = true; s->lastPanPoint = p; SetCapture(hwnd); return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&s->inspectorSplit.header,p)) {
                s->historyCollapsed=!s->historyCollapsed; Layout(*s); InvalidateRect(hwnd,&s->rightPanelRect,FALSE); return 0;
            }
            if (PtInRect(&s->inspectorSplit.divider,p)) {
                s->historyCollapsed=false; s->historyDividerDragging=true; SetCapture(hwnd); SetCursor(LoadCursorW(nullptr,IDC_SIZENS)); return 0;
            }
            if (PointOverPanel(*s,p)) break;
            if (s->spaceDown) {
                s->panning = true; s->lastPanPoint = p; SetCapture(hwnd); return 0;
            }
            if (s->toolMode == ToolMode::Transform) {
                const auto handle = TransformHandleAt(*s,p);
                if (handle != TransformDragKind::None && BeginTransformDrag(*s,p,handle)) return 0;
            }
            const auto id = HitTest(*s, p);
            if (id) {
                auto selected = s->selection;
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (ctrl || shift) {
                    const auto it = std::find(selected.begin(), selected.end(), id);
                    if (it == selected.end()) selected.push_back(id);
                    else if (ctrl) selected.erase(it);
                    SelectIds(*s, std::move(selected));
                } else {
                    const bool alreadySelected = std::find(selected.begin(),selected.end(),id) != selected.end();
                    if (!alreadySelected || selected.size()!=1) SelectIds(*s,{id});
                    if ((s->toolMode == ToolMode::SelectMove || s->toolMode == ToolMode::Transform) &&
                        BeginTransformDrag(*s,p,TransformDragKind::Move)) return 0;
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (s->historyDividerDragging) {
                s->historyHeight=std::max(0,MulDiv(s->rightPanelRect.bottom-GET_Y_LPARAM(lParam),96,static_cast<int>(WorkspaceDpi(hwnd)))-editorshell::kHistoryHeaderHeight-editorshell::kHistoryDividerHeight);
                Layout(*s); InvalidateRect(hwnd,&s->rightPanelRect,FALSE); return 0;
            }
            const POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (s->transformDragKind != TransformDragKind::None) {
                UpdateTransformDrag(*s,p);
                return 0;
            }
            if (s->panning) {
                s->viewPanX += p.x - s->lastPanPoint.x;
                s->viewPanY += p.y - s->lastPanPoint.y;
                s->lastPanPoint = p;
                InvalidateCanvasOnly(*s);
                ScheduleHiResPreview(*s);
                return 0;
            }
            if (s->toolMode == ToolMode::Transform) {
                const auto handle=TransformHandleAt(*s,p);
                if (handle==TransformDragKind::ScaleTopLeft || handle==TransformDragKind::ScaleBottomRight)
                    SetCursor(LoadCursorW(nullptr,IDC_SIZENWSE));
                else if (handle==TransformDragKind::ScaleTopRight || handle==TransformDragKind::ScaleBottomLeft)
                    SetCursor(LoadCursorW(nullptr,IDC_SIZENESW));
            }
            break;
        }
        case WM_MBUTTONUP:
            if (s->panning) {
                s->panning = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            break;
        case WM_LBUTTONUP:
            if (s->historyDividerDragging) {
                s->historyDividerDragging=false; if (GetCapture()==hwnd) ReleaseCapture(); SetCursor(LoadCursorW(nullptr,IDC_ARROW)); return 0;
            }
            if (s->transformDragKind != TransformDragKind::None) {
                UpdateTransformDrag(*s,POINT{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)});
                EndTransformDrag(*s,true);
                return 0;
            }
            if (s->panning) {
                s->panning = false;
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            s->historyDividerDragging=false;
            if (s->transformDragKind != TransformDragKind::None) {
                EndTransformDrag(*s,false);
                return 0;
            }
            if (s->panning) s->panning=false;
            break;
        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (hdr && hdr->code == NM_CUSTOMDRAW &&
                (hdr->hwndFrom == s->opacity || hdr->hwndFrom == s->clusterRange))
                return editorshell::DrawPropertyTrackbar(reinterpret_cast<NMCUSTOMDRAW*>(lParam), WorkspaceDpi(hwnd));
            if (!hdr || hdr->hwndFrom != s->tree) break;
            if (hdr->code == NM_CUSTOMDRAW) {
                auto* draw = reinterpret_cast<NMTVCUSTOMDRAW*>(lParam);
                if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    const auto item = reinterpret_cast<HTREEITEM>(draw->nmcd.dwItemSpec);
                    const auto it = s->idByItem.find(item);
                    if (it != s->idByItem.end() &&
                        std::find(s->selection.begin(), s->selection.end(), it->second) != s->selection.end()) {
                        const bool highContrast = TreeHighContrastEnabled();
                        draw->clrTextBk = highContrast ? GetSysColor(COLOR_HIGHLIGHT) : editorshell::kToolSelectedFill;
                        draw->clrText = highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : editorshell::kToolSelectedText;
                    }
                    else if (TreeHighContrastEnabled()) {
                        draw->clrTextBk = GetSysColor(COLOR_WINDOW);
                        draw->clrText = GetSysColor(COLOR_WINDOWTEXT);
                    }
                    return CDRF_NOTIFYPOSTPAINT;
                }
                if (draw->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT) {
                    DrawTreeRowActions(*s, draw);
                    return CDRF_DODEFAULT;
                }
            }
            if (hdr->code == TVN_GETINFOTIPW) {
                auto* tip = reinterpret_cast<NMTVGETINFOTIPW*>(lParam);
                const auto found = s->idByItem.find(tip->hItem);
                if (tip->pszText && tip->cchTextMax > 0 && found != s->idByItem.end()) {
                    if (const auto* element = FindElement(*s, found->second)) {
                        const auto label = TreeElementLabel(*element);
                        lstrcpynW(tip->pszText, label.c_str(), tip->cchTextMax);
                    }
                }
                return 0;
            }
            if (hdr->code == TVN_ITEMEXPANDINGW) {
                auto* expand=reinterpret_cast<NMTREEVIEWW*>(lParam);
                if (expand && (expand->action & TVE_EXPAND) != 0 && !s->treeFilterActive) {
                    const auto found=s->idByItem.find(expand->itemNew.hItem);
                    if (found!=s->idByItem.end())
                        MaterializeTreeChildren(*s,found->second,expand->itemNew.hItem);
                }
            }
            if (hdr->code == TVN_SELCHANGINGW) {
                DWORD pos = GetMessagePos();
                POINT pt{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
                ScreenToClient(s->tree, &pt);
                TVHITTESTINFO hit{}; hit.pt = pt; TreeView_HitTest(s->tree, &hit);
                if (hit.hItem) {
                    const RECT exportRect = TreeExportRect(*s, hit.hItem);
                    if (PtInRect(&exportRect, pt) || (hit.flags & TVHT_ONITEMSTATEICON)) return TRUE;
                }
            }
            if (hdr->code == TVN_SELCHANGEDW) {
                if (s->syncingTreeSelection) return 0;
                auto* change = reinterpret_cast<NMTREEVIEWW*>(lParam);
                const auto found = s->idByItem.find(change->itemNew.hItem);
                if (found != s->idByItem.end()) {
                    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    if (shift && s->selectionAnchorId) {
                        const auto anchorIt = s->itemById.find(s->selectionAnchorId);
                        if (anchorIt != s->itemById.end()) {
                            auto range = VisibleTreeRange(*s, anchorIt->second, change->itemNew.hItem);
                            if (ctrl) {
                                auto ids = s->selection;
                                for (const auto id : range)
                                    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
                                SelectIds(*s, std::move(ids));
                            } else SelectIds(*s, std::move(range));
                            return 0;
                        }
                    }
                    if (ctrl) {
                        auto ids = s->selection;
                        const auto current = std::find(ids.begin(), ids.end(), found->second);
                        if (current == ids.end()) ids.push_back(found->second);
                        else ids.erase(current);
                        SelectIds(*s, std::move(ids));
                    } else SelectIds(*s, {found->second});
                }
                return 0;
            }
            if (hdr->code == NM_CLICK) {
                DWORD pos = GetMessagePos();
                POINT pt{GET_X_LPARAM(pos), GET_Y_LPARAM(pos)};
                ScreenToClient(s->tree, &pt);
                TVHITTESTINFO hit{}; hit.pt = pt; TreeView_HitTest(s->tree, &hit);
                if (hit.hItem) {
                    const RECT exportRect = TreeExportRect(*s, hit.hItem);
                    if (PtInRect(&exportRect, pt)) {
                        const auto found = s->idByItem.find(hit.hItem);
                        if (found != s->idByItem.end()) {
                            // The row action always means "export this row". Multi-selection is
                            // exported only from the dedicated bottom action.
                            BeginExportIds(*s, {found->second});
                        }
                        return 0;
                    }
                    if (hit.flags & TVHT_ONITEMSTATEICON) {
                        ToggleTreeVisibility(*s, hit.hItem);
                        return 0;
                    }
                }
            }
            break;
        }
        case WM_HSCROLL: {
            const HWND source = reinterpret_cast<HWND>(lParam);
            if (source == s->clusterRange) {
                UpdateClusterLabel(*s);
                if (s->toolMode == ToolMode::ColorCluster && s->targetColor.valid) {
                    const int code=LOWORD(wParam);
                    // Re-evaluate from the fixed cluster source snapshot when the
                    // user releases the range thumb. Narrowing the range therefore
                    // restores elements that are no longer members instead of
                    // leaving stale recolors behind.
                    if (code==TB_ENDTRACK || code==TB_THUMBPOSITION)
                        ApplyTargetColor(*s,s->targetColor,true);
                }
                return 0;
            }
            if (source == s->opacity) {
                const int percent = static_cast<int>(SendMessageW(s->opacity, TBM_GETPOS, 0, 0));
                if (s->opacityLabel) SetWindowTextW(s->opacityLabel,
                    (L"透明 " + std::to_wstring(percent) + L"%").c_str());
                if (!s->syncingControls && (s->toolMode == ToolMode::SingleColor || s->toolMode == ToolMode::ColorCluster)) {
                    KillTimer(hwnd, kTimerColorApply);
                    s->colorApplyPending = true;
                    SetTimer(hwnd, kTimerColorApply, 120, nullptr);
                }
                return 0;
            }
            if (source == s->exposure || source == s->contrast || source == s->saturation || source == s->hue) {
                if (!s->syncingControls && s->selection.size() == 1) {
                    if (!s->adjustmentDragStart || s->adjustmentDragId != s->selection.front()) {
                        if (const auto* e = FindElement(*s, s->selection.front())) {
                            s->adjustmentDragStart = e->adjustment;
                            s->adjustmentDragId = e->id;
                        }
                    }
                    ApplyAdjustmentFromControls(*s, false);
                    const int code = LOWORD(wParam);
                    if ((code == TB_ENDTRACK || code == TB_THUMBPOSITION) && s->adjustmentDragStart) {
                        if (const auto* e = FindElement(*s, s->adjustmentDragId)) {
                            const auto& before = *s->adjustmentDragStart;
                            const auto& after = e->adjustment;
                            if (before.exposure != after.exposure || before.contrast != after.contrast ||
                                before.saturation != after.saturation || before.hueDegrees != after.hueDegrees ||
                                before.opacity != after.opacity) {
                                HistoryEntry entry; entry.kind = HistoryEntry::Kind::Adjustment;
                                entry.pageIndex = s->pageIndex; entry.id = e->id;
                                entry.beforeAdjustment = before; entry.afterAdjustment = after; PushHistory(*s, entry);
                            }
                        }
                        s->adjustmentDragStart.reset(); s->adjustmentDragId = 0;
                    }
                }
                return 0;
            }
            break;
        }
        case WM_VSCROLL: {
            if (reinterpret_cast<HWND>(lParam) != s->propertyScrollBar) break;
            const int code = LOWORD(wParam);
            SCROLLINFO info{sizeof(SCROLLINFO), SIF_TRACKPOS}; GetScrollInfo(s->propertyScrollBar, SB_CTL, &info);
            if (code == SB_THUMBTRACK || code == SB_THUMBPOSITION) s->propertyScroll = info.nTrackPos;
            else if (code == SB_LINEUP) s->propertyScroll -= 36;
            else if (code == SB_LINEDOWN) s->propertyScroll += 36;
            else if (code == SB_PAGEUP) s->propertyScroll -= 120;
            else if (code == SB_PAGEDOWN) s->propertyScroll += 120;
            else if (code == SB_TOP) s->propertyScroll = 0;
            else if (code == SB_BOTTOM) s->propertyScroll = s->propertyScrollMaximum;
            Layout(*s); return 0;
        }
        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            const int notification = HIWORD(wParam);
            switch (id) {
                case kIdMoreCommands: {
                    HMENU menu=CreatePopupMenu(), file=CreatePopupMenu(), edit=CreatePopupMenu(), view=CreatePopupMenu();
                    if (!menu||!file||!edit||!view) {
                        for (HMENU h : {menu,file,edit,view}) if (h) DestroyMenu(h); return 0;
                    }
                    const auto add=[](HMENU m,HWND control) {
                        wchar_t caption[128]{};GetWindowTextW(control,caption,128);
                        AppendMenuW(m,MF_STRING|(IsWindowEnabled(control)?0:MF_GRAYED),GetDlgCtrlID(control),caption);
                    };
                    for (HWND h : {s->exportButton,s->exportGroupChildrenButton,s->photoshopButton}) add(file,h);
                    AppendMenuW(file,MF_SEPARATOR,0,nullptr);add(file,s->closeButton);
                    for (HWND h : {s->undoButton,s->redoButton}) add(edit,h);
                    for (HWND h : {s->fitViewButton,s->fitArtworkButton,s->zoom100Button}) add(view,h);
                    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(file),L"文件");
                    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(edit),L"编辑");
                    AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(view),L"视图");
                    RECT r{};GetWindowRect(s->moreCommandsButton,&r);
                    const UINT command=fasticc::TrackTogglePopupMenuEx(
                        menu, 0u, r.right, r.top, hwnd, s->moreCommandsButton, s->popupToggleGuard);
                    DestroyMenu(menu);if (command) SendMessageW(hwnd,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);return 0;
                }
                case kIdClose: SendMessageW(hwnd,WM_CLOSE,0,0);return 0;
                case kIdExport: BeginExport(*s); return 0;
                case kIdExportGroupChildren: BeginExportGroupChildren(*s); return 0;
                case kIdPhotoshop: BeginPhotoshop(*s); return 0;
                case kIdUndo: Undo(*s); return 0;
                case kIdRedo: Redo(*s); return 0;
                case kIdPrevPage: ChangePage(*s, -1); return 0;
                case kIdNextPage: ChangePage(*s, 1); return 0;
                case kIdFitView: FitArtboard(*s); return 0;
                case kIdFitArtwork: FitArtwork(*s); return 0;
                case kIdZoom100: Zoom100(*s); return 0;
                case kIdSelectTool:
                    SwitchToolMode(*s, ToolMode::SelectMove); return 0;
                case kIdColorTool:
                    SwitchToolMode(*s, ToolMode::SingleColor); return 0;
                case kIdClusterTool:
                    SwitchToolMode(*s, ToolMode::ColorCluster); return 0;
                case kIdTransformTool:
                    SwitchToolMode(*s, ToolMode::Transform); return 0;
                case kIdColorSwatch:
                    ChooseTargetColor(*s); return 0;
                case kIdReset:
                    ResetSelectedColors(*s); return 0;
                case kIdSearch:
                    if (notification == EN_CHANGE) {
                        KillTimer(hwnd, kTimerTreeFilter);
                        SetTimer(hwnd, kTimerTreeFilter, 120, nullptr);
                    }
                    return 0;
                case kIdColorFormat:
                    if (notification == CBN_SELCHANGE && s->targetColor.valid) {
                        FlushPendingColorEdit(*s);
                        s->syncingColorText = true;
                        s->colorInputFormat = CurrentColorFormat(*s);
                        const std::wstring text = FormatColor(s->targetColor, s->colorInputFormat);
                        SetWindowTextW(s->colorValueEdit, text.c_str());
                        s->syncingColorText = false;
                    }
                    return 0;
                case kIdColorValue:
                    if (notification == EN_CHANGE && !s->syncingColorText &&
                        (s->toolMode == ToolMode::SingleColor || s->toolMode == ToolMode::ColorCluster)) {
                        KillTimer(hwnd, kTimerColorApply);
                        s->colorApplyPending = true;
                        SetTimer(hwnd, kTimerColorApply, 180, nullptr);
                    }
                    return 0;
            }
            break;
        }
        case detail::kMessageAiOpenReady: {
            std::unique_ptr<detail::AiOpenResult> result(reinterpret_cast<detail::AiOpenResult*>(lParam));
            const std::uint64_t resultSession = result ? result->sessionGeneration : s->generation;
            const std::wstring receiveContext = AiMetricContextAppend(
                AiMetricContext(resultSession, L"receive_open", 0, 0,
                    result ? result->snapshot.pages.size() : 0,
                    result ? result->preview.width : 0, result ? result->preview.height : 0,
                    result ? AiSnapshotElementCount(result->snapshot) : 0),
                s->generation);
            fasticc::ScopedPerformanceStage receiveTiming(
                fasticc::PerformanceStage::AiResultReceive, receiveContext);
            if (!result) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_null");
                return 0;
            }
            if (result->sessionGeneration != s->generation) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_stale");
                return 0;
            }
            if (s->openWatchdogExpired)
                s->openWatchdogExpired->store(false, std::memory_order_release);
            if (!result->error.empty() || result->snapshot.pages.empty()) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"failure");
                s->opened = false;
                s->indexingElements = false;
                KillTimer(hwnd, kTimerLogoLoading);
                s->canvasError = result->error.empty() ? L"AI 元素解析失败" : result->error;
                SetStatus(*s, s->canvasError); UpdateButtons(*s);
                if (!s->preview.Empty() && s->animateEntry && s->hostImageRectValid && !s->entryAnimationStartedAt) {
                s->entryAnimationStartedAt=editorshell::MonotonicMillisecondsNow();SetTimer(hwnd,kTimerEntryAnimation,16,nullptr);
            }
            InvalidateRect(hwnd, nullptr, FALSE); return 0;
            }
            fasticc::PerformanceMetrics::Global().EmitEvent(
                fasticc::PerformanceStage::AiResultReceive, receiveContext, L"success");
            s->canvasError.clear();
            if (!result->preview.Empty()) CompositePreviewOntoEditorBackground(result->preview);
            s->snapshot = std::move(result->snapshot); s->preview = std::move(result->preview);
            s->d2dPreviewDirty = true;
            s->previewIsEmbeddedFallback = result->previewIsEmbeddedFallback;
            s->detailPreview = {};
            s->d2dDetailDirty = true;
            s->detailPagePixelWidth = s->detailPagePixelHeight = 0;
            s->detailViewX = s->detailViewY = s->detailViewWidth = s->detailViewHeight = 0;
            RebuildElementIndex(*s);
            s->supportsIsolation = s->snapshot.supportsIsolation && !s->previewIsEmbeddedFallback;
            s->supportsFillColorEditing = s->snapshot.supportsFillColorEditing && !s->previewIsEmbeddedFallback;
            s->supportsTransform = s->snapshot.supportsTransform && !s->previewIsEmbeddedFallback;
            s->opened = true; s->pageIndex = 0;
            if (s->loadingVectorOpenedAt == 0u) s->loadingVectorOpenedAt = GetTickCount64();
            BuildTree(*s); SyncAdjustmentControls(*s); UpdateClusterLabel(*s);
            if (s->previewIsEmbeddedFallback) {
                s->viewZoom = 1.0;
                s->viewPanX = s->viewPanY = 0;
            } else {
                ChooseInitialView(*s);
            }
            if (s->previewIsEmbeddedFallback)
                SetStatus(*s, L"此 AI 的 PDF 页面没有可枚举矢量对象 · 已显示内嵌预览，编辑功能不可用");
            else if (s->preview.Empty()) {
                SetStatus(*s, L"AI 矢量源已打开 · 正在渲染画板");
                RequestPreview(*s);
            }
            else if (s->supportsIsolation && s->supportsFillColorEditing && s->supportsTransform)
                SetStatus(*s, L"AI 元素已就绪 · 支持改色 / 移动缩放 · 源文件不会被修改");
            else if (s->supportsIsolation && s->supportsFillColorEditing)
                SetStatus(*s, L"AI 元素已就绪 · 支持精确填充色编辑 · 当前 PDFium 不支持对象变换");
            else if (s->supportsIsolation)
                SetStatus(*s, L"AI 元素已就绪 · 当前 PDFium 不提供精确填充色写入");
            else
                SetStatus(*s, L"已读取元素；当前 PDFium 不支持元素隔离导出");
            return 0;
        }
        case detail::kMessageAiPreviewReady: {
            std::unique_ptr<detail::AiPreviewResult> result(reinterpret_cast<detail::AiPreviewResult*>(lParam));
            const std::uint64_t resultSession = result ? result->sessionGeneration : s->generation;
            const std::uint64_t resultRender = result ? result->renderGeneration : s->previewGeneration;
            const std::uint32_t resultPage = result ? result->pageIndex : s->pageIndex;
            const std::wstring receiveContext = AiMetricContextAppend(
                AiMetricContext(resultSession, L"receive_preview", resultRender, resultPage, 0,
                    result ? result->pagePixelWidth : 0, result ? result->pagePixelHeight : 0, 0, 0,
                    result ? result->viewX : 0, result ? result->viewY : 0,
                    result ? result->viewWidth : 0, result ? result->viewHeight : 0),
                s->generation, s->pageIndex, true, s->previewGeneration, true);
            fasticc::ScopedPerformanceStage receiveTiming(
                fasticc::PerformanceStage::AiResultReceive, receiveContext);
            if (!result) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_null");
                return 0;
            }
            if (result->sessionGeneration != s->generation || result->pageIndex != s->pageIndex ||
                result->renderGeneration != s->previewGeneration) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_stale");
                return 0;
            }
            fasticc::PerformanceMetrics::Global().EmitEvent(
                fasticc::PerformanceStage::AiResultReceive, receiveContext,
                !result->preview.Empty() && result->error.empty() ? L"success" : L"failure");
            if (!result->preview.Empty()) {
                KillTimer(hwnd, kTimerLogoLoading);
                s->canvasError.clear();
                CompositePreviewOntoEditorBackground(result->preview);
                if (s->preview.Empty()) {
                    // The first viewport render becomes the stable base image.
                    // At the initial fit it covers the complete workspace; later
                    // zoom renders can therefore layer detail over it normally.
                    s->preview = std::move(result->preview);
                    s->d2dPreviewDirty = true;
                    s->detailPreview = {};
                    s->d2dDetailDirty = true;
                    s->detailPagePixelWidth = s->detailPagePixelHeight = 0;
                    s->detailViewX = s->detailViewY = 0;
                    s->detailViewWidth = s->detailViewHeight = 0;
                } else {
                    s->detailPreview = std::move(result->preview);
                    s->d2dDetailDirty = true;
                    s->detailPagePixelWidth = result->pagePixelWidth;
                    s->detailPagePixelHeight = result->pagePixelHeight;
                    s->detailViewX = result->viewX;
                    s->detailViewY = result->viewY;
                    s->detailViewWidth = result->viewWidth;
                    s->detailViewHeight = result->viewHeight;
                }
                if (s->indexingElements)
                    SetStatus(*s, L"AI 矢量内容已就绪 · 正在建立元素索引…");
                else if (s->supportsIsolation && s->supportsFillColorEditing && s->supportsTransform)
                    SetStatus(*s, L"AI 元素已就绪 · 支持改色 / 移动缩放 · 源文件不会被修改");
                else
                    SetStatus(*s, L"AI 元素已就绪");
            }
            if (!result->error.empty()) {
                SetStatus(*s, result->error);
                if (s->preview.Empty()) s->canvasError = result->error;
            }
            if (!s->preview.Empty() && s->animateEntry && s->hostImageRectValid && !s->entryAnimationStartedAt) {
                s->entryAnimationStartedAt=editorshell::MonotonicMillisecondsNow();SetTimer(hwnd,kTimerEntryAnimation,16,nullptr);
            }
            InvalidateCanvasOnly(*s); return 0;
        }
        case detail::kMessageAiIndexReady: {
            std::unique_ptr<detail::AiIndexResult> result(reinterpret_cast<detail::AiIndexResult*>(lParam));
            const std::uint64_t resultSession = result ? result->sessionGeneration : s->generation;
            const std::wstring receiveContext = AiMetricContextAppend(
                AiMetricContext(resultSession, L"receive_index", 0, s->pageIndex,
                    result ? result->snapshot.pages.size() : 0, 0, 0,
                    result ? AiSnapshotElementCount(result->snapshot) : 0),
                s->generation, s->pageIndex, true);
            fasticc::ScopedPerformanceStage receiveTiming(
                fasticc::PerformanceStage::AiResultReceive, receiveContext);
            if (!result) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_null");
                return 0;
            }
            if (result->sessionGeneration != s->generation) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_stale");
                return 0;
            }
            s->indexingElements = false;
            if (!result->document || !result->error.empty()) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"failure");
                const std::wstring reason = result->error.empty() ? L"未知错误" : result->error;
                SetStatus(*s, L"矢量画面可继续缩放 · 元素索引失败：" + reason);
                UpdateButtons(*s);
                return 0;
            }
            fasticc::PerformanceMetrics::Global().EmitEvent(
                fasticc::PerformanceStage::AiResultReceive, receiveContext, L"success");
            if (s->worker) s->worker->AdoptIndexedDocument(std::move(result->document));
            s->snapshot = std::move(result->snapshot);
            RebuildElementIndex(*s);
            s->supportsIsolation = s->snapshot.supportsIsolation;
            s->supportsFillColorEditing = s->snapshot.supportsFillColorEditing;
            s->supportsTransform = s->snapshot.supportsTransform;
            BuildTree(*s);
            SyncAdjustmentControls(*s);
            UpdateClusterLabel(*s);
            ChooseInitialView(*s);
            if (CurrentPage(*s) && CurrentPage(*s)->elements.empty())
                SetStatus(*s, L"AI 矢量内容已就绪 · 此画板没有可编辑元素");
            else if (s->supportsIsolation && s->supportsFillColorEditing && s->supportsTransform)
                SetStatus(*s, L"AI 元素已就绪 · 支持改色 / 移动缩放 · 源文件不会被修改");
            else
                SetStatus(*s, L"AI 元素索引已就绪");
            UpdateButtons(*s);
            InvalidateCanvasOnly(*s);
            return 0;
        }
        case detail::kMessageAiExportReady: {
            const auto id = ExportResultId(lParam);
            if (id == 0u) {
                HandleAiExportPayload(*s, nullptr);
                return 0;
            }
            auto result = s->exportMailbox ? s->exportMailbox->Take(id) : nullptr;
            if (!result) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive,
                    AiMetricContext(s->generation, L"receive_export"), L"discard_duplicate");
                return 0;
            }
            HandleAiExportPayload(*s, std::move(result));
            return 0;
        }
        case detail::kMessageAiTransformReady: {
            std::unique_ptr<detail::AiTransformResult> result(reinterpret_cast<detail::AiTransformResult*>(lParam));
            const std::uint64_t resultSession = result ? result->sessionGeneration : s->generation;
            const std::uint32_t resultPage = result ? result->pageIndex : s->pageIndex;
            const std::uint64_t pendingTransaction = s->pendingTransformTransaction
                ? s->pendingTransformTransaction->transactionGeneration : 0;
            const std::wstring receiveContext = AiMetricContextAppend(
                AiMetricContext(resultSession, L"receive_transform", 0, resultPage,
                    0, 0, 0, result ? result->roots.size() : 0),
                s->generation, s->pageIndex, true, 0, false,
                result ? result->transactionGeneration : 0, pendingTransaction, true);
            fasticc::ScopedPerformanceStage receiveTiming(
                fasticc::PerformanceStage::AiResultReceive, receiveContext);
            if (!result) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_null");
                return 0;
            }
            if (result->sessionGeneration != s->generation) {
                fasticc::PerformanceMetrics::Global().EmitEvent(
                    fasticc::PerformanceStage::AiResultReceive, receiveContext, L"discard_stale");
                return 0;
            }
            fasticc::PerformanceMetrics::Global().EmitEvent(
                fasticc::PerformanceStage::AiResultReceive, receiveContext,
                result->success ? L"success" : L"failure");
            HandleTransformResult(*s, *result);
            return 0;
        }
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_F1 && !ctrl && GetFocus() == hwnd && !GetCapture()) {
                MessageBoxW(hwnd,
                    L"AI 元素编辑\nV 选择/移动；C 单色选择；Shift+C 颜色簇；T 变换；按住 Space 漫游。\nCtrl+Z 撤销；Ctrl+Y 或 Ctrl+Shift+Z 重做；Ctrl+0 适应窗口；Ctrl+1 实际大小。\n使用面板切换页码与导出比例。Esc 取消当前拖动或按未保存保护流程关闭。文本框中的输入由原生控件处理。",
                    L"AI 帮助", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (wParam == VK_SPACE) { s->spaceDown = true; return 0; }
            if (!ctrl && (s->toolMode == ToolMode::SelectMove || s->toolMode == ToolMode::Transform) &&
                !s->selection.empty()) {
                const double step = shift ? 10.0 : 1.0;
                if (wParam == VK_LEFT)  { NudgeSelection(*s,-step,0.0); return 0; }
                if (wParam == VK_RIGHT) { NudgeSelection(*s, step,0.0); return 0; }
                if (wParam == VK_UP)    { NudgeSelection(*s,0.0, step); return 0; }
                if (wParam == VK_DOWN)  { NudgeSelection(*s,0.0,-step); return 0; }
            }
            if (ctrl && ((shift && wParam == 'Z') || wParam == 'Y')) { Redo(*s); return 0; }
            if (ctrl && wParam == 'Z') { Undo(*s); return 0; }
            if (ctrl && (wParam == '0' || wParam == VK_NUMPAD0)) { FitView(*s); return 0; }
            if (ctrl && (wParam == '1' || wParam == VK_NUMPAD1)) { Zoom100(*s); return 0; }
            if (!ctrl && wParam == 'V') { SwitchToolMode(*s, ToolMode::SelectMove); return 0; }
            if (!ctrl && wParam == 'C') { SwitchToolMode(*s, shift ? ToolMode::ColorCluster : ToolMode::SingleColor); return 0; }
            if (!ctrl && wParam == 'T') { SwitchToolMode(*s, ToolMode::Transform); return 0; }
            if (wParam == VK_ESCAPE) {
                if (s->transformDragKind != TransformDragKind::None) { EndTransformDrag(*s,false); return 0; }
                if (CancelPendingColorEdit(*s)) return 0;
                SendMessageW(hwnd,WM_CLOSE,0,0); return 0;
            }
            break;
        }
        case WM_KEYUP:
            if (wParam == VK_SPACE) { s->spaceDown = false; return 0; }
            break;
        case WM_KILLFOCUS:
            // KeyUp is not guaranteed when the user Alt-Tabs or focus moves to a
            // native child control. Never leave the canvas in a synthetic
            // "Space is held" state after focus loss.
            s->spaceDown = false;
            if (s->transformDragKind != TransformDragKind::None) EndTransformDrag(*s, false);
            if (s->panning) {
                s->panning = false;
                if (GetCapture() == hwnd) ReleaseCapture();
            }
            break;
        case WM_CLOSE:
            if (s->closing) return 0;
            if (s->forceClose) { DestroyWindow(hwnd); return 0; }
            if (s->busy) { SetStatus(*s,L"当前操作尚未完成，请稍后退出。"); return 0; }
            FlushPendingColorEdit(*s);
            if (s->historyCursor>0 && MessageBoxW(hwnd,
                L"当前 AI 有尚未保存的编辑操作。退出将放弃这些操作。\n\n如需保留结果，请先取消并导出所需元素。\n确定：放弃并退出；取消：继续编辑。",
                L"退出 AI 编辑",MB_OKCANCEL|MB_ICONWARNING|MB_DEFBUTTON2)!=IDOK) return 0;
            BeginAiExitAnimation(*s);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kTimerEntryAnimation);
            KillTimer(hwnd, kTimerExitAnimation);
            KillTimer(hwnd, kTimerHiResPreview);
            KillTimer(hwnd, kTimerColorApply);
            KillTimer(hwnd, kTimerTreeFilter);
            KillTimer(hwnd, kTimerLogoLoading);
            ReleaseD2DResources(*s);
            ReleasePaintBackbuffer(*s);
            if (s->transformDragKind != TransformDragKind::None) EndTransformDrag(*s,false);
            if (s->panning && GetCapture() == hwnd) ReleaseCapture();
            s->exitAnimationActive = false;
            StopWorkerForClose(*s);
            DrainPostedWorkerResults(hwnd);
            if (s->parent && IsWindow(s->parent)) PostMessageW(s->parent, kMessageAiEditClosed, static_cast<WPARAM>(s->generation), 0);
            return 0;
        case WM_NCDESTROY: {
            if (g_workspaceHwnd == hwnd) g_workspaceHwnd = nullptr;
            s->hoveredOwnerDrawButton = nullptr;
            if (s->uiFont) { DeleteObject(s->uiFont); s->uiFont = nullptr; }
            if (s->sectionFont) { DeleteObject(s->sectionFont); s->sectionFont = nullptr; }
            const bool deleteState = s->windowOwnsState;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (deleteState) delete s;
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool EnsureClass(HINSTANCE instance) {
    static bool registered = false;
    if (registered) return true;
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW; wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = nullptr; wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    registered = true; return true;
}

} // namespace

void ShutdownNativeExecution() noexcept {
    std::vector<std::shared_ptr<AiTrackedStopper>> tracked;
    {
        std::lock_guard<std::mutex> lock(g_aiTrackedStopperMutex);
        tracked.swap(g_aiTrackedStoppers);
    }

    // The host calls this after every AI workspace has been ForceClose()'d and
    // before the shared pool/PDFium/COM teardown. Join native producers first;
    // only then close each export mailbox and release retained artifacts.
    for (const auto& entry : tracked) {
        if (!entry) continue;
        if (entry->stopper.joinable()) entry->stopper.join();
        entry->worker.reset();
        CloseAiExportTransport(entry->exportMailbox);
        entry->exportMailbox.reset();
    }
}

HWND Open(const OpenOptions& options) {
    ReapFinishedNativeExecution();
    if (!options.parent || !IsWindow(options.parent) || options.path.empty()) return nullptr;
    if (g_workspaceHwnd && IsWindow(g_workspaceHwnd)) {
        if (!RequestClose(g_workspaceHwnd, true)) return nullptr;
        // RequestClose reports an accepted animated close while the old
        // workspace is still live. Do not create a second Session owner during
        // that transition.
        if (g_workspaceHwnd && IsWindow(g_workspaceHwnd)) return nullptr;
    } else {
        g_workspaceHwnd = nullptr;
    }
    HINSTANCE instance = options.instance ? options.instance : reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(options.parent, GWLP_HINSTANCE));
    if (!EnsureClass(instance)) return nullptr;
    auto state = std::make_unique<WorkspaceState>(); state->parent = options.parent; state->instance = instance;
    state->path = options.path; state->sourceIdentity = fasticc::QueryFileIdentity(
        options.path, fasticc::FileIdentityQuerySite::Ui, false);
    state->generation = options.generation;
    state->animateEntry=options.animateEntry;
    state->hostImageRect = options.hostImageRect;
    state->hostImageRectValid = options.hostImageRectValid &&
        state->hostImageRect.right > state->hostImageRect.left &&
        state->hostImageRect.bottom > state->hostImageRect.top;
    RECT rc{}; GetClientRect(options.parent, &rc);
    HWND hwnd = CreateWindowExW(0, kClassName, L"AI Element Workspace", WS_CHILD | WS_CLIPCHILDREN | WS_TABSTOP,
        static_cast<int>(rc.left), static_cast<int>(rc.top), static_cast<int>(rc.right - rc.left),
        static_cast<int>(rc.bottom - rc.top), options.parent, nullptr, instance, state.get());
    if (!hwnd) return nullptr;
    state->windowOwnsState = true;
    state.release();
    return hwnd;
}

void Resize(HWND workspace, const RECT& parentClientRect) {
    if (!IsWorkspace(workspace)) return;
    MoveWindow(workspace, static_cast<int>(parentClientRect.left), static_cast<int>(parentClientRect.top),
        static_cast<int>(parentClientRect.right - parentClientRect.left),
        static_cast<int>(parentClientRect.bottom - parentClientRect.top), TRUE);
}

void SetHostImageRect(HWND workspace, const RECT& imageRect) {
    if (!IsWorkspace(workspace)) return;
    auto* s = State(workspace);
    if (!s) return;
    const bool valid = imageRect.right > imageRect.left && imageRect.bottom > imageRect.top;
    if (s->hostImageRectValid == valid && (!valid || EqualRect(&s->hostImageRect, &imageRect))) return;
    s->hostImageRect = imageRect;
    s->hostImageRectValid = valid;
    // The host rectangle is only painted while parsing. Once the AI document is
    // open, normal-view zoom/pan updates must not invalidate the whole editor or
    // steal geometry ownership back from the AI workspace.
    if (!s->opened) InvalidateRect(workspace, nullptr, FALSE);
}

bool RequestClose(HWND workspace, bool animate) {
    if (!IsWorkspace(workspace)) return true;
    auto* s = State(workspace);
    if (!s) return true;
    if (s->closing) {
        if (animate) return true;
        s->forceClose = true;
        s->closeAnimate = false;
        DestroyWindow(workspace);
        return !IsWindow(workspace);
    }
    s->closeAnimate = animate;
    SendMessageW(workspace, WM_CLOSE, 0, 0);
    if (!IsWindow(workspace)) return true;
    return animate && s->closing;
}

void ForceClose(HWND workspace) {
    if (!IsWorkspace(workspace)) return;
    if (auto* s = State(workspace)) {
        s->forceClose = true;
        s->closeAnimate = false;
    }
    DestroyWindow(workspace);
}

bool IsWorkspace(HWND hwnd) noexcept {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t name[128]{}; GetClassNameW(hwnd, name, static_cast<int>(std::size(name)));
    return wcscmp(name, kClassName) == 0;
}

std::uint64_t Generation(HWND workspace) noexcept {
    if (auto* s = State(workspace)) return s->generation;
    return 0;
}

} // namespace qiewer::aiedit
