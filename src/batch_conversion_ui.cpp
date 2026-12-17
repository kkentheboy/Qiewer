#include "batch_conversion_ui.h"

#include "editor_shell_theme.h"
#include "ui/lucide_icons.h"
#include "ui/numeric_scrub_edit.h"
#include "wic_image_decode.h"
#include "win32_dialogs.h"

#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "uxtheme.lib")

namespace fasticc {
namespace {

enum ControlId : UINT {
    kFormatCombo = 6201,
    kQualityEdit = 6202,
    kMaxLongEdgeEdit = 6203,
    kOutputDirectoryEdit = 6204,
    kBrowseOutputButton = 6205,
    kAddButton = 6206,
    kRemoveButton = 6207,
    kClearButton = 6208,
    kFileList = 6209,
    kProgress = 6210,
    kSummary = 6211,
    kStartButton = IDOK,
    kCancelButton = 6213,
    kCloseButton = IDCANCEL,
    kEmptyLabel = 6215,
    kAlphaNotice = 6216,
    kSizeLimitEdit = 6217,
    kSizeLimitUnit = 6218,
    kQualitySlider = 6219,
};

enum ContextMenuId : UINT {
    kMenuOpenOutput = 6301,
    kMenuRevealOutput = 6302,
    kMenuRevealSource = 6303,
    kMenuShowDetails = 6304,
    kMenuRemoveSelected = 6305,
};

constexpr UINT kUiTimer = 1u;
constexpr UINT kUiTimerPeriodMs = 50u;
constexpr UINT kInitialWidth = 1060u;
constexpr UINT kInitialHeight = 692u;
constexpr int kMinimumClientWidth = 820;
constexpr int kMinimumClientHeight = 524;
constexpr int kThumbnailLogicalSize = 64;
constexpr int kStatusColumn = 7;
constexpr int kOutputActionColumn = 8;
constexpr int kOutputActionButtonWidthLogical = 52;
constexpr int kOutputActionButtonHeightLogical = 28;
constexpr int kOutputActionColumnWidthLogical = 64;
constexpr std::size_t kMaxDropFilesPerFolder = 2000u;

// Unified semantic presentation tokens from editor_shell_theme.h / ui_theme.h.
constexpr COLORREF kCanvasColor = qiewer::editorshell::kPanelColor;
constexpr COLORREF kCardColor = qiewer::editorshell::kSurfaceCard;
constexpr COLORREF kCardBorderColor = qiewer::editorshell::kDividerColor;
constexpr COLORREF kControlBorderColor = qiewer::editorshell::kControlBorder;
constexpr COLORREF kControlHoverBorderColor = qiewer::editorshell::kToolSelectedBorder;
constexpr COLORREF kControlDisabledBgColor = qiewer::editorshell::kPanelColor;
constexpr COLORREF kTextColor = qiewer::editorshell::kTextPrimary;
constexpr COLORREF kMutedTextColor = qiewer::editorshell::kTextMuted;
constexpr COLORREF kDisabledTextColor = qiewer::editorshell::kTextDisabled;
constexpr COLORREF kAccentColor = qiewer::editorshell::kBrandAccent;
constexpr COLORREF kAccentHoverColor = qiewer::editorshell::kPrimarySubmitHover;
constexpr COLORREF kAccentPressedColor = qiewer::editorshell::kPrimarySubmitPress;
constexpr COLORREF kPrimarySubmitColor = qiewer::editorshell::kPrimarySubmit;
constexpr COLORREF kAccentDisabledColor = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmitDisabled);
constexpr COLORREF kFocusBorderColor = qiewer::editorshell::kToolAccent;
constexpr COLORREF kErrorColor = qiewer::editorshell::kFeedbackError;
constexpr COLORREF kErrorBgColor = RGB(253, 236, 234);
constexpr COLORREF kErrorBorderColor = RGB(236, 192, 188);
constexpr COLORREF kSuccessColor = qiewer::editorshell::kFeedbackSuccess;
constexpr COLORREF kSuccessBgColor = RGB(232, 244, 238);
constexpr COLORREF kWorkingColor = qiewer::editorshell::kBrandLightText;
constexpr COLORREF kWorkingBgColor = qiewer::editorshell::kBrandLightFill;
constexpr COLORREF kNeutralBadgeBgColor = qiewer::editorshell::kPanelColor;
constexpr COLORREF kHeaderBgColor = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kTableHeaderBg);
constexpr COLORREF kRowAltColor = RGB(255, 255, 255);
constexpr COLORREF kRowSelectedColor = qiewer::editorshell::kToolSelectedFill;
constexpr COLORREF kProgressTrackColor = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kProgressTrack);

enum class RowStage : std::uint8_t {
    WaitingInspection,
    Inspecting,
    Ready,
    Converting,
    Completed,
    Failed,
    Cancelled,
};

enum class WorkerMode : std::uint8_t {
    Inspect,
    Convert,
};

struct BatchRow {
    std::uint64_t id = 0u;
    std::wstring path;
    BatchConversionPreview preview{};
    BatchConversionResult result{};
    RowStage stage = RowStage::WaitingInspection;
    bool inspectionFinished = false;
    bool conversionAttempted = false;
    int imageIndex = -1;
};

struct WorkerTask {
    std::uint64_t rowId = 0u;
    std::wstring path;
    bool inspect = false;
    bool convert = false;
};

enum class UiEventKind : std::uint8_t {
    InspectStarted,
    InspectCompleted,
    ConvertStarted,
    ConvertCompleted,
    WorkerFinished,
};

struct UiEvent {
    UiEventKind kind = UiEventKind::WorkerFinished;
    // Cancellation is carried as state, never inferred from a localized error.
    bool cancelled = false;
    std::uint64_t runId = 0u;
    std::uint64_t rowId = 0u;
    BatchConversionPreview preview{};
    BatchConversionResult result{};
};

struct DialogState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    BatchConversionCallbacks callbacks{};

    HWND formatLabel = nullptr;
    HWND formatCombo = nullptr;
    HWND qualityLabel = nullptr;
    HWND qualityEdit = nullptr;
    HWND qualitySuffix = nullptr;
    HWND qualitySlider = nullptr;
    HWND maxLongEdgeLabel = nullptr;
    HWND maxLongEdgeEdit = nullptr;
    HWND maxLongEdgeSuffix = nullptr;
    HWND sizeLimitLabel = nullptr;
    HWND sizeLimitEdit = nullptr;
    HWND sizeLimitUnit = nullptr;
    HWND sizeLimitHint = nullptr;
    HWND outputLabel = nullptr;
    HWND outputDirectoryEdit = nullptr;
    HWND browseOutputButton = nullptr;
    HWND addButton = nullptr;
    HWND removeButton = nullptr;
    HWND clearButton = nullptr;
    HWND alphaNotice = nullptr;
    HWND fileList = nullptr;
    HWND emptyLabel = nullptr;
    HWND progress = nullptr;
    HWND summary = nullptr;
    HWND startButton = nullptr;
    HWND cancelButton = nullptr;
    HWND closeButton = nullptr;

    HFONT font = nullptr;
    HFONT emphasisFont = nullptr;
    HFONT titleFont = nullptr;
    HFONT smallFont = nullptr;
    HBRUSH background = nullptr;
    HBRUSH cardBackground = nullptr;
    HBRUSH disabledControlBackground = nullptr;
    HIMAGELIST imageList = nullptr;
    UINT dpi = 96u;
    int lastLayoutWidth = 0;
    int lastLayoutHeight = 0;
    UINT lastLayoutDpi = 0u;

    qiewer::editorshell::RoundRectSurfaceCache surfaceCache;
    qiewer::lucide::GlyphBitmapCache glyphCache;

    RECT settingsCard{};
    RECT taskCard{};
    RECT footerCard{};
    RECT listRect{};
    HWND hoveredControl = nullptr;
    int hoveredActionRow = -1;
    bool emptyHovered = false;

    std::vector<BatchRow> rows;
    std::uint64_t nextRowId = 1u;
    std::unordered_set<std::wstring> pathKeys;
    BatchConversionOptions options{};
    bool suppressOptionChange = false;
    bool suppressQualitySync = false;
    bool qualityValid = true;
    bool maxLongEdgeValid = true;
    bool sizeLimitValid = true;
    std::wstring validationError;
    bool hasRun = false;
    // A cancelled run must not be replaced by the timer's automatic inspection
    // pass. An explicit new start or adding a new path can resume inspection.
    bool suppressAutomaticInspection = false;

    std::thread worker;
    std::mutex eventMutex;
    std::deque<UiEvent> events;
    std::atomic_bool cancelRequested{false};
    std::atomic_bool workerDone{false};
    bool workerFinishSeen = false;
    bool closePending = false;
    bool windowClosed = false;
    bool workerBusy = false;
    WorkerMode workerMode = WorkerMode::Inspect;
    std::uint64_t activeRunId = 0u;
    std::vector<std::uint64_t> activeTaskIds;
    std::size_t progressTotal = 0u;
    std::size_t progressCompleted = 0u;
    int lastProgressRange = -1;
    int lastProgressPos = -1;
    int progressRange = 1;
    int progressPos = 0;
};

std::wstring WindowText(HWND control) {
    if (!control) return {};
    const int length = std::max(0, GetWindowTextLengthW(control));
    std::wstring text(static_cast<std::size_t>(length) + 1u, L'\0');
    if (length > 0) GetWindowTextW(control, text.data(), length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

void SetWindowTextSafe(HWND control, const std::wstring& text) {
    if (!control) return;
    if (WindowText(control) != text) SetWindowTextW(control, text.c_str());
}

void SetWindowEnabledSafe(HWND control, BOOL enabled) {
    if (!control) return;
    const BOOL normalized = enabled ? TRUE : FALSE;
    if ((IsWindowEnabled(control) != FALSE) != (normalized != FALSE)) {
        EnableWindow(control, normalized);
    }
}

int Scale(const DialogState& state, int value) noexcept {
    return MulDiv(value, static_cast<int>(std::max<UINT>(96u, state.dpi)), 96);
}

std::wstring Lowercase(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t value) {
        return static_cast<wchar_t>(std::towlower(value));
    });
    return text;
}

std::wstring CanonicalPathKey(const std::wstring& path) {
    if (path.empty()) return {};
    std::vector<wchar_t> buffer(MAX_PATH);
    DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(buffer.size()),
        buffer.data(), nullptr);
    if (length >= buffer.size()) {
        buffer.resize(static_cast<std::size_t>(length) + 1u);
        length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(buffer.size()),
            buffer.data(), nullptr);
    }
    std::wstring result = length > 0u && length < buffer.size()
        ? std::wstring(buffer.data(), length) : path;
    return Lowercase(result);
}

std::wstring DisplayFileName(const std::wstring& path) {
    try {
        const std::wstring name = std::filesystem::path(path).filename().wstring();
        return name.empty() ? path : name;
    } catch (...) {
        return path;
    }
}

std::wstring ExtensionText(const std::wstring& path) {
    try {
        const std::wstring extension = std::filesystem::path(path).extension().wstring();
        if (extension.empty()) return L"—";
        std::wstring result = extension;
        std::transform(result.begin(), result.end(), result.begin(), [](wchar_t value) {
            return static_cast<wchar_t>(std::towupper(value));
        });
        if (!result.empty() && result.front() == L'.') result.erase(result.begin());
        return result;
    } catch (...) {
        return L"—";
    }
}

std::wstring FormatBytes(std::uint64_t bytes) {
    if (bytes == 0u) return L"—";
    constexpr double k = 1024.0;
    double value = static_cast<double>(bytes);
    const wchar_t* suffix = L"B";
    if (value >= k) {
        value /= k;
        suffix = L"KB";
    }
    if (value >= k) {
        value /= k;
        suffix = L"MB";
    }
    if (value >= k) {
        value /= k;
        suffix = L"GB";
    }
    std::wostringstream stream;
    if (value < 10.0 && suffix[0] != L'B') {
        stream << std::fixed << std::setprecision(1);
    } else {
        stream << std::fixed << std::setprecision(0);
    }
    stream << value << L' ' << suffix;
    return stream.str();
}

std::wstring FormatResultBytesText(const BatchRow& row) {
    if (row.stage != RowStage::Completed) return L"—";
    std::wstring base = FormatBytes(row.result.bytes);
    if (row.preview.bytes > 0u && row.result.bytes > 0u) {
        const double ratio = (static_cast<double>(row.result.bytes) -
            static_cast<double>(row.preview.bytes)) * 100.0 /
            static_cast<double>(row.preview.bytes);
        const long long rounded = std::llround(ratio);
        if (rounded <= -1) {
            base += L" (" + std::to_wstring(rounded) + L"%)";
        } else if (rounded >= 1 && rounded <= 999) {
            base += L" (+" + std::to_wstring(rounded) + L"%)";
        }
    }
    return base;
}

bool IsAutoExportIntent(const DialogState& state) noexcept {
    return state.options.intent == ImageOutputIntent::AutoExportImage;
}

std::wstring FormatResultExtensionText(const BatchRow& row) {
    if (row.result.outputPaths.size() > 1u) {
        return std::to_wstring(row.result.outputPaths.size()) + L" 页 (" +
            ExtensionText(row.result.outputPath) + L"…)";
    }
    return ExtensionText(row.result.outputPath);
}

void AppendOutputPathsSummary(std::wstring& target, const BatchRow& row, std::size_t maxListedPaths) {
    if (!row.result.outputPaths.empty()) {
        if (!target.empty()) target += L"\n";
        if (row.result.outputPaths.size() == 1u) {
            target += L"输出：" + row.result.outputPaths.front();
            return;
        }
        target += L"输出（共 " + std::to_wstring(row.result.outputPaths.size()) + L" 个文件）：";
        const std::size_t limit = std::min(row.result.outputPaths.size(), maxListedPaths);
        for (std::size_t i = 0; i < limit; ++i) {
            target += L"\n" + row.result.outputPaths[i];
        }
        if (row.result.outputPaths.size() > limit) {
            target += L"\n…";
        }
    } else if (!row.result.outputPath.empty()) {
        if (!target.empty()) target += L"\n";
        target += L"输出：" + row.result.outputPath;
    }
}

const BatchConversionFormatInfo* FormatInfo(BatchConversionFormat format) {
    for (const auto& info : kBatchConversionFormats) {
        if (info.format == format) return &info;
    }
    return &kBatchConversionFormats.front();
}

BatchConversionFormat SelectedFormat(const DialogState& state) {
    const LRESULT index = state.formatCombo
        ? SendMessageW(state.formatCombo, CB_GETCURSEL, 0, 0) : 0;
    if (index >= 0 && static_cast<std::size_t>(index) < kBatchConversionFormats.size()) {
        return kBatchConversionFormats[static_cast<std::size_t>(index)].format;
    }
    return BatchConversionFormat::Jpeg;
}

bool ParseUnsigned(const std::wstring& text, std::uint32_t& value, bool allowZero) {
    if (text.empty()) {
        if (allowZero) {
            value = 0u;
            return true;
        }
        return false;
    }
    wchar_t* end = nullptr;
    errno = 0;
    const unsigned long parsed = std::wcstoul(text.c_str(), &end, 10);
    while (end && *end && std::iswspace(*end)) ++end;
    if (errno == ERANGE || !end || end == text.c_str() || *end != L'\0' ||
        parsed > std::numeric_limits<std::uint32_t>::max()) return false;
    if (!allowZero && parsed == 0u) return false;
    value = static_cast<std::uint32_t>(parsed);
    return true;
}

std::wstring TrimDirectoryInput(std::wstring text) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) {
        text.erase(text.begin());
    }
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) {
        text.pop_back();
    }
    if (text.size() >= 2u && text.front() == L'"' && text.back() == L'"') {
        text = text.substr(1u, text.size() - 2u);
        while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) {
            text.erase(text.begin());
        }
        while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) {
            text.pop_back();
        }
    }
    return text;
}

struct OptionsValidationResult {
    bool valid = true;
    bool qualityValid = true;
    bool maxLongEdgeValid = true;
    bool sizeLimitValid = true;
    std::wstring error;
};

OptionsValidationResult ReadOptionsDetailed(
    const DialogState& state, BatchConversionOptions& options) {
    OptionsValidationResult result;
    if (IsAutoExportIntent(state)) {
        options = state.options;
        return result;
    }
    options = state.options;
    options.format = SelectedFormat(state);
    const auto setError = [&](const wchar_t* message) {
        if (result.error.empty()) result.error = message;
        result.valid = false;
    };

    const std::wstring qualityText = WindowText(state.qualityEdit);
    if (options.format == BatchConversionFormat::Jpeg) {
        std::uint32_t quality = 0u;
        if (!ParseUnsigned(qualityText, quality, false) || quality < 1u || quality > 100u) {
            result.qualityValid = false;
            setError(L"JPG 质量必须是 1 到 100 之间的整数。");
        } else {
            options.quality = static_cast<int>(quality);
        }
    } else {
        options.quality = std::clamp(state.options.quality, 1, 100);
    }

    std::uint32_t maxLongEdge = 0u;
    if (!ParseUnsigned(WindowText(state.maxLongEdgeEdit), maxLongEdge, true)) {
        result.maxLongEdgeValid = false;
        setError(L"最长边必须是非负整数，0 表示保留原尺寸。");
    } else if (maxLongEdge > 1000000u) {
        result.maxLongEdgeValid = false;
        setError(L"最长边不能超过 1000000 像素。");
    } else {
        options.maxLongEdge = maxLongEdge;
    }

    const bool megabytes = SendMessageW(state.sizeLimitUnit, CB_GETCURSEL, 0, 0) == 1;
    const std::wstring sizeText = WindowText(state.sizeLimitEdit);
    const std::size_t dot = sizeText.find(L'.');
    const std::wstring whole = sizeText.substr(0, dot);
    const std::wstring fraction = dot == std::wstring::npos ? L"" : sizeText.substr(dot + 1);
    std::uint32_t units = 0u;
    std::uint32_t thousandths = 0u;
    if (whole.find_first_not_of(L"0123456789") != std::wstring::npos ||
        !ParseUnsigned(whole, units, true) ||
        (dot != std::wstring::npos && (fraction.empty() || fraction.size() > 3u ||
            fraction.find_first_not_of(L"0123456789") != std::wstring::npos ||
            !ParseUnsigned(fraction, thousandths, true)))) {
        result.sizeLimitValid = false;
        setError(L"体积上限必须是非负数，最多三位小数。0 表示不限制体积。");
    } else {
        for (std::size_t digits = fraction.size(); digits < 3u; ++digits) thousandths *= 10u;
        const std::uint64_t limitBytes =
            (static_cast<std::uint64_t>(units) * 1000u + thousandths) * (megabytes ? 1000u : 1u);
        if (limitBytes > 10000000000ull) {
            result.sizeLimitValid = false;
            setError(L"体积上限不能超过 10000 MB。");
        } else {
            options.maxOutputBytes = limitBytes;
        }
    }

    options.outputDirectory = TrimDirectoryInput(WindowText(state.outputDirectoryEdit));
    return result;
}

bool ReadOptions(const DialogState& state, BatchConversionOptions& options, std::wstring* error) {
    const OptionsValidationResult details = ReadOptionsDetailed(state, options);
    if (error) *error = details.error;
    return details.valid;
}

bool IsEditValid(const DialogState& state, HWND hwnd) noexcept {
    if (!hwnd) return true;
    if (hwnd == state.qualityEdit) return state.qualityValid;
    if (hwnd == state.maxLongEdgeEdit) return state.maxLongEdgeValid;
    if (hwnd == state.sizeLimitEdit) return state.sizeLimitValid;
    return true;
}

std::wstring StageText(const BatchRow& row) {
    switch (row.stage) {
        case RowStage::WaitingInspection: return L"待检查";
        case RowStage::Inspecting: return L"读取中…";
        case RowStage::Ready: return row.preview.error.empty() ? L"待转换" : L"检查失败";
        case RowStage::Converting: return L"转换中…";
        case RowStage::Completed: return L"已完成";
        case RowStage::Failed: return L"失败";
        case RowStage::Cancelled: return L"已取消";
    }
    return L"待处理";
}

std::wstring SourceDimensionText(const BatchRow& row) {
    if (row.preview.width == 0u || row.preview.height == 0u) return L"—";
    return std::to_wstring(row.preview.width) + L"×" + std::to_wstring(row.preview.height);
}

std::wstring TargetDimensionText(const DialogState& state, const BatchRow& row) {
    if (row.stage == RowStage::Completed && row.result.width > 0u && row.result.height > 0u) {
        return std::to_wstring(row.result.width) + L"×" + std::to_wstring(row.result.height);
    }
    if (row.stage == RowStage::Failed || row.stage == RowStage::Cancelled) return L"—";
    if (row.inspectionFinished && row.preview.width > 0u && row.preview.height > 0u) {
        UINT targetWidth = row.preview.width;
        UINT targetHeight = row.preview.height;
        ComputeScaledDimensions(
            row.preview.width, row.preview.height, state.options.maxLongEdge,
            targetWidth, targetHeight);
        return std::to_wstring(targetWidth) + L"×" + std::to_wstring(targetHeight);
    }
    return L"—";
}

bool HasOpenableOutput(const BatchRow& row) noexcept {
    return row.stage == RowStage::Completed && row.result.success &&
        !row.result.outputPath.empty();
}

bool HasRowDetails(const BatchRow& row) noexcept {
    return !row.result.error.empty() || !row.preview.error.empty() ||
        !row.result.outputPath.empty() || !row.result.outputPaths.empty();
}

bool HasFailedDetailsButton(const BatchRow& row) noexcept {
    return !HasOpenableOutput(row) && row.stage == RowStage::Failed && HasRowDetails(row);
}

bool HasActionButton(const BatchRow& row) noexcept {
    return HasOpenableOutput(row) || HasFailedDetailsButton(row);
}

bool GetOutputActionButtonRect(const DialogState& state, int rowIndex, RECT& button) noexcept {
    if (!state.fileList || rowIndex < 0 ||
        static_cast<std::size_t>(rowIndex) >= state.rows.size() ||
        !HasActionButton(state.rows[static_cast<std::size_t>(rowIndex)])) {
        return false;
    }

    RECT cell{};
    if (!ListView_GetSubItemRect(state.fileList, rowIndex, kOutputActionColumn,
            LVIR_BOUNDS, &cell)) {
        return false;
    }

    const int cellWidth = cell.right - cell.left;
    const int cellHeight = cell.bottom - cell.top;
    const int buttonWidth = std::min(Scale(state, kOutputActionButtonWidthLogical),
        cellWidth - Scale(state, 10));
    const int buttonHeight = std::min(Scale(state, kOutputActionButtonHeightLogical),
        cellHeight - Scale(state, 10));
    if (buttonWidth <= 0 || buttonHeight <= 0) return false;

    button.left = cell.left + (cellWidth - buttonWidth) / 2;
    button.top = cell.top + (cellHeight - buttonHeight) / 2;
    button.right = button.left + buttonWidth;
    button.bottom = button.top + buttonHeight;
    return true;
}

bool PointInOutputActionButton(const DialogState& state, int rowIndex, POINT point) noexcept {
    RECT button{};
    return GetOutputActionButtonRect(state, rowIndex, button) && PtInRect(&button, point);
}

void ShowRowDetails(DialogState& state, int rowIndex) {
    if (rowIndex < 0 || static_cast<std::size_t>(rowIndex) >= state.rows.size()) return;
    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    const std::wstring& error = !row.result.error.empty()
        ? row.result.error : row.preview.error;
    std::wstring detail = error;
    AppendOutputPathsSummary(detail, row, 20u);
    if (!detail.empty()) {
        ShowCenteredMessageBox(state.hwnd, detail.c_str(), L"转换与导出",
            MB_OK | (row.result.success ? MB_ICONINFORMATION : MB_ICONWARNING));
    }
}

void RevealInExplorer(DialogState& state, const std::wstring& path) {
    if (path.empty()) return;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        ShowCenteredMessageBox(state.hwnd,
            (L"目标文件已不存在：\n" + path).c_str(),
            L"转换与导出", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring params = L"/select,\"" + path + L"\"";
    ShellExecuteW(state.hwnd, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL);
}

void OpenRowOutput(DialogState& state, int rowIndex) {
    if (rowIndex < 0 || static_cast<std::size_t>(rowIndex) >= state.rows.size()) return;
    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    if (!HasOpenableOutput(row)) return;

    const std::wstring& path = row.result.outputPath;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        ShowCenteredMessageBox(state.hwnd,
            (L"输出文件已不存在，或当前路径不是文件：\n" + path).c_str(),
            L"转换与导出", MB_OK | MB_ICONWARNING);
        return;
    }

    const HINSTANCE opened = ShellExecuteW(
        state.hwnd, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    const INT_PTR code = reinterpret_cast<INT_PTR>(opened);
    if (code <= 32) {
        ShowCenteredMessageBox(state.hwnd,
            (L"无法打开输出文件：\n" + path + L"\n\nShellExecute 错误码：" +
                std::to_wstring(code)).c_str(),
            L"转换与导出", MB_OK | MB_ICONWARNING);
    }
}

DWORD PremultiplyArgb(COLORREF color, float alpha) noexcept {
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    const auto scaleCh = [a](int c) -> std::uint32_t {
        return static_cast<std::uint32_t>(std::clamp(
            static_cast<int>(std::lround(static_cast<float>(c) * a)), 0, 255));
    };
    const std::uint32_t aByte = static_cast<std::uint32_t>(
        std::clamp(static_cast<int>(std::lround(a * 255.0f)), 0, 255));
    const std::uint32_t r = scaleCh(GetRValue(color));
    const std::uint32_t g = scaleCh(GetGValue(color));
    const std::uint32_t b = scaleCh(GetBValue(color));
    return (aByte << 24u) | (r << 16u) | (g << 8u) | b;
}

// Creates a 32bpp premultiplied ARGB rounded-square tile with transparent outer
// corners so ListView blends thumbnails smoothly over any row state color.
HBITMAP CreateThumbnailTileBitmap(int side, float radiusPx) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = side;
    info.bmiHeader.biHeight = -side;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }
    auto* pixels = static_cast<std::uint32_t*>(bits);
    const float pad = std::max(3.0f, static_cast<float>(side) * 0.0625f);
    const float halfSpan = static_cast<float>(side) * 0.5f - pad;
    const float r = std::clamp(radiusPx, 2.0f, halfSpan);
    const float cx = static_cast<float>(side) * 0.5f;
    const float cy = static_cast<float>(side) * 0.5f;
    const float cornerStart = halfSpan - r;
    const COLORREF fill = RGB(246, 244, 241);
    const COLORREF border = RGB(224, 218, 211);

    for (int y = 0; y < side; ++y) {
        const float py = std::fabs((static_cast<float>(y) + 0.5f) - cy);
        const float qy = py - cornerStart;
        std::uint32_t* row = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(side);
        for (int x = 0; x < side; ++x) {
            const float px = std::fabs((static_cast<float>(x) + 0.5f) - cx);
            const float qx = px - cornerStart;
            float dist = 0.0f;
            if (qx > 0.0f && qy > 0.0f) {
                dist = std::sqrt(qx * qx + qy * qy) - r;
            } else {
                dist = std::max(qx, qy) - r;
            }
            const float outerAlpha = std::clamp(0.5f - dist, 0.0f, 1.0f);
            if (outerAlpha <= 0.0f) {
                row[x] = 0u;
                continue;
            }
            const float innerAlpha = std::clamp(0.5f - (dist + 1.0f), 0.0f, 1.0f);
            const COLORREF tileColor = qiewer::editorshell::BlendColorRef(border, fill, innerAlpha);
            row[x] = PremultiplyArgb(tileColor, outerAlpha);
        }
    }
    return bitmap;
}

HBITMAP CreatePlaceholderBitmap(int side) {
    const float radius = std::max(4.0f, static_cast<float>(side) * 0.11f);
    HBITMAP bitmap = CreateThumbnailTileBitmap(side, radius);
    if (!bitmap) return nullptr;
    BITMAP bm{};
    if (GetObjectW(bitmap, sizeof(bm), &bm) && bm.bmBits) {
        // Draw a minimal inner picture frame glyph inside the placeholder tile.
        auto* pixels = static_cast<std::uint32_t*>(bm.bmBits);
        const int inset = std::max(10, side / 3);
        const int left = inset;
        const int right = side - inset - 1;
        const int top = inset + std::max(1, side / 24);
        const int bottom = side - inset - std::max(1, side / 24);
        const std::uint32_t framePixel = PremultiplyArgb(RGB(205, 198, 190), 1.0f);
        for (int x = left; x <= right; ++x) {
            pixels[static_cast<std::size_t>(top) * side + x] = framePixel;
            pixels[static_cast<std::size_t>(bottom) * side + x] = framePixel;
        }
        for (int y = top; y <= bottom; ++y) {
            pixels[static_cast<std::size_t>(y) * side + left] = framePixel;
            pixels[static_cast<std::size_t>(y) * side + right] = framePixel;
        }
    }
    return bitmap;
}

void DestroyPreview(BatchConversionPreview& preview) {
    if (preview.thumbnail) {
        DeleteObject(preview.thumbnail);
        preview.thumbnail = nullptr;
    }
}

void DestroyRow(BatchRow& row) {
    DestroyPreview(row.preview);
    row.result = {};
}

BatchRow* FindRow(DialogState& state, std::uint64_t rowId) {
    for (auto& row : state.rows) {
        if (row.id == rowId) return &row;
    }
    return nullptr;
}

const BatchRow* FindRow(const DialogState& state, std::uint64_t rowId) {
    for (const auto& row : state.rows) {
        if (row.id == rowId) return &row;
    }
    return nullptr;
}

void DrawCardHeading(HDC dc, const RECT& card, const wchar_t* title,
                     const wchar_t* subtitle, HFONT titleFont, HFONT smallFont,
                     int scale) {
    if (!dc || !title) return;
    const int left = card.left + MulDiv(18, scale, 96);
    const int top = card.top + MulDiv(12, scale, 96);
    const int accentW = std::max(3, MulDiv(3, scale, 96));
    const int accentH = MulDiv(15, scale, 96);
    const int accentTop = top + MulDiv(4, scale, 96);
    const RECT accent{left, accentTop, left + accentW, accentTop + accentH};
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, accent, static_cast<float>(accentW) * 0.5f,
        kCardColor, true, kAccentColor, false, 0, 0.0f);

    const int titleMaxRight = std::min<int>(card.right - MulDiv(16, scale, 96),
        card.left + MulDiv(260, scale, 96));
    RECT titleRect{left + accentW + MulDiv(8, scale, 96), top,
        titleMaxRight, top + MulDiv(23, scale, 96)};
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, kTextColor);
    const HGDIOBJ oldTitleFont = SelectObject(dc,
        titleFont ? titleFont : (smallFont ? smallFont : GetStockObject(DEFAULT_GUI_FONT)));
    DrawTextW(dc, title, -1, &titleRect,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, oldTitleFont);

    if (subtitle && *subtitle) {
        RECT subtitleRect{left,
            top + MulDiv(25, scale, 96), card.right - MulDiv(18, scale, 96),
            top + MulDiv(44, scale, 96)};
        SetTextColor(dc, kMutedTextColor);
        const HGDIOBJ oldSubFont = SelectObject(dc,
            smallFont ? smallFont : GetStockObject(DEFAULT_GUI_FONT));
        DrawTextW(dc, subtitle, -1, &subtitleRect,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, oldSubFont);
    }
}

void PaintDialogChrome(DialogState& state, HDC dc) {
    if (!dc) return;
    const int scale = static_cast<int>(std::max<UINT>(96u, state.dpi));
    const float cardRadius = static_cast<float>(MulDiv(12, scale, 96));
    const float borderWidth = std::max(1.0f, static_cast<float>(scale) / 96.0f);

    qiewer::editorshell::PaintSmoothRoundRect(
        dc, state.settingsCard, cardRadius,
        kCanvasColor, true, kCardColor, true, kCardBorderColor, borderWidth);
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, state.taskCard, cardRadius,
        kCanvasColor, true, kCardColor, true, kCardBorderColor, borderWidth);
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, state.footerCard, cardRadius,
        kCanvasColor, true, kCardColor, true, kCardBorderColor, borderWidth);

    // Keep the top-right strip of settingsCard (x >= 300 dip, y = 26 dip) pure
    // white RGB(255,255,255) when expanded/maximized.
    DrawCardHeading(dc, state.settingsCard, L"转换设置",
        IsAutoExportIntent(state) ? nullptr :
            L"从磁盘读取原文件；未保存的编辑可在编辑器中使用“保存副本”导出。",
        state.titleFont, state.smallFont ? state.smallFont : state.font, scale);
    DrawCardHeading(dc, state.taskCard, L"转换任务",
        nullptr, state.titleFont, state.smallFont ? state.smallFont : state.font, scale);

    if (state.listRect.right > state.listRect.left && state.listRect.bottom > state.listRect.top) {
        qiewer::editorshell::PaintSmoothRoundRect(
            dc, state.listRect, static_cast<float>(MulDiv(8, scale, 96)),
            kCardColor, true, kCardColor, true, kCardBorderColor, 1.0f);
    }
}

void DrawFocusRing(HDC dc, RECT rect, float radius, COLORREF color) {
    InflateRect(&rect, -2, -2);
    HPEN pen = CreatePen(PS_DOT, 1, color);
    const HGDIOBJ oldPen = SelectObject(dc, pen);
    const HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    const int diameter = std::max(4, static_cast<int>(std::lround(radius * 2.0f)));
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

bool IsBatchButton(const DialogState& state, HWND hwnd) noexcept {
    return hwnd && (hwnd == state.browseOutputButton || hwnd == state.addButton ||
        hwnd == state.removeButton || hwnd == state.clearButton ||
        hwnd == state.startButton || hwnd == state.cancelButton || hwnd == state.closeButton);
}

bool IsBatchEdit(const DialogState& state, HWND hwnd) noexcept {
    return hwnd && (hwnd == state.qualityEdit || hwnd == state.maxLongEdgeEdit ||
        hwnd == state.sizeLimitEdit || hwnd == state.outputDirectoryEdit);
}

LRESULT CALLBACK BatchButtonSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
                                          LPARAM lParam, UINT_PTR subclassId,
                                          DWORD_PTR refData) {
    auto* state = reinterpret_cast<DialogState*>(refData);
    switch (message) {
    case WM_MOUSEMOVE:
        if (state && state->hoveredControl != hwnd) {
            const HWND previous = state->hoveredControl;
            state->hoveredControl = hwnd;
            if (IsWindow(previous)) InvalidateRect(previous, nullptr, FALSE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        {
            TRACKMOUSEEVENT tracking{};
            tracking.cbSize = sizeof(tracking);
            tracking.dwFlags = TME_LEAVE;
            tracking.hwndTrack = hwnd;
            TrackMouseEvent(&tracking);
        }
        break;
    case WM_MOUSELEAVE:
        if (state && state->hoveredControl == hwnd) {
            state->hoveredControl = nullptr;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCDESTROY:
        if (state && state->hoveredControl == hwnd) state->hoveredControl = nullptr;
        RemoveWindowSubclass(hwnd, BatchButtonSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK BatchEditSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<DialogState*>(refData);
    if (state && message == WM_NCCALCSIZE) {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        RECT& client = wParam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]
            : *reinterpret_cast<RECT*>(lParam);
        HDC dc = GetDC(hwnd);
        const HGDIOBJ old = SelectObject(dc, state->font);
        TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
        SelectObject(dc, old); ReleaseDC(hwnd, dc);
        const LONG inset = std::max<LONG>(1, (client.bottom - client.top - metrics.tmHeight) / 2);
        InflateRect(&client, -Scale(*state, 9), -inset);
        return result;
    }
    if (state && message == WM_NCPAINT) {
        HDC dc = GetWindowDC(hwnd);
        if (dc) {
            RECT bounds{}; GetWindowRect(hwnd, &bounds);
            RECT client{}; GetClientRect(hwnd, &client);
            POINT origin{}; ClientToScreen(hwnd, &origin);
            OffsetRect(&client, origin.x - bounds.left, origin.y - bounds.top);
            OffsetRect(&bounds, -bounds.left, -bounds.top);
            ExcludeClipRect(dc, client.left, client.top, client.right, client.bottom);
            const bool enabled = IsWindowEnabled(hwnd) != FALSE;
            const bool focused = enabled && GetFocus() == hwnd;
            const bool hovered = enabled && state->hoveredControl == hwnd;
            const bool valid = IsEditValid(*state, hwnd);
            const COLORREF fill = enabled ? kCardColor : kControlDisabledBgColor;
            const COLORREF border = !enabled ? qiewer::editorshell::kDividerColor
                : !valid ? kErrorColor
                : focused ? kFocusBorderColor
                : hovered ? kControlHoverBorderColor : kControlBorderColor;
            const float radius = static_cast<float>(Scale(*state, 6));
            state->surfaceCache.Paint(
                dc, bounds, radius,
                kCardColor, true, fill,
                true, border, std::max(1.0f, static_cast<float>(state->dpi) / 96.0f));
            ReleaseDC(hwnd, dc);
        }
        return 0;
    }
    if (state && message == WM_MOUSEMOVE) {
        if (state->hoveredControl != hwnd) {
            const HWND previous = state->hoveredControl;
            state->hoveredControl = hwnd;
            if (IsWindow(previous)) {
                RedrawWindow(previous, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
            }
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        }
        TRACKMOUSEEVENT tracking{};
        tracking.cbSize = sizeof(tracking);
        tracking.dwFlags = TME_LEAVE;
        tracking.hwndTrack = hwnd;
        TrackMouseEvent(&tracking);
    } else if (state && message == WM_MOUSELEAVE) {
        if (state->hoveredControl == hwnd) {
            state->hoveredControl = nullptr;
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        }
    } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE) {
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
    if (message == WM_NCDESTROY) {
        if (state && state->hoveredControl == hwnd) state->hoveredControl = nullptr;
        RemoveWindowSubclass(hwnd, BatchEditSubclassProc, subclassId);
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK BatchComboSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<DialogState*>(refData);
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc && state) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC memDc = CreateCompatibleDC(dc);
                HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
                HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                const bool offscreen = memDc && memBmp && oldBmp;
                if (memDc && !offscreen) {
                    if (memBmp) DeleteObject(memBmp);
                    DeleteDC(memDc);
                    memDc = nullptr;
                    memBmp = nullptr;
                }
                HDC targetDc = offscreen ? memDc : dc;
                const RECT surface{0, 0, w, h};
                const bool enabled = IsWindowEnabled(hwnd) != FALSE;
                const bool dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
                const bool focused = enabled && (GetFocus() == hwnd || dropped);
                const bool hovered = enabled && state->hoveredControl == hwnd;
                const COLORREF fill = enabled ? kCardColor : kControlDisabledBgColor;
                const COLORREF border = !enabled ? qiewer::editorshell::kDividerColor
                    : focused ? kFocusBorderColor
                    : hovered ? kControlHoverBorderColor : kControlBorderColor;
                state->surfaceCache.Paint(
                    targetDc, surface,
                    static_cast<float>(Scale(*state, 6)),
                    kCardColor, true, fill,
                    true, border, std::max(1.0f, static_cast<float>(state->dpi) / 96.0f));

                const LRESULT sel = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
                if (sel >= 0) {
                    const LRESULT len = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
                    if (len > 0 && len < 256) {
                        std::wstring itemText(static_cast<std::size_t>(len) + 1u, L'\0');
                        SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                            reinterpret_cast<LPARAM>(itemText.data()));
                        itemText.resize(static_cast<std::size_t>(len));
                        RECT textRc = surface;
                        textRc.left += Scale(*state, 10);
                        textRc.right -= Scale(*state, 24);
                        SetBkMode(targetDc, TRANSPARENT);
                        SetTextColor(targetDc, enabled ? kTextColor : kDisabledTextColor);
                        const HGDIOBJ oldFont = SelectObject(targetDc, state->font);
                        DrawTextW(targetDc, itemText.c_str(), -1, &textRc,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                        SelectObject(targetDc, oldFont);
                    }
                }

                const int iconSize = Scale(*state, 14);
                const int iconX = surface.right - Scale(*state, 7) - iconSize;
                const int iconY = (surface.bottom - iconSize) / 2;
                const RECT iconRc{iconX, iconY, iconX + iconSize, iconY + iconSize};
                const COLORREF chevronColor = enabled ? qiewer::editorshell::kNeutralIcon : kDisabledTextColor;
                if (!state->glyphCache.Draw(targetDc, iconRc,
                        qiewer::lucide::Icon::ChevronDown, chevronColor)) {
                    qiewer::lucide::Draw(targetDc, iconRc,
                        qiewer::lucide::Icon::ChevronDown, chevronColor);
                }

                if (offscreen) {
                    BitBlt(dc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldBmp);
                    DeleteObject(memBmp);
                    DeleteDC(memDc);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (state && state->hoveredControl != hwnd) {
            const HWND previous = state->hoveredControl;
            state->hoveredControl = hwnd;
            if (IsWindow(previous)) InvalidateRect(previous, nullptr, FALSE);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        {
            TRACKMOUSEEVENT tracking{};
            tracking.cbSize = sizeof(tracking);
            tracking.dwFlags = TME_LEAVE;
            tracking.hwndTrack = hwnd;
            TrackMouseEvent(&tracking);
        }
        break;
    case WM_MOUSELEAVE:
        if (state && state->hoveredControl == hwnd) {
            state->hoveredControl = nullptr;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_NCDESTROY:
        if (state && state->hoveredControl == hwnd) state->hoveredControl = nullptr;
        RemoveWindowSubclass(hwnd, BatchComboSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void PaintSmoothProgressBar(HDC dc, int w, int h, float fraction,
                            COLORREF baseColor, COLORREF trackColor, COLORREF fillColor) {
    if (!dc || w <= 0 || h <= 0) return;
    const float f = std::clamp(fraction, 0.0f, 1.0f);
    const float r = static_cast<float>(h) * 0.5f;
    const float halfW = static_cast<float>(w) * 0.5f;
    const float halfH = static_cast<float>(h) * 0.5f;
    const float cx = halfW;
    const float cy = halfH;
    const float cornerStartX = std::max(0.0f, halfW - r);
    const float cornerStartY = std::max(0.0f, halfH - r);
    const float fillW = f > 0.0f ? std::max(static_cast<float>(h), static_cast<float>(w) * f) : 0.0f;
    const float fillHalfW = fillW * 0.5f;
    const float fillCx = fillHalfW;
    const float fillCornerStartX = std::max(0.0f, fillHalfW - r);

    std::vector<DWORD> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    for (int y = 0; y < h; ++y) {
        const float py = std::fabs((static_cast<float>(y) + 0.5f) - cy);
        const float qy = py - cornerStartY;
        DWORD* row = pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        for (int x = 0; x < w; ++x) {
            const float px = std::fabs((static_cast<float>(x) + 0.5f) - cx);
            const float qx = px - cornerStartX;
            const float dist = (qx > 0.0f && qy > 0.0f)
                ? (std::sqrt(qx * qx + qy * qy) - r)
                : (std::max(qx, qy) - r);
            const float outerAlpha = std::clamp(0.5f - dist, 0.0f, 1.0f);
            if (outerAlpha <= 0.0f) {
                row[x] = qiewer::editorshell::PackBgra(baseColor);
                continue;
            }
            COLORREF interior = trackColor;
            if (fillW > 0.0f) {
                const float fpx = std::fabs((static_cast<float>(x) + 0.5f) - fillCx);
                const float fqx = fpx - fillCornerStartX;
                const float fdist = (fqx > 0.0f && qy > 0.0f)
                    ? (std::sqrt(fqx * fqx + qy * qy) - r)
                    : (std::max(fqx, qy) - r);
                const float fillAlpha = std::clamp(0.5f - fdist, 0.0f, 1.0f);
                if (fillAlpha > 0.0f) {
                    interior = qiewer::editorshell::BlendColorRef(trackColor, fillColor, fillAlpha);
                }
            }
            row[x] = qiewer::editorshell::PackBgra(
                qiewer::editorshell::BlendColorRef(baseColor, interior, outerAlpha));
        }
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(dc, 0, 0, w, h, 0, 0, w, h, pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
}

LRESULT CALLBACK BatchProgressSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<DialogState*>(refData);
    switch (message) {
    case PBM_SETRANGE32:
        if (state) {
            state->progressRange = std::max(1, static_cast<int>(lParam));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case PBM_SETPOS:
        if (state) {
            state->progressPos = std::max(0, static_cast<int>(wParam));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_NCCALCSIZE:
        return 0;
    case WM_NCPAINT:
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc && state) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                std::size_t failed = 0u;
                std::size_t cancelled = 0u;
                std::size_t completed = 0u;
                for (const auto& row : state->rows) {
                    if (row.stage == RowStage::Completed) ++completed;
                    else if (row.stage == RowStage::Failed) ++failed;
                    else if (row.stage == RowStage::Cancelled) ++cancelled;
                }
                // Project only existing terminal row states. Inspection alone is
                // not a completed conversion and must keep the normal accent.
                const bool settled = !state->workerBusy && state->hasRun &&
                    !state->rows.empty() && completed + failed + cancelled == state->rows.size();
                const COLORREF fill = !settled ? kAccentColor
                    : failed > 0u ? kErrorColor
                    : cancelled > 0u ? kMutedTextColor : kSuccessColor;
                const float fraction = state->progressRange > 0
                    ? static_cast<float>(state->progressPos) / static_cast<float>(state->progressRange)
                    : 0.0f;
                PaintSmoothProgressBar(dc, w, h, fraction, kCardColor, kProgressTrackColor,
                    fill);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, BatchProgressSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void PickInputFiles(DialogState& state);

LRESULT CALLBACK BatchEmptySubclassProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<DialogState*>(refData);
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc && state) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC memDc = CreateCompatibleDC(dc);
                HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
                HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                const bool offscreen = memDc && memBmp && oldBmp;
                if (memDc && !offscreen) {
                    if (memBmp) DeleteObject(memBmp);
                    DeleteDC(memDc);
                    memDc = nullptr;
                    memBmp = nullptr;
                }
                HDC targetDc = offscreen ? memDc : dc;
                const RECT surface{0, 0, w, h};
                if (state->cardBackground) FillRect(targetDc, &surface, state->cardBackground);

                const bool interactive = !state->workerBusy && !state->closePending &&
                    !IsAutoExportIntent(*state);
                const int boxW = std::min(w - Scale(*state, 28), Scale(*state, 480));
                const int boxH = std::min(h - Scale(*state, 16), Scale(*state, 182));
                if (boxW >= Scale(*state, 200) && boxH >= Scale(*state, 108)) {
                    const int left = (w - boxW) / 2;
                    const int top = (h - boxH) / 2;
                    const RECT box{left, top, left + boxW, top + boxH};
                    const COLORREF boxFill = (state->emptyHovered && interactive)
                        ? qiewer::editorshell::kToolSelectedFill : RGB(248, 250, 252);
                    const float radius = static_cast<float>(Scale(*state, 12));
                    qiewer::editorshell::PaintSmoothRoundRect(
                        targetDc, box, radius, kCardColor, true, boxFill, false, 0, 0.0f);

                    RECT borderRc = box;
                    InflateRect(&borderRc, -1, -1);
                    HPEN dashPen = CreatePen(PS_DASH, 1,
                        (state->emptyHovered && interactive) ? kFocusBorderColor : kControlBorderColor);
                    const HGDIOBJ oldPen = SelectObject(targetDc, dashPen);
                    const HGDIOBJ oldBrush = SelectObject(targetDc, GetStockObject(NULL_BRUSH));
                    const int diam = Scale(*state, 22);
                    RoundRect(targetDc, borderRc.left, borderRc.top, borderRc.right, borderRc.bottom,
                        diam, diam);
                    SelectObject(targetDc, oldBrush);
                    SelectObject(targetDc, oldPen);
                    DeleteObject(dashPen);

                    const int badgeSide = Scale(*state, 46);
                    const int badgeX = (w - badgeSide) / 2;
                    const int badgeY = top + (boxH - Scale(*state, 118)) / 2;
                    const RECT badge{badgeX, badgeY, badgeX + badgeSide, badgeY + badgeSide};
                    qiewer::editorshell::PaintSmoothRoundRect(
                        targetDc, badge, static_cast<float>(Scale(*state, 12)),
                        boxFill, true, qiewer::editorshell::kBrandLightFill, false, 0, 0.0f);
                    const int iconExtent = Scale(*state, 24);
                    const RECT iconRc{
                        badgeX + (badgeSide - iconExtent) / 2,
                        badgeY + (badgeSide - iconExtent) / 2,
                        badgeX + (badgeSide + iconExtent) / 2,
                        badgeY + (badgeSide + iconExtent) / 2};
                    if (!state->glyphCache.Draw(targetDc, iconRc,
                            qiewer::lucide::Icon::Images, kAccentColor)) {
                        qiewer::lucide::Draw(targetDc, iconRc,
                            qiewer::lucide::Icon::Images, kAccentColor);
                    }

                    SetBkMode(targetDc, TRANSPARENT);
                    RECT titleRc{left + Scale(*state, 16), badge.bottom + Scale(*state, 12),
                        box.right - Scale(*state, 16), badge.bottom + Scale(*state, 36)};
                    SetTextColor(targetDc, kTextColor);
                    const HGDIOBJ oldEmph = SelectObject(targetDc,
                        state->emphasisFont ? state->emphasisFont : state->font);
                    DrawTextW(targetDc, L"还没有待转换的图片", -1, &titleRc,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    SelectObject(targetDc, oldEmph);

                    RECT subRc{left + Scale(*state, 16), titleRc.bottom + Scale(*state, 4),
                        box.right - Scale(*state, 16), titleRc.bottom + Scale(*state, 26)};
                    SetTextColor(targetDc, kMutedTextColor);
                    const HGDIOBJ oldBody = SelectObject(targetDc, state->font);
                    DrawTextW(targetDc, L"点击此处选择文件，或直接将图片 / 文件夹拖到此窗口", -1, &subRc,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                    SelectObject(targetDc, oldBody);

                    RECT noteRc{left + Scale(*state, 16), subRc.bottom + Scale(*state, 2),
                        box.right - Scale(*state, 16), subRc.bottom + Scale(*state, 22)};
                    SetTextColor(targetDc, RGB(148, 141, 134));
                    const HGDIOBJ oldSmall = SelectObject(targetDc,
                        state->smallFont ? state->smallFont : state->font);
                    DrawTextW(targetDc, L"支持 JPG、PNG、BMP、TIFF、PSD、AI、RAW 等格式 · 保留原文件", -1,
                        &noteRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                    SelectObject(targetDc, oldSmall);
                } else {
                    SetBkMode(targetDc, TRANSPARENT);
                    SetTextColor(targetDc, kMutedTextColor);
                    const HGDIOBJ oldFont = SelectObject(targetDc, state->font);
                    RECT textRc = surface;
                    DrawTextW(targetDc, L"还没有图片。点击“添加图片…”或把图片拖到此窗口。", -1,
                        &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    SelectObject(targetDc, oldFont);
                }

                if (offscreen) {
                    BitBlt(dc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldBmp);
                    DeleteObject(memBmp);
                    DeleteDC(memDc);
                }
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (state && !state->emptyHovered) {
            state->emptyHovered = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        {
            TRACKMOUSEEVENT tracking{};
            tracking.cbSize = sizeof(tracking);
            tracking.dwFlags = TME_LEAVE;
            tracking.hwndTrack = hwnd;
            TrackMouseEvent(&tracking);
        }
        break;
    case WM_MOUSELEAVE:
        if (state && state->emptyHovered) {
            state->emptyHovered = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case WM_SETCURSOR:
        if (state && !state->workerBusy && !state->closePending && !IsAutoExportIntent(*state)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP:
        if (state && !state->workerBusy && !state->closePending && !IsAutoExportIntent(*state)) {
            PickInputFiles(*state);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, BatchEmptySubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void RemoveSelected(DialogState& state);

void UpdateHoveredActionRow(DialogState& state, int newRow) {
    if (state.hoveredActionRow == newRow) return;
    const int oldRow = state.hoveredActionRow;
    state.hoveredActionRow = newRow;
    if (!state.fileList) return;
    for (int rowIdx : {oldRow, newRow}) {
        if (rowIdx < 0 || static_cast<std::size_t>(rowIdx) >= state.rows.size()) continue;
        RECT cell{};
        if (ListView_GetSubItemRect(state.fileList, rowIdx, kOutputActionColumn, LVIR_BOUNDS, &cell)) {
            InvalidateRect(state.fileList, &cell, FALSE);
        }
    }
}

void ShowRowContextMenu(DialogState& state, int rowIndex, POINT screenPt) {
    if (!state.fileList || rowIndex < 0 ||
        static_cast<std::size_t>(rowIndex) >= state.rows.size()) {
        return;
    }
    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    const bool openable = HasOpenableOutput(row);
    const bool hasDetails = HasRowDetails(row);
    const bool canRemove = !state.workerBusy && !state.closePending &&
        !IsAutoExportIntent(state) && ListView_GetSelectedCount(state.fileList) > 0;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    if (openable) {
        AppendMenuW(menu, MF_STRING, kMenuOpenOutput, L"打开输出文件");
        AppendMenuW(menu, MF_STRING, kMenuRevealOutput, L"在资源管理器中显示输出");
    }
    AppendMenuW(menu, MF_STRING, kMenuRevealSource, L"在资源管理器中显示源文件");
    if (hasDetails) {
        AppendMenuW(menu, MF_STRING, kMenuShowDetails, L"查看任务详情…");
    }
    if (canRemove) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuRemoveSelected, L"移除选中项");
    }

    const UINT cmd = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        screenPt.x, screenPt.y, 0, state.hwnd, nullptr);
    DestroyMenu(menu);

    switch (cmd) {
        case kMenuOpenOutput:
            OpenRowOutput(state, rowIndex);
            break;
        case kMenuRevealOutput:
            if (openable) RevealInExplorer(state, row.result.outputPath);
            break;
        case kMenuRevealSource:
            RevealInExplorer(state, row.path);
            break;
        case kMenuShowDetails:
            ShowRowDetails(state, rowIndex);
            break;
        case kMenuRemoveSelected:
            RemoveSelected(state);
            break;
        default:
            break;
    }
}

LRESULT CALLBACK BatchListSubclassProc(HWND hwnd, UINT message, WPARAM wParam,
    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<DialogState*>(refData);
    switch (message) {
    case WM_KEYDOWN:
        if (state) {
            if (wParam == VK_DELETE && !state->workerBusy && !state->closePending &&
                !IsAutoExportIntent(*state)) {
                RemoveSelected(*state);
                return 0;
            }
            if ((wParam == 'A' || wParam == 'a') && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                ListView_SetItemState(hwnd, -1, LVIS_SELECTED, LVIS_SELECTED);
                return 0;
            }
        }
        break;
    case WM_MOUSEMOVE:
        if (state) {
            POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            LVHITTESTINFO hit{};
            hit.pt = pt;
            const int row = ListView_SubItemHitTest(hwnd, &hit);
            const int nextHover = (row >= 0 && hit.iSubItem == kOutputActionColumn &&
                PointInOutputActionButton(*state, row, pt)) ? row : -1;
            UpdateHoveredActionRow(*state, nextHover);
            TRACKMOUSEEVENT tracking{};
            tracking.cbSize = sizeof(tracking);
            tracking.dwFlags = TME_LEAVE;
            tracking.hwndTrack = hwnd;
            TrackMouseEvent(&tracking);
        }
        break;
    case WM_MOUSELEAVE:
        if (state) UpdateHoveredActionRow(*state, -1);
        break;
    case WM_SETCURSOR:
        if (state && LOWORD(lParam) == HTCLIENT) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
                LVHITTESTINFO hit{};
                hit.pt = pt;
                const int row = ListView_SubItemHitTest(hwnd, &hit);
                if (row >= 0 && hit.iSubItem == kOutputActionColumn &&
                    PointInOutputActionButton(*state, row, pt)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
        }
        break;
    case WM_CONTEXTMENU:
        if (state && !state->rows.empty()) {
            POINT screenPt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            int targetRow = -1;
            if (screenPt.x == -1 && screenPt.y == -1) {
                targetRow = ListView_GetNextItem(hwnd, -1, LVNI_FOCUSED);
                if (targetRow < 0) targetRow = ListView_GetNextItem(hwnd, -1, LVNI_SELECTED);
                if (targetRow >= 0) {
                    RECT rc{};
                    ListView_GetItemRect(hwnd, targetRow, &rc, LVIR_BOUNDS);
                    POINT clientPt{rc.left + Scale(*state, 40), (rc.top + rc.bottom) / 2};
                    ClientToScreen(hwnd, &clientPt);
                    screenPt = clientPt;
                }
            } else {
                POINT clientPt = screenPt;
                ScreenToClient(hwnd, &clientPt);
                LVHITTESTINFO hit{};
                hit.pt = clientPt;
                targetRow = ListView_HitTest(hwnd, &hit);
                if (targetRow >= 0 && ListView_GetItemState(hwnd, targetRow, LVIS_SELECTED) == 0) {
                    ListView_SetItemState(hwnd, -1, 0, LVIS_SELECTED);
                    ListView_SetItemState(hwnd, targetRow, LVIS_SELECTED | LVIS_FOCUSED,
                        LVIS_SELECTED | LVIS_FOCUSED);
                }
            }
            if (targetRow >= 0) {
                ShowRowContextMenu(*state, targetRow, screenPt);
                return 0;
            }
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, BatchListSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void DrawStatusBadgeCell(const DialogState& state, HDC dc, int rowIndex,
                         const RECT& cell, COLORREF rowBg) {
    if (!dc || rowIndex < 0 || static_cast<std::size_t>(rowIndex) >= state.rows.size()) return;
    HBRUSH bgBrush = CreateSolidBrush(rowBg);
    FillRect(dc, &cell, bgBrush);
    DeleteObject(bgBrush);

    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    const std::wstring text = StageText(row);
    COLORREF pillFill = kNeutralBadgeBgColor;
    COLORREF textColor = kMutedTextColor;
    switch (row.stage) {
        case RowStage::Completed:
            pillFill = kSuccessBgColor;
            textColor = kSuccessColor;
            break;
        case RowStage::Failed:
            pillFill = kErrorBgColor;
            textColor = kErrorColor;
            break;
        case RowStage::Inspecting:
        case RowStage::Converting:
            pillFill = kWorkingBgColor;
            textColor = kWorkingColor;
            break;
        case RowStage::Ready:
            if (!row.preview.error.empty()) {
                pillFill = kErrorBgColor;
                textColor = kErrorColor;
            } else {
                pillFill = kNeutralBadgeBgColor;
                textColor = kMutedTextColor;
            }
            break;
        case RowStage::Cancelled:
            pillFill = kNeutralBadgeBgColor;
            // Cancelled is a readable result, not a disabled control.
            textColor = kMutedTextColor;
            break;
        case RowStage::WaitingInspection:
            pillFill = kNeutralBadgeBgColor;
            textColor = kMutedTextColor;
            break;
    }

    const int cellW = cell.right - cell.left;
    const int cellH = cell.bottom - cell.top;
    const int pillW = std::min(cellW - Scale(state, 10), Scale(state, 74));
    const int pillH = std::min(cellH - Scale(state, 10), Scale(state, 24));
    if (pillW <= 0 || pillH <= 0) return;

    RECT pill{
        cell.left + (cellW - pillW) / 2,
        cell.top + (cellH - pillH) / 2,
        cell.left + (cellW - pillW) / 2 + pillW,
        cell.top + (cellH - pillH) / 2 + pillH
    };
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, pill, static_cast<float>(pillH) * 0.5f,
        rowBg, true, pillFill, false, 0, 0.0f);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);
    const HGDIOBJ oldFont = SelectObject(dc,
        state.smallFont ? state.smallFont : state.font);
    DrawTextW(dc, text.c_str(), -1, &pill,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
}

void DrawOutputActionCell(const DialogState& state, HDC dc, int rowIndex,
                          const RECT& cell, COLORREF rowBg) {
    if (!dc) return;
    HBRUSH bgBrush = CreateSolidBrush(rowBg);
    FillRect(dc, &cell, bgBrush);
    DeleteObject(bgBrush);

    RECT button{};
    if (!GetOutputActionButtonRect(state, rowIndex, button)) return;
    const BatchRow& row = state.rows[static_cast<std::size_t>(rowIndex)];
    const bool isErrorDetail = HasFailedDetailsButton(row);
    const bool hovered = state.hoveredActionRow == rowIndex;

    const COLORREF fill = isErrorDetail
        ? (hovered ? RGB(251, 224, 221) : kErrorBgColor)
        : (hovered ? qiewer::editorshell::kToolSelectedFill : kCardColor);
    const COLORREF border = isErrorDetail
        ? (hovered ? kErrorColor : kErrorBorderColor)
        : (hovered ? kFocusBorderColor : kControlBorderColor);
    const COLORREF textColor = isErrorDetail
        ? kErrorColor
        : (hovered ? qiewer::editorshell::kToolSelectedText : kTextColor);

    qiewer::editorshell::PaintSmoothRoundRect(
        dc, button, static_cast<float>(Scale(state, 6)),
        rowBg, true, fill, true, border, 1.0f);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);
    const HGDIOBJ oldFont = SelectObject(dc,
        state.emphasisFont ? state.emphasisFont : state.font);
    DrawTextW(dc, isErrorDetail ? L"详情" : L"打开", -1, &button,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

LRESULT HandleQualitySliderCustomDraw(const DialogState& state, const NMCUSTOMDRAW* cd) {
    if (!cd) return CDRF_DODEFAULT;
    if (cd->dwDrawStage == CDDS_PREPAINT) {
        return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    }
    if (cd->dwDrawStage == CDDS_POSTPAINT) {
        if (GetFocus() == state.qualitySlider && IsWindowEnabled(state.qualitySlider)) {
            RECT focus{}; GetClientRect(state.qualitySlider, &focus);
            InflateRect(&focus, -1, -1);
            DrawFocusRect(cd->hdc, &focus);
        }
        return CDRF_DODEFAULT;
    }
    if (cd->dwDrawStage != CDDS_ITEMPREPAINT) {
        return CDRF_DODEFAULT;
    }
    const bool disabled = !IsWindowEnabled(state.qualitySlider);
    if (cd->dwItemSpec == TBCD_CHANNEL) {
        RECT client{};
        GetClientRect(state.qualitySlider, &client);
        FillRect(cd->hdc, &client, state.cardBackground);

        RECT ch = cd->rc;
        const int trackH = std::max(2, Scale(state, 2));
        const int cy = (ch.top + ch.bottom) / 2;
        RECT track{ch.left, cy - trackH / 2, ch.right, cy + (trackH + 1) / 2};
        const float r = static_cast<float>(trackH) * 0.5f;
        qiewer::editorshell::PaintSmoothRoundRect(
            cd->hdc, track, r,
            kCardColor, true, kProgressTrackColor, false, 0, 0.0f);

        RECT thumbRc{};
        SendMessageW(state.qualitySlider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumbRc));
        const LONG thumbCenter = (thumbRc.left + thumbRc.right) / 2;
        if (thumbCenter > track.left) {
            RECT active{track.left, track.top, std::min(track.right, thumbCenter), track.bottom};
            qiewer::editorshell::PaintSmoothRoundRect(
                cd->hdc, active, r,
                kCardColor, true, disabled ? qiewer::editorshell::kTextDisabled : kAccentColor,
                false, 0, 0.0f);
        }
        return CDRF_SKIPDEFAULT;
    }
    if (cd->dwItemSpec == TBCD_THUMB) {
        RECT t = cd->rc;
        const int d = std::min(std::max(1, static_cast<int>(std::min(t.right - t.left, t.bottom - t.top))), Scale(state, 10));
        const float cx = static_cast<float>(t.left + t.right) * 0.5f;
        const float cy = static_cast<float>(t.top + t.bottom) * 0.5f;
        const COLORREF fill = disabled ? qiewer::editorshell::kTextDisabled
            : ((cd->uItemState & CDIS_SELECTED) ? kAccentPressedColor
                : ((cd->uItemState & CDIS_HOT) ? kAccentHoverColor : kAccentColor));
        // Composite onto the actual channel, rather than erasing it with a square.
        qiewer::editorshell::PaintSmoothCircle(cd->hdc, cx, cy,
            static_cast<float>(d) * 0.5f, fill);
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

LRESULT HandleBatchCustomDraw(DialogState& state, NMHDR* notification) {
    if (!notification || notification->code != NM_CUSTOMDRAW) return CDRF_DODEFAULT;
    if (notification->hwndFrom == state.qualitySlider) {
        return HandleQualitySliderCustomDraw(
            state, reinterpret_cast<const NMCUSTOMDRAW*>(notification));
    }
    const HWND header = state.fileList ? ListView_GetHeader(state.fileList) : nullptr;
    if (notification->hwndFrom == header) {
        auto* draw = reinterpret_cast<NMCUSTOMDRAW*>(notification);
        if (draw->dwDrawStage == CDDS_PREPAINT) {
            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        }
        if (draw->dwDrawStage == CDDS_POSTPAINT) {
            const int count = Header_GetItemCount(header);
            RECT headerRc{};
            GetClientRect(header, &headerRc);
            int rightEdge = headerRc.left;
            if (count > 0) {
                RECT lastRc{};
                if (Header_GetItemRect(header, count - 1, &lastRc)) {
                    rightEdge = lastRc.right;
                }
            }
            if (rightEdge < headerRc.right) {
                RECT tail{rightEdge, headerRc.top, headerRc.right, headerRc.bottom};
                HBRUSH fill = CreateSolidBrush(kHeaderBgColor);
                FillRect(draw->hdc, &tail, fill);
                DeleteObject(fill);
                HPEN divider = CreatePen(PS_SOLID, 1, kCardBorderColor);
                const HGDIOBJ oldPen = SelectObject(draw->hdc, divider);
                MoveToEx(draw->hdc, tail.left, tail.bottom - 1, nullptr);
                LineTo(draw->hdc, tail.right, tail.bottom - 1);
                SelectObject(draw->hdc, oldPen);
                DeleteObject(divider);
            }
            return CDRF_DODEFAULT;
        }
        if (draw->dwDrawStage == CDDS_ITEMPREPAINT) {
            RECT item = draw->rc;
            HBRUSH fill = CreateSolidBrush(kHeaderBgColor);
            FillRect(draw->hdc, &item, fill);
            DeleteObject(fill);
            HPEN divider = CreatePen(PS_SOLID, 1, kCardBorderColor);
            const HGDIOBJ oldPen = SelectObject(draw->hdc, divider);
            MoveToEx(draw->hdc, item.left, item.bottom - 1, nullptr);
            LineTo(draw->hdc, item.right, item.bottom - 1);
            SelectObject(draw->hdc, oldPen);
            DeleteObject(divider);

            wchar_t text[96]{};
            HDITEMW headerItem{};
            headerItem.mask = HDI_TEXT;
            headerItem.pszText = text;
            headerItem.cchTextMax = static_cast<int>(std::size(text));
            Header_GetItem(header, static_cast<int>(draw->dwItemSpec), &headerItem);
            RECT textRect = item;
            textRect.left += Scale(state, 10);
            textRect.right -= Scale(state, 8);
            SetBkMode(draw->hdc, TRANSPARENT);
            SetTextColor(draw->hdc, kMutedTextColor);
            const HGDIOBJ oldFont = SelectObject(draw->hdc, state.font);
            const UINT align = (draw->dwItemSpec == kStatusColumn || draw->dwItemSpec == kOutputActionColumn)
                ? DT_CENTER : ((draw->dwItemSpec == 2 || draw->dwItemSpec == 3 ||
                    draw->dwItemSpec == 5 || draw->dwItemSpec == 6) ? DT_RIGHT : DT_LEFT);
            DrawTextW(draw->hdc, text, -1, &textRect,
                align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(draw->hdc, oldFont);
            return CDRF_SKIPDEFAULT;
        }
        return CDRF_DODEFAULT;
    }
    if (notification->hwndFrom != state.fileList) return CDRF_DODEFAULT;

    auto* draw = reinterpret_cast<NMLVCUSTOMDRAW*>(notification);
    if (draw->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
        const int index = static_cast<int>(draw->nmcd.dwItemSpec);
        const bool selected = ListView_GetItemState(state.fileList, index, LVIS_SELECTED) != 0;
        const COLORREF background = selected ? kRowSelectedColor
            : ((index & 1) ? kRowAltColor : kCardColor);
        draw->clrText = kTextColor;
        draw->clrTextBk = background;
        // Native hot tracking can repaint only part of an item. Painting a
        // whole-row background here erases text/icons outside that repaint,
        // which the control is then entitled to leave untouched. Supply colors
        // only for default subitems and draw badges/buttons inside their exact
        // subitem bounds.
        return CDRF_NOTIFYSUBITEMDRAW;
    }
    if ((draw->nmcd.dwDrawStage & (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) ==
        (CDDS_ITEMPREPAINT | CDDS_SUBITEM)) {
        const int index = static_cast<int>(draw->nmcd.dwItemSpec);
        const bool selected = ListView_GetItemState(state.fileList, index, LVIS_SELECTED) != 0;
        const COLORREF background = selected ? kRowSelectedColor
            : ((index & 1) ? kRowAltColor : kCardColor);

        if (draw->iSubItem == kStatusColumn) {
            RECT cell{};
            if (ListView_GetSubItemRect(state.fileList, index, kStatusColumn, LVIR_BOUNDS, &cell)) {
                DrawStatusBadgeCell(state, draw->nmcd.hdc, index, cell, background);
                return CDRF_SKIPDEFAULT;
            }
        }
        if (draw->iSubItem == kOutputActionColumn) {
            RECT cell{};
            if (ListView_GetSubItemRect(state.fileList, index, kOutputActionColumn, LVIR_BOUNDS, &cell)) {
                DrawOutputActionCell(state, draw->nmcd.hdc, index, cell, background);
                return CDRF_SKIPDEFAULT;
            }
        }

        COLORREF textColor = kTextColor;
        if (index >= 0 && static_cast<std::size_t>(index) < state.rows.size()) {
            const BatchRow& row = state.rows[static_cast<std::size_t>(index)];
            if (draw->iSubItem == 4) {
                textColor = kTextColor;
            } else if (draw->iSubItem == 6 && row.stage == RowStage::Completed &&
                       row.preview.bytes > 0u && row.result.bytes > 0u &&
                       row.result.bytes < row.preview.bytes) {
                textColor = kSuccessColor;
            }
        }
        draw->clrText = textColor;
        draw->clrTextBk = background;
        return CDRF_DODEFAULT;
    }
    return CDRF_DODEFAULT;
}

void AddListColumns(DialogState& state) {
    if (!state.fileList) return;
    constexpr std::array<const wchar_t*, 9> headings = {
        L"文件", L"源格式", L"源尺寸", L"源大小", L"目标格式", L"目标尺寸",
        L"目标大小", L"任务状态", L"操作"};
    for (int i = 0; i < static_cast<int>(headings.size()); ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(headings[static_cast<std::size_t>(i)]);
        column.cx = 120;
        column.iSubItem = i;
        if (i == kStatusColumn || i == kOutputActionColumn) {
            column.mask |= LVCF_FMT;
            column.fmt = LVCFMT_CENTER;
        } else if (i == 2 || i == 3 || i == 5 || i == 6) {
            column.mask |= LVCF_FMT;
            column.fmt = LVCFMT_RIGHT;
        }
        ListView_InsertColumn(state.fileList, i, &column);
    }
}

void LayoutColumns(DialogState& state, int width) {
    if (!state.fileList) return;
    const int fixed[] = {
        Scale(state, 52),
        Scale(state, 80),
        Scale(state, 62),
        Scale(state, 72),
        Scale(state, 82),
        Scale(state, 92),
        Scale(state, 84),
        Scale(state, kOutputActionColumnWidthLogical)};
    int fixedSum = 0;
    for (int value : fixed) fixedSum += value;
    // Reserve room for the vertical scrollbar when the queue fills while
    // guaranteeing all columns fit inside the ListView at minimum width.
    const int vscroll = GetSystemMetricsForDpi(SM_CXVSCROLL, state.dpi);
    const int maxFittingFileWidth = std::max(0, width - fixedSum);
    int fileWidth = std::max(Scale(state, 136), width - vscroll - fixedSum);
    fileWidth = std::min(fileWidth, maxFittingFileWidth);
    ListView_SetColumnWidth(state.fileList, 0, fileWidth);
    for (int i = 0; i < static_cast<int>(std::size(fixed)); ++i) {
        ListView_SetColumnWidth(state.fileList, i + 1, fixed[i]);
    }
}

void SetListThumbnail(DialogState& state, BatchRow& row);

void RebuildImageList(DialogState& state) {
    if (!state.fileList) return;
    if (state.imageList) {
        ListView_SetImageList(state.fileList, nullptr, LVSIL_SMALL);
        ImageList_Destroy(state.imageList);
        state.imageList = nullptr;
    }
    const int side = std::max(32, Scale(state, kThumbnailLogicalSize));
    state.imageList = ImageList_Create(side, side, ILC_COLOR32,
        std::max(8, static_cast<int>(state.rows.size()) + 1), 8);
    HBITMAP placeholder = CreatePlaceholderBitmap(side);
    if (state.imageList && placeholder) {
        ImageList_Add(state.imageList, placeholder, nullptr);
    }
    if (placeholder) DeleteObject(placeholder);
    for (auto& row : state.rows) row.imageIndex = -1;
    if (state.imageList) {
        for (auto& row : state.rows) {
            HBITMAP image = row.preview.thumbnail;
            HBITMAP fallback = nullptr;
            if (!image) {
                fallback = CreatePlaceholderBitmap(side);
                image = fallback;
            }
            row.imageIndex = ImageList_Add(state.imageList, image, nullptr);
            if (row.imageIndex < 0) row.imageIndex = 0;
            if (fallback) DeleteObject(fallback);
        }
    }
    ListView_SetImageList(state.fileList, state.imageList, LVSIL_SMALL);
    for (auto& row : state.rows) SetListThumbnail(state, row);
}

void UpdateListItem(DialogState& state, std::size_t index) {
    if (!state.fileList || index >= state.rows.size()) return;
    BatchRow& row = state.rows[index];
    const auto* format = FormatInfo(state.options.format);
    std::array<std::wstring, 9> text = {
        DisplayFileName(row.path),
        ExtensionText(row.path),
        SourceDimensionText(row),
        FormatBytes(row.preview.bytes),
        IsAutoExportIntent(state)
            ? (row.result.success ? FormatResultExtensionText(row) : L"PNG / JPG（自动）")
            : (row.result.success && row.result.outputPaths.size() > 1u
                ? FormatResultExtensionText(row) : format->label),
        TargetDimensionText(state, row),
        FormatResultBytesText(row),
        StageText(row),
        HasOpenableOutput(row) ? L"打开" : (HasFailedDetailsButton(row) ? L"详情" : L""),
    };
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_IMAGE;
    item.iItem = static_cast<int>(index);
    item.iSubItem = 0;
    item.pszText = const_cast<LPWSTR>(text[0].c_str());
    item.iImage = row.imageIndex >= 0 ? row.imageIndex : 0;
    if (ListView_GetItemCount(state.fileList) <= item.iItem) {
        ListView_InsertItem(state.fileList, &item);
    } else {
        ListView_SetItem(state.fileList, &item);
    }
    for (int column = 1; column < static_cast<int>(text.size()); ++column) {
        ListView_SetItemText(state.fileList, static_cast<int>(index), column,
            const_cast<LPWSTR>(text[static_cast<std::size_t>(column)].c_str()));
    }
}

void UpdateEmptyState(DialogState& state) {
    if (!state.emptyLabel) return;
    ShowWindow(state.emptyLabel, state.rows.empty() ? SW_SHOW : SW_HIDE);
    if (state.fileList) ShowWindow(state.fileList, SW_SHOW);
}

void RebuildList(DialogState& state) {
    if (!state.fileList) return;
    ListView_DeleteAllItems(state.fileList);
    for (std::size_t i = 0; i < state.rows.size(); ++i) UpdateListItem(state, i);
    UpdateEmptyState(state);
}

void UpdateSummary(DialogState& state) {
    std::size_t completed = 0u;
    std::size_t failed = 0u;
    std::size_t cancelled = 0u;
    for (const auto& row : state.rows) {
        if (row.stage == RowStage::Completed) ++completed;
        else if (row.stage == RowStage::Failed) ++failed;
        else if (row.stage == RowStage::Cancelled) ++cancelled;
    }
    const std::size_t total = state.rows.size();
    const std::size_t pending = total >= completed + failed + cancelled
        ? total - completed - failed - cancelled : 0u;
    std::wstring summary;
    if (total == 0u) {
        summary = L"共 0 项 · 添加或拖入图片开始转换";
    } else {
        summary = L"共 " + std::to_wstring(total) + L" 项 · 已完成 " +
            std::to_wstring(completed) + L"；失败 " + std::to_wstring(failed);
        if (cancelled > 0u) summary += L"；已取消 " + std::to_wstring(cancelled);
        if (pending > 0u) summary += L"；待处理 " + std::to_wstring(pending);
        if (state.workerBusy && state.cancelRequested.load(std::memory_order_acquire)) {
            summary += L"（正在取消剩余任务；已完成文件保留）";
        } else if (state.workerBusy) {
            summary += L"（正在后台处理）";
        }
    }
    SetWindowTextSafe(state.summary, summary);
    if (state.hwnd && !IsAutoExportIntent(state)) {
        SetWindowTextSafe(state.hwnd, state.rows.size() <= 1u ? L"转换与导出" : L"批量转换与导出");
    }
    if (state.progress) {
        const int totalProgress = static_cast<int>(std::min<std::size_t>(
            state.progressTotal, static_cast<std::size_t>(INT_MAX)));
        const int completedProgress = static_cast<int>(std::min<std::size_t>(
            state.progressCompleted, static_cast<std::size_t>(INT_MAX)));
        const int range = std::max(1, totalProgress);
        const int pos = std::min(completedProgress, range);
        if (range != state.lastProgressRange) {
            SendMessageW(state.progress, PBM_SETRANGE32, 0, range);
            state.lastProgressRange = range;
        }
        if (pos != state.lastProgressPos) {
            SendMessageW(state.progress, PBM_SETPOS, pos, 0);
            state.lastProgressPos = pos;
        }
        // The worker can settle after its final progress event, with the
        // same position/range. Repaint the result color on that transition.
        InvalidateRect(state.progress, nullptr, FALSE);
    }
}

void SetBusyControls(DialogState& state) {
    const bool autoExport = IsAutoExportIntent(state);
    const bool busy = state.workerBusy || state.closePending;
    const BOOL manualEnabled = (!busy && !autoExport) ? TRUE : FALSE;
    const bool wantDrops = !busy && !autoExport;
    const bool acceptsDrops = (GetWindowLongPtrW(state.hwnd, GWL_EXSTYLE) & WS_EX_ACCEPTFILES) != 0;
    if (acceptsDrops != wantDrops) DragAcceptFiles(state.hwnd, wantDrops ? TRUE : FALSE);
    for (HWND control : {state.formatCombo, state.maxLongEdgeEdit,
                         state.sizeLimitEdit, state.sizeLimitUnit,
                         state.outputDirectoryEdit, state.browseOutputButton,
                         state.addButton}) {
        SetWindowEnabledSafe(control, manualEnabled);
    }
    const bool hasSelection = state.fileList && ListView_GetSelectedCount(state.fileList) > 0;
    SetWindowEnabledSafe(state.removeButton, (manualEnabled && hasSelection) ? TRUE : FALSE);
    SetWindowEnabledSafe(state.clearButton, (manualEnabled && !state.rows.empty()) ? TRUE : FALSE);

    if (state.startButton) {
        const bool canStart = !state.rows.empty() && !busy;
        SetWindowEnabledSafe(state.startButton, canStart ? TRUE : FALSE);
        bool attempted = false;
        bool allCompleted = !state.rows.empty();
        for (const auto& row : state.rows) {
            attempted = attempted || row.conversionAttempted;
            allCompleted = allCompleted && (row.stage == RowStage::Completed);
        }
        const wchar_t* label = allCompleted ? L"全部已完成"
            : (attempted ? L"重试未成功项目" : L"开始转换");
        SetWindowTextSafe(state.startButton, label);
    }
    if (state.cancelButton) {
        SetWindowEnabledSafe(state.cancelButton, state.workerBusy && !state.closePending &&
            !state.cancelRequested.load(std::memory_order_acquire) ? TRUE : FALSE);
        if (!state.workerBusy) SetWindowTextSafe(state.cancelButton, L"取消剩余任务");
    }
    SetWindowEnabledSafe(state.closeButton, TRUE);
    const BOOL qualityEnabled = !autoExport && !busy &&
        SelectedFormat(state) == BatchConversionFormat::Jpeg ? TRUE : FALSE;
    SetWindowEnabledSafe(state.qualityLabel, qualityEnabled);
    SetWindowEnabledSafe(state.qualityEdit, qualityEnabled);
    SetWindowEnabledSafe(state.qualitySuffix, qualityEnabled);
    if (state.qualitySlider) {
        const bool wasSliderEnabled = IsWindowEnabled(state.qualitySlider) != FALSE;
        const bool wantSliderEnabled = qualityEnabled != FALSE;
        if (wasSliderEnabled != wantSliderEnabled) {
            EnableWindow(state.qualitySlider, qualityEnabled);
            InvalidateRect(state.qualitySlider, nullptr, TRUE);
        }
    }
    if (state.alphaNotice) {
        std::wstring noticeText;
        if (autoExport) {
            noticeText = L"透明图导出 PNG，其余导出 JPG。保持原尺寸，保存到源文件夹，重名自动编号。";
        } else if (!state.validationError.empty()) {
            noticeText = state.validationError;
        } else {
            const bool jpeg = SelectedFormat(state) == BatchConversionFormat::Jpeg;
            noticeText = jpeg
                ? L"JPG 的透明区域填充为白色。保留原图，重名自动编号。"
                : L"无损编码。保留原图，重名自动编号。";
        }
        SetWindowTextSafe(state.alphaNotice, noticeText);
        if (!IsWindowVisible(state.alphaNotice)) ShowWindow(state.alphaNotice, SW_SHOW);
    }
    if (state.hoveredControl && !IsWindowEnabled(state.hoveredControl)) {
        const HWND previous = state.hoveredControl;
        state.hoveredControl = nullptr;
        InvalidateRect(previous, nullptr, FALSE);
    }
}

void SetFontForControl(DialogState& state, HWND control, HFONT font = nullptr) {
    HFONT chosen = font ? font : state.font;
    if (control && chosen) SendMessageW(control, WM_SETFONT,
        reinterpret_cast<WPARAM>(chosen), TRUE);
}

void RecreateFont(DialogState& state) {
    const UINT dpi = std::max<UINT>(96u, state.dpi);
    const auto create = [&](int logicalDip) {
        return CreateFontW(
            -MulDiv(logicalDip, static_cast<int>(dpi), 96),
            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    };
    HFONT font = create(fasticc::UiTypography::body);
    HFONT emphasisFont = create(fasticc::UiTypography::body);
    HFONT titleFont = create(fasticc::UiTypography::section);
    HFONT smallFont = create(fasticc::UiTypography::auxiliary);
    if (!font || !emphasisFont || !titleFont || !smallFont) {
        for (HFONT replacement : {font, emphasisFont, titleFont, smallFont}) {
            if (replacement) DeleteObject(replacement);
        }
        return; // Keep every old font alive if this DPI allocation is incomplete.
    }

    const auto previous = std::array<HFONT, 4>{
        state.font, state.emphasisFont, state.titleFont, state.smallFont};
    state.font = font;
    state.emphasisFont = emphasisFont;
    state.titleFont = titleFont;
    state.smallFont = smallFont;

    for (HWND control : {
             state.formatLabel, state.formatCombo, state.qualityLabel, state.qualityEdit,
             state.qualitySuffix, state.maxLongEdgeLabel, state.maxLongEdgeEdit,
             state.maxLongEdgeSuffix, state.sizeLimitLabel, state.sizeLimitEdit,
             state.sizeLimitUnit, state.sizeLimitHint, state.outputLabel, state.outputDirectoryEdit,
             state.browseOutputButton, state.addButton, state.removeButton, state.clearButton,
             state.fileList, state.emptyLabel, state.progress, state.summary,
             state.startButton, state.cancelButton, state.closeButton}) {
        SetFontForControl(state, control);
    }
    SetFontForControl(state, state.alphaNotice, state.smallFont);
    if (state.fileList) {
        const HWND header = ListView_GetHeader(state.fileList);
        if (header) SendMessageW(header, WM_SETFONT,
            reinterpret_cast<WPARAM>(state.emphasisFont), TRUE);
    }
    // All native controls have accepted the new fonts; only now release the old set.
    for (HFONT oldFont : previous) if (oldFont) DeleteObject(oldFont);
}

void LayoutControls(DialogState& state, int clientWidth, int clientHeight, bool force = false) {
    if (!state.hwnd || clientWidth <= 0 || clientHeight <= 0) return;
    if (!force && clientWidth == state.lastLayoutWidth &&
        clientHeight == state.lastLayoutHeight &&
        state.dpi == state.lastLayoutDpi) {
        return;
    }
    state.lastLayoutWidth = clientWidth;
    state.lastLayoutHeight = clientHeight;
    state.lastLayoutDpi = state.dpi;
    const int margin = Scale(state, 16);
    const int gap = Scale(state, 12);
    const int colGap = Scale(state, 14);
    const int controlHeight = Scale(state, qiewer::editorshell::kInputHeight);
    const int buttonHeight = Scale(state, 34);
    const int cardRight = clientWidth - margin;
    const int sourceNoteSpace = Scale(state, IsAutoExportIntent(state) ? 0 : 22);
    const int settingsTop = margin;
    const int settingsBottom = settingsTop + Scale(state, 184) + sourceNoteSpace;
    const int taskTop = settingsBottom + gap;
    const int footerBottom = clientHeight - margin;
    const int footerTop = footerBottom - Scale(state, 84);
    const int taskBottom = footerTop - gap;

    state.settingsCard = {margin, settingsTop, cardRight, settingsBottom};
    state.taskCard = {margin, taskTop, cardRight, taskBottom};
    state.footerCard = {margin, footerTop, cardRight, footerBottom};

    const int contentLeft = margin + Scale(state, 18);
    const int contentRight = cardRight - Scale(state, 18);
    const int contentWidth = std::max(0, contentRight - contentLeft);
    struct PendingPlacement {
        HWND control = nullptr;
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
    };
    std::vector<PendingPlacement> placements;
    placements.reserve(27);
    const auto place = [&placements](HWND control, int x, int y, int width, int height) {
        if (!control) return;
        placements.push_back(PendingPlacement{
            control, x, y, std::max(0, width), std::max(0, height)});
    };

    const int comboFieldHeight = std::max(16, controlHeight - Scale(state, 6));
    const int comboDropItemHeight = std::max(20, Scale(state, 28));
    for (HWND combo : {state.formatCombo, state.sizeLimitUnit}) {
        if (combo) {
            SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), comboFieldHeight);
            SendMessageW(combo, CB_SETITEMHEIGHT, 0, comboDropItemHeight);
        }
    }

    const int availCols = std::max(0, contentWidth - 3 * colGap);
    const int wFormat = std::clamp(availCols * 18 / 100, Scale(state, 128), Scale(state, 170));
    const int wQuality = std::clamp(availCols * 28 / 100, Scale(state, 186), Scale(state, 286));
    const int wLongEdge = std::clamp(availCols * 26 / 100, Scale(state, 178), Scale(state, 250));
    const int wSizeLimit = std::max(Scale(state, 180), availCols - wFormat - wQuality - wLongEdge);

    const int xFormat = contentLeft;
    const int xQuality = xFormat + wFormat + colGap;
    const int xLongEdge = xQuality + wQuality + colGap;
    const int xSizeLimit = xLongEdge + wLongEdge + colGap;

    const int labelY = settingsTop + Scale(state, 42) + sourceNoteSpace;
    const int fieldY = labelY + Scale(state, 23);
    const int labelH = Scale(state, 20);

    // Column 1: Target format
    place(state.formatLabel, xFormat, labelY, wFormat, labelH);
    RECT comboBounds{};
    GetWindowRect(state.formatCombo, &comboBounds);
    const int comboHeight = comboBounds.bottom - comboBounds.top;
    const int comboY = fieldY + (comboHeight > 0 ? std::max(0, (controlHeight - comboHeight) / 2) : 0);
    place(state.formatCombo, xFormat, comboY, wFormat, Scale(state, 200));

    // Keep the label, track and numeric field on one line when the column has room.
    const int qualityEditW = Scale(state, 52);
    const int qualitySuffixW = Scale(state, 18);
    const int qualityLabelW = Scale(state, 70);
    const bool qualityInline = wQuality >= qualityLabelW + qualityEditW + qualitySuffixW + Scale(state, 80);
    const int trackX = xQuality + (qualityInline ? qualityLabelW : 0);
    place(state.qualityLabel, xQuality, qualityInline ? fieldY : labelY,
        qualityInline ? qualityLabelW : wQuality, qualityInline ? controlHeight : labelH);
    const int sliderW = std::max(Scale(state, 48), xQuality + wQuality - trackX - qualityEditW - qualitySuffixW - Scale(state, 4) * 2);
    const int qualityEditX = trackX + sliderW + Scale(state, 4);
    place(state.qualitySlider, trackX, fieldY + Scale(state, 2), sliderW, controlHeight - Scale(state, 4));
    place(state.qualityEdit, qualityEditX, fieldY, qualityEditW, controlHeight);
    place(state.qualitySuffix, qualityEditX + qualityEditW + Scale(state, 4), fieldY,
        qualitySuffixW, controlHeight);

    // Column 3: Max long edge
    place(state.maxLongEdgeLabel, xLongEdge, labelY, wLongEdge, labelH);
    const int longEdgeEditW = Scale(state, 70);
    place(state.maxLongEdgeEdit, xLongEdge, fieldY, longEdgeEditW, controlHeight);
    const int longEdgeSuffixX = xLongEdge + longEdgeEditW + Scale(state, 6);
    place(state.maxLongEdgeSuffix, longEdgeSuffixX, fieldY,
        std::max(0, xLongEdge + wLongEdge - longEdgeSuffixX), controlHeight);

    // Column 4: Size limit + unit + hint
    place(state.sizeLimitLabel, xSizeLimit, labelY, wSizeLimit, labelH);
    const int sizeEditW = Scale(state, 64);
    const int unitW = Scale(state, 56);
    const int unitX = xSizeLimit + sizeEditW + Scale(state, 6);
    const int hintX = unitX + unitW + Scale(state, 6);
    place(state.sizeLimitEdit, xSizeLimit, fieldY, sizeEditW, controlHeight);
    place(state.sizeLimitUnit, unitX, comboY, unitW, Scale(state, 120));
    place(state.sizeLimitHint, hintX, fieldY, std::max(0, contentRight - hintX), controlHeight);

    // Output directory row
    const int outputY = fieldY + controlHeight + Scale(state, 12);
    const int outputX = contentLeft + Scale(state, 72);
    const int browseWidth = Scale(state, 86);
    const int browseX = contentRight - browseWidth;
    place(state.outputLabel, contentLeft, outputY, outputX - contentLeft, controlHeight);
    place(state.outputDirectoryEdit, outputX, outputY, browseX - gap - outputX, controlHeight);
    place(state.browseOutputButton, browseX, outputY, browseWidth, controlHeight);
    place(state.alphaNotice, contentLeft, outputY + controlHeight + Scale(state, 6),
        contentWidth, Scale(state, 22));

    // Task header buttons
    const int taskActionsY = taskTop + Scale(state, 10);
    const int clearW = Scale(state, 64);
    const int removeW = Scale(state, 88);
    const int addW = Scale(state, 112);
    const int clearX = contentRight - clearW;
    const int removeX = clearX - Scale(state, 8) - removeW;
    const int addX = removeX - Scale(state, 8) - addW;
    place(state.addButton, addX, taskActionsY, addW, buttonHeight);
    place(state.removeButton, removeX, taskActionsY, removeW, buttonHeight);
    place(state.clearButton, clearX, taskActionsY, clearW, buttonHeight);

    // File list inside rounded frame
    const int listLeft = margin + Scale(state, 16);
    const int listTop = taskTop + Scale(state, 54);
    const int listRight = cardRight - Scale(state, 16);
    const int listBottom = std::max(listTop + 2, taskBottom - Scale(state, 14));
    state.listRect = {listLeft, listTop, listRight, listBottom};
    const int listInnerW = std::max(0, (listRight - listLeft) - 2);
    const int listInnerH = std::max(0, (listBottom - listTop) - 2);
    place(state.fileList, listLeft + 1, listTop + 1, listInnerW, listInnerH);
    const int headerHeight = Scale(state, 32);
    place(state.emptyLabel, listLeft + Scale(state, 12), listTop + 1 + headerHeight,
        std::max(0, listInnerW - Scale(state, 24)),
        std::max(0, listInnerH - headerHeight - Scale(state, 8)));
    LayoutColumns(state, listInnerW);

    for (HWND control : {state.qualityEdit, state.maxLongEdgeEdit,
                         state.sizeLimitEdit, state.outputDirectoryEdit}) {
        if (control) {
            SetWindowPos(control, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }

    // Footer
    const int footerY = footerTop + Scale(state, 44);
    const int startWidth = Scale(state, 132);
    const int cancelWidth = Scale(state, 110);
    const int closeWidth = Scale(state, 72);
    const int startX = contentRight - startWidth;
    const int cancelX = startX - Scale(state, 8) - cancelWidth;
    const int closeX = cancelX - Scale(state, 8) - closeWidth;
    // Always reserve two text lines, even when the queue is empty. Large
    // mixed-result counts and the cancellation message can wrap without
    // moving the progress bar or the action buttons.
    place(state.summary, contentLeft, footerTop + Scale(state, 5), contentWidth, Scale(state, 36));
    place(state.closeButton, closeX, footerY, closeWidth, buttonHeight);
    place(state.cancelButton, cancelX, footerY, cancelWidth, buttonHeight);
    place(state.startButton, startX, footerY, startWidth, buttonHeight);
    const int progressHeight = Scale(state, 8);
    place(state.progress, contentLeft, footerY + (buttonHeight - progressHeight) / 2,
        std::max(Scale(state, 80), closeX - contentLeft - gap * 2), progressHeight);
    constexpr UINT kDeferFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS;
    bool deferredOk = false;
    if (!placements.empty()) {
        if (HDWP hdwp = BeginDeferWindowPos(static_cast<int>(placements.size()))) {
            for (const PendingPlacement& p : placements) {
                hdwp = DeferWindowPos(hdwp, p.control, nullptr, p.x, p.y, p.width, p.height, kDeferFlags);
                if (!hdwp) break;
            }
            if (hdwp && EndDeferWindowPos(hdwp)) {
                deferredOk = true;
            }
        }
        if (!deferredOk) {
            for (const PendingPlacement& p : placements) {
                SetWindowPos(p.control, nullptr, p.x, p.y, p.width, p.height, kDeferFlags);
            }
        }
    }
    for (HWND control : {state.qualityEdit, state.maxLongEdgeEdit,
                         state.sizeLimitEdit, state.outputDirectoryEdit}) {
        if (control) {
            SetWindowPos(control, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
    // Resizing changes every rounded card's bounds; SWP_NOCOPYBITS prevents
    // stale child bits and SWP_FRAMECHANGED refreshes custom edit borders, so
    // only the dialog background/card area needs invalidation here.
    InvalidateRect(state.hwnd, nullptr, FALSE);
}

void PushEvent(DialogState& state, UiEvent event) {
    std::lock_guard<std::mutex> lock(state.eventMutex);
    state.events.emplace_back(std::move(event));
}

BatchConversionPreview MakeInspectFailure(const std::wstring& message) {
    BatchConversionPreview result;
    result.error = message;
    return result;
}

BatchConversionResult MakeConvertFailure(const std::wstring& message, bool cancelled = false) {
    BatchConversionResult result;
    result.error = message;
    result.cancelled = cancelled;
    return result;
}

void RunWorker(DialogState* state, std::uint64_t runId, WorkerMode mode,
               BatchConversionOptions options, BatchConversionCallbacks callbacks,
               std::vector<WorkerTask> tasks) {
    const BatchConversionCancellationProbe shouldCancel = [state]() {
        return state->cancelRequested.load(std::memory_order_acquire);
    };
    std::atomic<std::size_t> nextIndex{0u};
    const auto workerBody = [&]() {
        std::shared_ptr<void> threadContext;
        if (callbacks.createWorkerThreadContext) {
            try {
                threadContext = callbacks.createWorkerThreadContext();
            } catch (...) {
            }
        }
        for (;;) {
            if (shouldCancel()) break;
            const std::size_t idx = nextIndex.fetch_add(1u, std::memory_order_relaxed);
            if (idx >= tasks.size()) break;
            const WorkerTask& task = tasks[idx];
            if (task.inspect) {
                UiEvent started;
                started.kind = UiEventKind::InspectStarted;
                started.runId = runId;
                started.rowId = task.rowId;
                PushEvent(*state, std::move(started));
                BatchConversionPreview preview;
                try {
                    preview = callbacks.inspect
                        ? callbacks.inspect(task.path, shouldCancel)
                        : MakeInspectFailure(L"未提供图片检查回调。");
                } catch (...) {
                    preview = MakeInspectFailure(L"检查图片时发生异常。");
                }
                UiEvent completed;
                completed.kind = UiEventKind::InspectCompleted;
                completed.cancelled = shouldCancel();
                completed.runId = runId;
                completed.rowId = task.rowId;
                completed.preview = std::move(preview);
                PushEvent(*state, std::move(completed));
                if (shouldCancel()) break;
            }
            if (task.convert) {
                if (shouldCancel()) break;
                UiEvent started;
                started.kind = UiEventKind::ConvertStarted;
                started.runId = runId;
                started.rowId = task.rowId;
                PushEvent(*state, std::move(started));
                BatchConversionResult result;
                try {
                    result = callbacks.convert
                        ? callbacks.convert(task.path, options, shouldCancel)
                        : MakeConvertFailure(L"未提供图片转换回调。");
                } catch (...) {
                    result = MakeConvertFailure(L"转换图片时发生异常。");
                }
                UiEvent completed;
                completed.kind = UiEventKind::ConvertCompleted;
                completed.runId = runId;
                completed.rowId = task.rowId;
                completed.result = std::move(result);
                PushEvent(*state, std::move(completed));
            }
        }
        threadContext.reset();
    };

    const std::size_t hwCores = std::max<std::size_t>(1u, std::thread::hardware_concurrency());
    const std::size_t maxParallelWorkers = std::min<std::size_t>({tasks.size(), 4u, hwCores});
    std::vector<std::thread> helpers;
    if (maxParallelWorkers > 1u) {
        helpers.reserve(maxParallelWorkers - 1u);
        for (std::size_t w = 1u; w < maxParallelWorkers; ++w) {
            try {
                helpers.emplace_back(workerBody);
            } catch (...) {
                break;
            }
        }
    }
    workerBody();
    for (auto& helper : helpers) {
        if (helper.joinable()) helper.join();
    }

    UiEvent finished;
    finished.kind = UiEventKind::WorkerFinished;
    finished.runId = runId;
    finished.rowId = static_cast<std::uint64_t>(mode);
    PushEvent(*state, std::move(finished));
    state->workerDone.store(true, std::memory_order_release);
}

void SetListThumbnail(DialogState& state, BatchRow& row) {
    if (!state.imageList || row.imageIndex < 0) return;
    const int side = std::max(32, Scale(state, kThumbnailLogicalSize));
    HBITMAP bitmap = row.preview.thumbnail;
    if (!bitmap) {
        HBITMAP placeholder = CreatePlaceholderBitmap(side);
        if (placeholder) {
            ImageList_Replace(state.imageList, row.imageIndex, placeholder, nullptr);
            DeleteObject(placeholder);
        }
        return;
    }

    const float radius = std::max(4.0f, static_cast<float>(side) * 0.11f);
    HBITMAP fitted = CreateThumbnailTileBitmap(side, radius);
    BITMAP source{};
    if (fitted && GetObjectW(bitmap, sizeof(source), &source) &&
        source.bmWidth > 0 && source.bmHeight > 0) {
        HDC destinationDc = CreateCompatibleDC(nullptr);
        HDC sourceDc = CreateCompatibleDC(nullptr);
        if (destinationDc && sourceDc) {
            const HGDIOBJ oldDestination = SelectObject(destinationDc, fitted);
            const HGDIOBJ oldSource = SelectObject(sourceDc, bitmap);
            const int innerPad = std::max(6, side / 8);
            const double factor = static_cast<double>(side - innerPad * 2) /
                static_cast<double>(std::max(source.bmWidth, source.bmHeight));
            const int width = std::max(1, static_cast<int>(source.bmWidth * factor));
            const int height = std::max(1, static_cast<int>(source.bmHeight * factor));
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            AlphaBlend(destinationDc, (side - width) / 2, (side - height) / 2,
                width, height, sourceDc, 0, 0, source.bmWidth, source.bmHeight, blend);
            SelectObject(sourceDc, oldSource);
            SelectObject(destinationDc, oldDestination);
        }
        if (sourceDc) DeleteDC(sourceDc);
        if (destinationDc) DeleteDC(destinationDc);
    }
    if (fitted) {
        ImageList_Replace(state.imageList, row.imageIndex, fitted, nullptr);
        DeleteObject(fitted);
    } else {
        ImageList_Replace(state.imageList, row.imageIndex, bitmap, nullptr);
    }
}

void ApplyPreview(DialogState& state, BatchRow& row, BatchConversionPreview preview) {
    DestroyPreview(row.preview);
    row.preview = std::move(preview);
    row.inspectionFinished = true;
    row.stage = RowStage::Ready;
    SetListThumbnail(state, row);
}

void MarkPendingCancelled(DialogState& state) {
    for (const std::uint64_t id : state.activeTaskIds) {
        BatchRow* row = FindRow(state, id);
        if (!row || row->stage == RowStage::Completed || row->stage == RowStage::Failed ||
            row->stage == RowStage::Cancelled) continue;
        row->stage = RowStage::Cancelled;
        ++state.progressCompleted;
        const auto index = static_cast<std::size_t>(row - state.rows.data());
        UpdateListItem(state, index);
    }
}

bool DrainEvents(DialogState& state) {
    std::deque<UiEvent> events;
    {
        std::lock_guard<std::mutex> lock(state.eventMutex);
        events.swap(state.events);
    }
    const bool hadEvents = !events.empty();
    for (auto& event : events) {
        if (event.runId != state.activeRunId) {
            DestroyPreview(event.preview);
            continue;
        }
        if (event.kind == UiEventKind::WorkerFinished) {
            state.workerFinishSeen = true;
            continue;
        }
        BatchRow* row = FindRow(state, event.rowId);
        if (!row) {
            DestroyPreview(event.preview);
            continue;
        }
        const auto index = static_cast<std::size_t>(row - state.rows.data());
        switch (event.kind) {
            case UiEventKind::InspectStarted:
                row->stage = RowStage::Inspecting;
                UpdateListItem(state, index);
                break;
            case UiEventKind::InspectCompleted:
                if (event.cancelled) {
                    DestroyPreview(event.preview);
                    if (row->stage != RowStage::Completed && row->stage != RowStage::Failed &&
                        row->stage != RowStage::Cancelled) {
                        row->stage = RowStage::Cancelled;
                        ++state.progressCompleted;
                    }
                } else {
                    ApplyPreview(state, *row, std::move(event.preview));
                }
                UpdateListItem(state, index);
                break;
            case UiEventKind::ConvertStarted:
                row->stage = RowStage::Converting;
                row->conversionAttempted = true;
                UpdateListItem(state, index);
                break;
            case UiEventKind::ConvertCompleted:
                row->result = std::move(event.result);
                if (row->result.sourceWidth > 0u && row->result.sourceHeight > 0u) {
                    row->preview.width = row->result.sourceWidth;
                    row->preview.height = row->result.sourceHeight;
                }
                if (row->preview.bytes == 0u && row->result.sourceBytes > 0u) {
                    row->preview.bytes = row->result.sourceBytes;
                }
                if (row->result.success) row->stage = RowStage::Completed;
                else if (row->result.cancelled) row->stage = RowStage::Cancelled;
                else row->stage = RowStage::Failed;
                ++state.progressCompleted;
                UpdateListItem(state, index);
                break;
            case UiEventKind::WorkerFinished:
                break;
        }
    }
    if (hadEvents) UpdateSummary(state);
    return hadEvents;
}

void HandleOptionChange(DialogState& state);

void ReapWorkerIfReady(DialogState& state) {
    if (!state.worker.joinable() || !state.workerDone.load(std::memory_order_acquire) ||
        !state.workerFinishSeen) return;
    const bool wasCancelled = state.cancelRequested.load(std::memory_order_acquire);
    state.worker.join();
    state.workerBusy = false;
    state.workerFinishSeen = false;
    if (wasCancelled) MarkPendingCancelled(state);
    state.cancelRequested.store(false, std::memory_order_release);
    if (state.closePending) {
        state.activeTaskIds.clear();
        UpdateSummary(state);
        if (state.hwnd && IsWindow(state.hwnd)) DestroyWindow(state.hwnd);
        return;
    }
    state.activeTaskIds.clear();
    if (wasCancelled) state.suppressAutomaticInspection = true;
    // A synthetic edit/drop or a shell dialog can still deliver an option
    // notification while controls are disabled.  Reconcile those values only
    // after the worker has stopped so old target data cannot remain visible.
    HandleOptionChange(state);
    UpdateSummary(state);
    SetBusyControls(state);
    if (state.workerMode == WorkerMode::Inspect) {
        bool pendingInspection = false;
        for (const auto& row : state.rows) {
            pendingInspection |= !row.inspectionFinished && row.stage != RowStage::Cancelled;
        }
        if (pendingInspection && state.hwnd) {
            SetTimer(state.hwnd, kUiTimer, kUiTimerPeriodMs, nullptr);
        }
    }
}

void StartWorker(DialogState& state, WorkerMode mode, std::vector<WorkerTask> tasks) {
    if (tasks.empty() || state.workerBusy || state.closePending) return;
    if (state.worker.joinable()) {
        if (!state.workerDone.load(std::memory_order_acquire)) return;
        state.worker.join();
        state.workerDone.store(false, std::memory_order_release);
    }
    state.workerMode = mode;
    state.workerBusy = true;
    state.workerFinishSeen = false;
    state.cancelRequested.store(false, std::memory_order_release);
    state.activeRunId += 1u;
    if (state.activeRunId == 0u) state.activeRunId = 1u;
    state.activeTaskIds.clear();
    for (const auto& task : tasks) state.activeTaskIds.push_back(task.rowId);
    state.progressTotal = mode == WorkerMode::Convert ? tasks.size() : 0u;
    state.progressCompleted = 0u;
    const std::uint64_t runId = state.activeRunId;
    const BatchConversionOptions options = state.options;
    const BatchConversionCallbacks callbacks = state.callbacks;
    state.workerDone.store(false, std::memory_order_release);
    state.worker = std::thread([&state, runId, mode, options, callbacks = std::move(callbacks),
                                tasks = std::move(tasks)]() mutable {
        RunWorker(&state, runId, mode, options, std::move(callbacks), std::move(tasks));
    });
    if (state.hwnd) SetTimer(state.hwnd, kUiTimer, kUiTimerPeriodMs, nullptr);
    SetWindowTextSafe(state.cancelButton, L"取消剩余任务");
    SetBusyControls(state);
    UpdateSummary(state);
}

void StartPendingInspection(DialogState& state) {
    if (state.workerBusy || state.closePending || state.suppressAutomaticInspection) return;
    std::vector<WorkerTask> tasks;
    for (const auto& row : state.rows) {
        if (!row.inspectionFinished && row.stage != RowStage::Cancelled) {
            tasks.push_back({row.id, row.path, true, false});
        }
    }
    StartWorker(state, WorkerMode::Inspect, std::move(tasks));
}

void InvalidateTargetResults(DialogState& state) {
    for (std::size_t i = 0; i < state.rows.size(); ++i) {
        BatchRow& row = state.rows[i];
        row.result = {};
        row.conversionAttempted = false;
        if (row.inspectionFinished) row.stage = RowStage::Ready;
        else row.stage = RowStage::WaitingInspection;
        UpdateListItem(state, i);
    }
    state.hasRun = false;
    UpdateSummary(state);
    SetBusyControls(state);
}

void SyncQualitySliderFromEdit(DialogState& state) {
    if (!state.qualitySlider || state.suppressQualitySync) return;
    if (state.options.format != BatchConversionFormat::Jpeg) return;
    if (!state.qualityValid) return;
    const int clamped = std::clamp(state.options.quality, 1, 100);
    const LRESULT current = SendMessageW(state.qualitySlider, TBM_GETPOS, 0, 0);
    if (current != clamped) {
        state.suppressQualitySync = true;
        SendMessageW(state.qualitySlider, TBM_SETPOS, TRUE, clamped);
        state.suppressQualitySync = false;
    }
}

void HandleOptionChange(DialogState& state) {
    if (state.suppressOptionChange || state.workerBusy) return;
    BatchConversionOptions next;
    const OptionsValidationResult validation = ReadOptionsDetailed(state, next);
    const bool prevQ = state.qualityValid;
    const bool prevL = state.maxLongEdgeValid;
    const bool prevS = state.sizeLimitValid;
    const bool prevNoticeErr = !state.validationError.empty();
    state.qualityValid = validation.qualityValid;
    state.maxLongEdgeValid = validation.maxLongEdgeValid;
    state.sizeLimitValid = validation.sizeLimitValid;
    state.validationError = validation.error;

    if (prevQ != state.qualityValid && state.qualityEdit) {
        RedrawWindow(state.qualityEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
    if (prevL != state.maxLongEdgeValid && state.maxLongEdgeEdit) {
        RedrawWindow(state.maxLongEdgeEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
    if (prevS != state.sizeLimitValid && state.sizeLimitEdit) {
        RedrawWindow(state.sizeLimitEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
    if (prevNoticeErr != !state.validationError.empty() && state.alphaNotice) {
        InvalidateRect(state.alphaNotice, nullptr, TRUE);
    }

    const bool changed = next.format != state.options.format || next.quality != state.options.quality ||
        next.maxLongEdge != state.options.maxLongEdge ||
        next.maxOutputBytes != state.options.maxOutputBytes ||
        next.outputDirectory != state.options.outputDirectory;
    state.options = std::move(next);
    SyncQualitySliderFromEdit(state);
    if (changed) InvalidateTargetResults(state);
    SetBusyControls(state);
}

void StartConversion(DialogState& state) {
    if (state.workerBusy || state.rows.empty()) return;
    BatchConversionOptions options;
    std::wstring error;
    const bool valid = ReadOptions(state, options, &error);
    const bool changed = options.format != state.options.format || options.quality != state.options.quality ||
        options.maxLongEdge != state.options.maxLongEdge ||
        options.maxOutputBytes != state.options.maxOutputBytes ||
        options.outputDirectory != state.options.outputDirectory;
    state.options = options;
    if (changed) InvalidateTargetResults(state);
    if (!valid) {
        ShowCenteredMessageBox(state.hwnd, error.c_str(), L"转换与导出", MB_OK | MB_ICONWARNING);
        return;
    }

    if (!IsAutoExportIntent(state) && !options.outputDirectory.empty()) {
        const DWORD dirAttr = GetFileAttributesW(options.outputDirectory.c_str());
        if (dirAttr == INVALID_FILE_ATTRIBUTES) {
            const std::wstring prompt = L"输出目录不存在：\n" + options.outputDirectory +
                L"\n\n是否立即创建该文件夹？";
            const int choice = ShowCenteredMessageBox(state.hwnd, prompt.c_str(),
                L"转换与导出", MB_YESNO | MB_ICONQUESTION);
            if (choice != IDYES) {
                if (state.outputDirectoryEdit) SetFocus(state.outputDirectoryEdit);
                return;
            }
            std::error_code ec;
            if (!std::filesystem::create_directories(options.outputDirectory, ec) &&
                !std::filesystem::is_directory(options.outputDirectory, ec)) {
                ShowCenteredMessageBox(state.hwnd,
                    (L"无法创建输出目录：\n" + options.outputDirectory).c_str(),
                    L"转换与导出", MB_OK | MB_ICONWARNING);
                if (state.outputDirectoryEdit) SetFocus(state.outputDirectoryEdit);
                return;
            }
        } else if ((dirAttr & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
            ShowCenteredMessageBox(state.hwnd,
                (L"输出路径指向一个文件而不是文件夹，请选择有效的输出目录：\n" +
                    options.outputDirectory).c_str(),
                L"转换与导出", MB_OK | MB_ICONWARNING);
            if (state.outputDirectoryEdit) SetFocus(state.outputDirectoryEdit);
            return;
        }
    }

    std::vector<WorkerTask> tasks;
    for (const auto& row : state.rows) {
        if (row.stage == RowStage::Completed) continue;
        tasks.push_back({row.id, row.path, !IsAutoExportIntent(state) && !row.inspectionFinished, true});
    }
    if (tasks.empty()) {
        ShowCenteredMessageBox(state.hwnd, L"所有项目都已成功转换。", L"转换与导出",
            MB_OK | MB_ICONINFORMATION);
        return;
    }
    state.hasRun = true;
    state.suppressAutomaticInspection = false;
    StartWorker(state, WorkerMode::Convert, std::move(tasks));
}

void CancelWorker(DialogState& state) {
    if (!state.workerBusy) return;
    state.cancelRequested.store(true, std::memory_order_release);
    if (state.cancelButton) {
        SetWindowEnabledSafe(state.cancelButton, FALSE);
        SetWindowTextSafe(state.cancelButton, L"正在取消剩余…");
    }
    UpdateSummary(state);
}

void RequestClose(DialogState& state) {
    if (state.workerBusy) {
        state.closePending = true;
        CancelWorker(state);
        SetWindowTextSafe(state.closeButton, L"等待取消…");
        SetBusyControls(state);
        return;
    }
    if (state.hwnd && IsWindow(state.hwnd)) DestroyWindow(state.hwnd);
}

bool AddPaths(DialogState& state, const std::vector<std::wstring>& paths) {
    if (state.workerBusy || state.closePending) return false;
    bool added = false;
    for (const auto& path : paths) {
        if (path.empty()) continue;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const std::wstring key = CanonicalPathKey(path);
        if (key.empty() || !state.pathKeys.insert(key).second) continue;
        BatchRow row;
        row.id = state.nextRowId++;
        if (row.id == 0u) row.id = state.nextRowId++;
        row.path = path;
        row.stage = RowStage::WaitingInspection;
        state.rows.emplace_back(std::move(row));
        added = true;
    }
    if (added) {
        state.suppressAutomaticInspection = false;
        RebuildImageList(state);
        RebuildList(state);
        UpdateSummary(state);
        if (!IsAutoExportIntent(state)) StartPendingInspection(state);
        SetBusyControls(state);
    }
    return added;
}

void RemoveSelected(DialogState& state) {
    if (state.workerBusy || !state.fileList) return;
    std::vector<std::size_t> selected;
    for (int index = -1;;) {
        index = ListView_GetNextItem(state.fileList, index, LVNI_SELECTED);
        if (index < 0) break;
        if (static_cast<std::size_t>(index) < state.rows.size()) selected.push_back(static_cast<std::size_t>(index));
    }
    if (selected.empty()) return;
    std::sort(selected.rbegin(), selected.rend());
    for (const std::size_t index : selected) {
        if (index >= state.rows.size()) continue;
        state.pathKeys.erase(CanonicalPathKey(state.rows[index].path));
        DestroyRow(state.rows[index]);
        state.rows.erase(state.rows.begin() + static_cast<std::ptrdiff_t>(index));
    }
    state.hoveredActionRow = -1;
    RebuildImageList(state);
    RebuildList(state);
    UpdateSummary(state);
    SetBusyControls(state);
}

void ClearRows(DialogState& state) {
    if (state.workerBusy) return;
    for (auto& row : state.rows) DestroyRow(row);
    state.rows.clear();
    state.pathKeys.clear();
    state.hoveredActionRow = -1;
    RebuildImageList(state);
    RebuildList(state);
    UpdateSummary(state);
    SetBusyControls(state);
}

void BrowseOutputDirectory(DialogState& state) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = apartment == S_OK || apartment == S_FALSE;
    if (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE) {
        IFileOpenDialog* dialog = nullptr;
        const HRESULT createHr = CoCreateInstance(
            CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (SUCCEEDED(createHr) && dialog) {
            DWORD options = 0;
            if (SUCCEEDED(dialog->GetOptions(&options))) {
                dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            }
            dialog->SetTitle(L"选择输出目录（留空则使用源文件目录）");
            const std::wstring current = TrimDirectoryInput(WindowText(state.outputDirectoryEdit));
            if (!current.empty()) {
                IShellItem* initial = nullptr;
                if (SUCCEEDED(SHCreateItemFromParsingName(
                        current.c_str(), nullptr, IID_PPV_ARGS(&initial))) && initial) {
                    dialog->SetFolder(initial);
                    initial->Release();
                }
            }
            if (SUCCEEDED(dialog->Show(state.hwnd))) {
                IShellItem* selected = nullptr;
                if (SUCCEEDED(dialog->GetResult(&selected)) && selected) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(selected->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                        SetWindowTextSafe(state.outputDirectoryEdit, path);
                        HandleOptionChange(state);
                        CoTaskMemFree(path);
                    }
                    selected->Release();
                }
            }
            dialog->Release();
            if (uninitialize) CoUninitialize();
            return;
        }
        if (dialog) dialog->Release();
    }

    BROWSEINFOW browse{};
    browse.hwndOwner = state.hwnd;
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    browse.lpszTitle = L"选择输出目录（留空则使用源文件目录）";
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&browse);
    if (!item) {
        if (uninitialize) CoUninitialize();
        return;
    }
    wchar_t path[MAX_PATH]{};
    if (SHGetPathFromIDListW(item, path)) {
        SetWindowTextSafe(state.outputDirectoryEdit, path);
        HandleOptionChange(state);
    }
    CoTaskMemFree(item);
    if (uninitialize) CoUninitialize();
}

void PickInputFiles(DialogState& state) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize = apartment == S_OK || apartment == S_FALSE;
    if (SUCCEEDED(apartment) || apartment == RPC_E_CHANGED_MODE) {
        IFileOpenDialog* dialog = nullptr;
        const HRESULT createHr = CoCreateInstance(
            CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (SUCCEEDED(createHr) && dialog) {
            DWORD options = 0;
            if (SUCCEEDED(dialog->GetOptions(&options))) {
                dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST |
                    FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
            }
            // Admission belongs to the existing decoder; a second extension whitelist
            // here would hide formats that decoder updates already support.
            const COMDLG_FILTERSPEC filter[] = {
                {L"所有文件（可添加图片）", L"*.*"},
            };
            dialog->SetFileTypes(1u, filter);
            dialog->SetTitle(L"添加图片");
            std::vector<std::wstring> paths;
            if (SUCCEEDED(dialog->Show(state.hwnd))) {
                IShellItemArray* items = nullptr;
                if (SUCCEEDED(dialog->GetResults(&items)) && items) {
                    DWORD count = 0;
                    if (SUCCEEDED(items->GetCount(&count))) {
                        paths.reserve(count);
                        for (DWORD i = 0; i < count; ++i) {
                            IShellItem* item = nullptr;
                            if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                                PWSTR filePath = nullptr;
                                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &filePath)) && filePath) {
                                    paths.emplace_back(filePath);
                                    CoTaskMemFree(filePath);
                                }
                                item->Release();
                            }
                        }
                    }
                    items->Release();
                }
            }
            dialog->Release();
            if (uninitialize) CoUninitialize();
            if (!paths.empty()) AddPaths(state, paths);
            return;
        }
        if (dialog) dialog->Release();
    }
    if (uninitialize) CoUninitialize();

    std::vector<wchar_t> buffer(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = state.hwnd;
    dialog.lpstrFilter = L"所有文件（可添加图片）\0*.*\0\0";
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST |
        OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    dialog.lpstrTitle = L"添加图片";
    if (!GetOpenFileNameW(&dialog)) return;
    std::vector<std::wstring> paths;
    const wchar_t* cursor = buffer.data();
    std::wstring first(cursor);
    cursor += first.size() + 1u;
    if (*cursor == L'\0') {
        paths.push_back(std::move(first));
    } else {
        while (*cursor) {
            std::wstring full = first;
            if (!full.empty() && full.back() != L'\\') full.push_back(L'\\');
            full += cursor;
            paths.push_back(std::move(full));
            cursor += wcslen(cursor) + 1u;
        }
    }
    AddPaths(state, paths);
}

void HandleDropFiles(DialogState& state, HDROP drop) {
    const UINT count = DragQueryFileW(drop, 0xffffffffu, nullptr, 0);
    std::vector<std::wstring> paths;
    paths.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(static_cast<std::size_t>(length) + 1u, L'\0');
        DragQueryFileW(drop, i, path.data(), length + 1u);
        path.resize(length);
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            std::vector<std::wstring> folderFiles;
            std::error_code ec;
            for (const auto& entry : std::filesystem::directory_iterator(
                    path, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (ec) break;
                if (folderFiles.size() >= kMaxDropFilesPerFolder) break;
                if (!entry.is_regular_file(ec)) continue;
                const std::wstring entryPath = entry.path().wstring();
                const DWORD fileAttr = GetFileAttributesW(entryPath.c_str());
                if (fileAttr != INVALID_FILE_ATTRIBUTES &&
                    (fileAttr & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0u) {
                    continue;
                }
                folderFiles.push_back(entryPath);
            }
            std::sort(folderFiles.begin(), folderFiles.end());
            paths.insert(paths.end(),
                std::make_move_iterator(folderFiles.begin()),
                std::make_move_iterator(folderFiles.end()));
        } else {
            paths.emplace_back(std::move(path));
        }
    }
    DragFinish(drop);
    AddPaths(state, paths);
}

void HandleDpiChanged(DialogState& state, WPARAM wParam, LPARAM lParam) {
    state.dpi = std::max<UINT>(96u, HIWORD(wParam));
    state.surfaceCache.Clear();
    state.glyphCache.Clear();
    const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
    if (suggested) SetWindowPos(state.hwnd, nullptr, suggested->left, suggested->top,
        suggested->right - suggested->left, suggested->bottom - suggested->top,
        SWP_NOZORDER | SWP_NOACTIVATE);
    RecreateFont(state);
    RebuildImageList(state);
    RECT client{};
    GetClientRect(state.hwnd, &client);
    LayoutControls(state, client.right - client.left, client.bottom - client.top, true);
    // DPI changes only the presentation, not the row order. Updating the
    // existing items retains selection, focus and native list state instead
    // of deleting them and firing spurious selection-change notifications.
    if (state.fileList && static_cast<std::size_t>(ListView_GetItemCount(state.fileList)) == state.rows.size()) {
        for (std::size_t i = 0; i < state.rows.size(); ++i) UpdateListItem(state, i);
        UpdateEmptyState(state);
    } else {
        RebuildList(state);
    }
}

HWND CreateLabel(DialogState& state, const wchar_t* text, DWORD style = SS_LEFT) {
    HWND label = CreateWindowExW(0, L"STATIC", text,
        WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | style,
        0, 0, 0, 0, state.hwnd, nullptr, state.instance, nullptr);
    SetFontForControl(state, label);
    return label;
}

HWND CreateButton(DialogState& state, const wchar_t* text, UINT id, DWORD style = 0) {
    const DWORD buttonStyle = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
    HWND button = CreateWindowExW(0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | buttonStyle,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), state.instance, nullptr);
    SetFontForControl(state, button);
    if (button) SetWindowSubclass(button, BatchButtonSubclassProc, 1u,
        reinterpret_cast<DWORD_PTR>(&state));
    return button;
}

void CreateControls(DialogState& state) {
    state.background = CreateSolidBrush(kCanvasColor);
    state.cardBackground = CreateSolidBrush(kCardColor);
    state.disabledControlBackground = CreateSolidBrush(kControlDisabledBgColor);
    RecreateFont(state);
    state.formatLabel = CreateLabel(state, L"目标格式");
    state.formatCombo = CreateWindowExW(0, WC_COMBOBOXW, nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
            CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kFormatCombo)), state.instance, nullptr);
    for (const auto& info : kBatchConversionFormats) {
        const LRESULT index = SendMessageW(state.formatCombo, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(info.label));
        SendMessageW(state.formatCombo, CB_SETITEMDATA, static_cast<WPARAM>(index),
            static_cast<LPARAM>(info.format));
    }
    SendMessageW(state.formatCombo, CB_SETCURSEL, 0, 0);
    if (IsAutoExportIntent(state)) {
        SendMessageW(state.formatCombo, CB_RESETCONTENT, 0, 0);
        SendMessageW(state.formatCombo, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(L"PNG / JPG（自动）"));
        SendMessageW(state.formatCombo, CB_SETCURSEL, 0, 0);
    }
    SendMessageW(state.formatCombo, CB_SETMINVISIBLE, kBatchConversionFormats.size(), 0);
    if (state.formatCombo) {
        SetWindowSubclass(state.formatCombo, BatchComboSubclassProc, 1u,
            reinterpret_cast<DWORD_PTR>(&state));
    }

    state.qualityLabel = CreateLabel(state, L"JPG 质量");
    state.qualityEdit = CreateWindowExW(0, L"EDIT", L"95",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_RIGHT | ES_AUTOHSCROLL,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kQualityEdit)), state.instance, nullptr);
    state.qualitySuffix = CreateLabel(state, L"%");
    state.qualitySlider = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kQualitySlider)), state.instance, nullptr);
    if (state.qualitySlider) {
        SendMessageW(state.qualitySlider, TBM_SETRANGE, FALSE, MAKELPARAM(1, 100));
        SendMessageW(state.qualitySlider, TBM_SETPOS, TRUE, 95);
    }

    state.maxLongEdgeLabel = CreateLabel(state, L"最长边");
    state.maxLongEdgeEdit = CreateWindowExW(0, L"EDIT", L"0",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_RIGHT | ES_AUTOHSCROLL,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kMaxLongEdgeEdit)), state.instance, nullptr);
    state.maxLongEdgeSuffix = CreateLabel(state, L"px · 0 原尺寸");
    state.sizeLimitLabel = CreateLabel(state, L"体积上限");
    state.sizeLimitEdit = CreateWindowExW(0, L"EDIT", L"0",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_RIGHT | ES_AUTOHSCROLL,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kSizeLimitEdit)), state.instance, nullptr);
    state.sizeLimitUnit = CreateWindowExW(0, WC_COMBOBOXW, nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
            CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kSizeLimitUnit)), state.instance, nullptr);
    SendMessageW(state.sizeLimitUnit, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"KB"));
    SendMessageW(state.sizeLimitUnit, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"MB"));
    SendMessageW(state.sizeLimitUnit, CB_SETCURSEL, 0, 0);
    if (state.sizeLimitUnit) {
        SetWindowSubclass(state.sizeLimitUnit, BatchComboSubclassProc, 1u,
            reinterpret_cast<DWORD_PTR>(&state));
    }
    state.sizeLimitHint = CreateLabel(state, L"0 不限");
    state.outputLabel = CreateLabel(state, L"输出目录");
    state.outputDirectoryEdit = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kOutputDirectoryEdit)), state.instance, nullptr);
    for (HWND input : {state.qualityEdit, state.maxLongEdgeEdit, state.sizeLimitEdit, state.outputDirectoryEdit}) {
        if (input) SetWindowSubclass(input, BatchEditSubclassProc, 1u, reinterpret_cast<DWORD_PTR>(&state));
    }
    if (state.qualityEdit) {
        numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = state.hwnd;
        cb.forwardWheelToParent = false;
        cb.canInteract = [&state] {
            return !state.workerBusy && state.qualityEdit && IsWindowEnabled(state.qualityEdit) != FALSE;
        };
        cb.getSpec = [] {
            numeric_scrub::NumericScrubStepSpec spec{};
            spec.minValue = 1.0;
            spec.maxValue = 100.0;
            spec.defaultValue = 95.0;
            spec.normalStep = 1.0;
            spec.normalPixelsPerStepDip = 4.0;
            spec.shiftStep = 5.0;
            spec.shiftPixelsPerStepDip = 12.0;
            spec.ctrlStep = 1.0;
            spec.ctrlPixelsPerStepDip = 12.0;
            return spec;
        };
        cb.getValue = [&state] {
            return static_cast<double>(std::clamp(state.options.quality, 1, 100));
        };
        const auto applyQuality = [&state](int q) {
            const int clamped = std::clamp(q, 1, 100);
            if (state.qualityEdit) {
                SetWindowTextW(state.qualityEdit, std::to_wstring(clamped).c_str());
                RedrawWindow(state.qualityEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            }
            HandleOptionChange(state);
        };
        cb.onScrubValue = [applyQuality](double val, numeric_scrub::ScrubModifier) {
            applyQuality(static_cast<int>(std::lround(val)));
        };
        cb.onEndScrub = [applyQuality](bool commit, bool changed, double startValue) {
            if (!commit && changed) applyQuality(static_cast<int>(std::lround(startValue)));
        };
        cb.onReset = [applyQuality] { applyQuality(95); };
        numeric_scrub::AttachNumericScrubEdit(state.qualityEdit, std::move(cb));
    }
    if (state.maxLongEdgeEdit) {
        numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = state.hwnd;
        cb.forwardWheelToParent = false;
        cb.canInteract = [&state] {
            return !state.workerBusy && state.maxLongEdgeEdit && IsWindowEnabled(state.maxLongEdgeEdit) != FALSE;
        };
        cb.getSpec = [] {
            numeric_scrub::NumericScrubStepSpec spec{};
            spec.minValue = 0.0;
            spec.maxValue = 32768.0;
            spec.defaultValue = 0.0;
            spec.normalStep = 10.0;
            spec.normalPixelsPerStepDip = 3.0;
            spec.shiftStep = 100.0;
            spec.shiftPixelsPerStepDip = 10.0;
            spec.ctrlStep = 1.0;
            spec.ctrlPixelsPerStepDip = 6.0;
            return spec;
        };
        cb.getValue = [&state] {
            return static_cast<double>(std::min<std::uint32_t>(state.options.maxLongEdge, 32768u));
        };
        const auto applyEdge = [&state](std::uint32_t px) {
            const std::uint32_t clamped = std::min<std::uint32_t>(px, 32768u);
            if (state.maxLongEdgeEdit) {
                SetWindowTextW(state.maxLongEdgeEdit, std::to_wstring(clamped).c_str());
                RedrawWindow(state.maxLongEdgeEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            }
            HandleOptionChange(state);
        };
        cb.onScrubValue = [applyEdge](double val, numeric_scrub::ScrubModifier) {
            applyEdge(static_cast<std::uint32_t>(std::max<long long>(0ll, std::llround(val))));
        };
        cb.onEndScrub = [applyEdge](bool commit, bool changed, double startValue) {
            if (!commit && changed) applyEdge(static_cast<std::uint32_t>(std::max<long long>(0ll, std::llround(startValue))));
        };
        cb.onReset = [applyEdge] { applyEdge(0u); };
        numeric_scrub::AttachNumericScrubEdit(state.maxLongEdgeEdit, std::move(cb));
    }
    if (state.sizeLimitEdit) {
        numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = state.hwnd;
        cb.forwardWheelToParent = false;
        cb.canInteract = [&state] {
            return !state.workerBusy && state.sizeLimitEdit && IsWindowEnabled(state.sizeLimitEdit) != FALSE;
        };
        cb.getSpec = [&state] {
            const bool mb = state.sizeLimitUnit && SendMessageW(state.sizeLimitUnit, CB_GETCURSEL, 0, 0) == 1;
            numeric_scrub::NumericScrubStepSpec spec{};
            spec.minValue = 0.0;
            spec.maxValue = mb ? 10000.0 : 99999.0;
            spec.defaultValue = 0.0;
            if (mb) {
                spec.normalStep = 0.5;
                spec.normalPixelsPerStepDip = 4.0;
                spec.shiftStep = 1.0;
                spec.shiftPixelsPerStepDip = 10.0;
                spec.ctrlStep = 0.1;
                spec.ctrlPixelsPerStepDip = 8.0;
            } else {
                spec.normalStep = 10.0;
                spec.normalPixelsPerStepDip = 4.0;
                spec.shiftStep = 50.0;
                spec.shiftPixelsPerStepDip = 10.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 8.0;
            }
            return spec;
        };
        cb.getValue = [&state] {
            const bool mb = state.sizeLimitUnit && SendMessageW(state.sizeLimitUnit, CB_GETCURSEL, 0, 0) == 1;
            return static_cast<double>(state.options.maxOutputBytes) / (mb ? 1000000.0 : 1000.0);
        };
        const auto applyLimit = [&state](double val) {
            const bool mb = state.sizeLimitUnit && SendMessageW(state.sizeLimitUnit, CB_GETCURSEL, 0, 0) == 1;
            const double clamped = std::clamp(val, 0.0, mb ? 10000.0 : 99999.0);
            wchar_t buf[32]{};
            if (mb) {
                swprintf_s(buf, L"%.2f", clamped);
                std::wstring text(buf);
                while (!text.empty() && text.back() == L'0') text.pop_back();
                if (!text.empty() && text.back() == L'.') text.pop_back();
                if (text.empty()) text = L"0";
                SetWindowTextW(state.sizeLimitEdit, text.c_str());
            } else {
                SetWindowTextW(state.sizeLimitEdit, std::to_wstring(std::llround(clamped)).c_str());
            }
            RedrawWindow(state.sizeLimitEdit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            HandleOptionChange(state);
        };
        cb.onScrubValue = [applyLimit](double val, numeric_scrub::ScrubModifier) { applyLimit(val); };
        cb.onEndScrub = [applyLimit](bool commit, bool changed, double startValue) {
            if (!commit && changed) applyLimit(startValue);
        };
        cb.onReset = [applyLimit] { applyLimit(0.0); };
        numeric_scrub::AttachNumericScrubEdit(state.sizeLimitEdit, std::move(cb));
    }
    SendMessageW(state.outputDirectoryEdit, EM_SETCUEBANNER, TRUE,
        reinterpret_cast<LPARAM>(L"留空则保存到原文件夹"));
    state.browseOutputButton = CreateButton(state, L"浏览…", kBrowseOutputButton);
    state.addButton = CreateButton(state, L"添加图片…", kAddButton);
    state.removeButton = CreateButton(state, L"移除选中", kRemoveButton);
    state.clearButton = CreateButton(state, L"清空", kClearButton);
    state.alphaNotice = CreateLabel(state, L"JPG 透明区域将以白底处理", SS_LEFT);
    SetWindowLongPtrW(state.alphaNotice, GWLP_ID, kAlphaNotice);
    SetFontForControl(state, state.alphaNotice, state.smallFont ? state.smallFont : state.font);

    state.fileList = CreateWindowExW(0, WC_LISTVIEWW, nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kFileList)), state.instance, nullptr);
    if (state.fileList) {
        ListView_SetExtendedListViewStyle(state.fileList,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER |
            LVS_EX_LABELTIP | LVS_EX_INFOTIP);
        ListView_SetBkColor(state.fileList, kCardColor);
        ListView_SetTextBkColor(state.fileList, kCardColor);
        ListView_SetTextColor(state.fileList, kTextColor);
        AddListColumns(state);
        SetWindowSubclass(state.fileList, BatchListSubclassProc, 1u,
            reinterpret_cast<DWORD_PTR>(&state));
    }
    state.emptyLabel = CreateWindowExW(0, L"STATIC",
        L"还没有图片。点击“添加图片…”或把图片拖到此窗口。",
        WS_CHILD | WS_VISIBLE | SS_NOTIFY | SS_CENTER,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEmptyLabel)), state.instance, nullptr);
    SetFontForControl(state, state.emptyLabel);
    if (state.emptyLabel) {
        SetWindowSubclass(state.emptyLabel, BatchEmptySubclassProc, 1u,
            reinterpret_cast<DWORD_PTR>(&state));
    }

    state.progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kProgress)), state.instance, nullptr);
    SetWindowTheme(state.progress, L"", L"");
    if (state.progress) {
        SetWindowSubclass(state.progress, BatchProgressSubclassProc, 1u,
            reinterpret_cast<DWORD_PTR>(&state));
    }

    // SS_CENTERIMAGE (used by CreateLabel) forces a single-line static.
    // Preserve the full, accessible task summary and let it wrap naturally.
    state.summary = CreateWindowExW(0, L"STATIC", L"共 0 项 · 添加或拖入图片开始转换",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        0, 0, 0, 0, state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kSummary)), state.instance, nullptr);
    state.closeButton = CreateButton(state, L"关闭", kCloseButton);
    state.cancelButton = CreateButton(state, L"取消剩余任务", kCancelButton);
    state.startButton = CreateButton(state, L"开始转换", kStartButton, BS_DEFPUSHBUTTON);
    RecreateFont(state);
    RebuildImageList(state);
    SetWindowTextSafe(state.qualityEdit, L"95");
    SetWindowTextSafe(state.maxLongEdgeEdit, L"0");
    SetWindowTextSafe(state.sizeLimitEdit, L"0");
    UpdateEmptyState(state);
    SetBusyControls(state);
}

bool DrawBatchComboItem(const DialogState& state, const DRAWITEMSTRUCT& draw) {
    if (draw.CtlType != ODT_COMBOBOX || !draw.hDC) return false;
    if (draw.CtlID != kFormatCombo && draw.CtlID != kSizeLimitUnit) return false;

    const bool selected = (draw.itemState & ODS_SELECTED) != 0;
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
    const COLORREF bg = selected ? kRowSelectedColor : kCardColor;
    HBRUSH fill = CreateSolidBrush(bg);
    FillRect(draw.hDC, &draw.rcItem, fill);
    DeleteObject(fill);

    if (draw.itemID != static_cast<UINT>(-1)) {
        const LRESULT len = SendMessageW(draw.hwndItem, CB_GETLBTEXTLEN, draw.itemID, 0);
        if (len > 0 && len < 256) {
            std::wstring text(static_cast<std::size_t>(len) + 1u, L'\0');
            SendMessageW(draw.hwndItem, CB_GETLBTEXT, draw.itemID,
                reinterpret_cast<LPARAM>(text.data()));
            text.resize(static_cast<std::size_t>(len));
            RECT textRc = draw.rcItem;
            textRc.left += Scale(state, 10);
            textRc.right -= Scale(state, 8);
            SetBkMode(draw.hDC, TRANSPARENT);
            SetTextColor(draw.hDC, disabled ? kDisabledTextColor
                : (selected ? kAccentPressedColor : kTextColor));
            const HGDIOBJ oldFont = SelectObject(draw.hDC, state.font);
            DrawTextW(draw.hDC, text.c_str(), -1, &textRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(draw.hDC, oldFont);
        }
    }
    return true;
}

bool DrawBatchButton(DialogState& state, const DRAWITEMSTRUCT& draw) {
    if (!draw.hwndItem || !IsBatchButton(state, draw.hwndItem) || !draw.hDC) return false;
    const int totalWidth = draw.rcItem.right - draw.rcItem.left;
    const int totalHeight = draw.rcItem.bottom - draw.rcItem.top;
    if (totalWidth <= 0 || totalHeight <= 0) return true;

    HDC memDc = CreateCompatibleDC(draw.hDC);
    HBITMAP memBitmap = memDc ? CreateCompatibleBitmap(draw.hDC, totalWidth, totalHeight) : nullptr;
    HGDIOBJ oldBitmap = (memDc && memBitmap) ? SelectObject(memDc, memBitmap) : nullptr;
    const bool offscreen = memDc && memBitmap && oldBitmap;
    if (memDc && !offscreen) {
        if (memBitmap) DeleteObject(memBitmap);
        DeleteDC(memDc);
        memDc = nullptr;
        memBitmap = nullptr;
    }

    HDC targetDc = offscreen ? memDc : draw.hDC;
    RECT surfaceRect = offscreen ? RECT{0, 0, totalWidth, totalHeight} : draw.rcItem;
    HBRUSH cornerBrush = state.cardBackground ? state.cardBackground
        : (state.background ? state.background : static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    FillRect(targetDc, &surfaceRect, cornerBrush);

    RECT button = surfaceRect;
    InflateRect(&button, -Scale(state, 1), -Scale(state, 1));
    const bool primary = draw.CtlID == kStartButton;
    const bool cancelBtn = draw.CtlID == kCancelButton;
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0;
    const bool pressed = (draw.itemState & ODS_SELECTED) != 0;
    const bool hovered = !disabled && state.hoveredControl == draw.hwndItem;

    COLORREF fillColor = kCardColor;
    COLORREF borderColor = kControlBorderColor;
    COLORREF textColor = kTextColor;

    if (primary) {
        fillColor = disabled ? kAccentDisabledColor
            : pressed ? kAccentPressedColor
            : hovered ? kAccentHoverColor : kPrimarySubmitColor;
        borderColor = fillColor;
        textColor = disabled ? kDisabledTextColor : RGB(255, 255, 255);
    } else if (cancelBtn) {
        fillColor = disabled ? kControlDisabledBgColor
            : pressed ? qiewer::editorshell::kBrandPressedFill
            : hovered ? qiewer::editorshell::kBrandHoverFill : kCardColor;
        borderColor = disabled ? qiewer::editorshell::kDividerColor
            : ((draw.itemState & ODS_FOCUS) ? kFocusBorderColor
                : hovered ? qiewer::editorshell::kToolSelectedBorder : kControlBorderColor);
        textColor = disabled ? kDisabledTextColor : kTextColor;
    } else {
        fillColor = disabled ? kControlDisabledBgColor
            : pressed ? qiewer::editorshell::kToolSelectedPress
            : hovered ? qiewer::editorshell::kToolSelectedFill : kCardColor;
        borderColor = disabled ? qiewer::editorshell::kDividerColor
            : ((draw.itemState & ODS_FOCUS) ? kFocusBorderColor
                : hovered ? qiewer::editorshell::kToolSelectedBorder : kControlBorderColor);
        textColor = disabled ? kDisabledTextColor
            : (hovered ? qiewer::editorshell::kToolSelectedText : kTextColor);
    }

    const float radius = static_cast<float>(Scale(state, 7));
    state.surfaceCache.Paint(
        targetDc, button, radius,
        kCardColor, true, fillColor,
        !primary, borderColor, std::max(1.0f, static_cast<float>(state.dpi) / 96.0f));

    bool hasIcon = false;
    qiewer::lucide::Icon buttonIcon = qiewer::lucide::Icon::CopyPlus;
    if (draw.CtlID == kAddButton) {
        hasIcon = true;
        buttonIcon = qiewer::lucide::Icon::CopyPlus;
    } else if (draw.CtlID == kBrowseOutputButton) {
        hasIcon = true;
        buttonIcon = qiewer::lucide::Icon::FolderOpen;
    }

    wchar_t label[128]{};
    GetWindowTextW(draw.hwndItem, label, static_cast<int>(std::size(label)));
    SetBkMode(targetDc, TRANSPARENT);
    SetTextColor(targetDc, textColor);
    const HGDIOBJ oldFont = SelectObject(targetDc,
        state.emphasisFont ? state.emphasisFont : state.font);
    if (hasIcon) {
        RECT measure{};
        DrawTextW(targetDc, label, -1, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        const int iconSize = Scale(state, 14);
        const int iconGap = Scale(state, 6);
        const int totalContentW = iconSize + iconGap + (measure.right - measure.left);
        const int startX = button.left + std::max<int>(Scale(state, 6),
            static_cast<int>((button.right - button.left - totalContentW) / 2));
        const int iconY = button.top + ((button.bottom - button.top) - iconSize) / 2;
        const RECT iconRc{startX, iconY, startX + iconSize, iconY + iconSize};
        const COLORREF iconColor = disabled ? kDisabledTextColor
            : (hovered ? kAccentPressedColor : qiewer::editorshell::kNeutralIcon);
        if (!state.glyphCache.Draw(targetDc, iconRc, buttonIcon, iconColor)) {
            qiewer::lucide::Draw(targetDc, iconRc, buttonIcon, iconColor);
        }
        RECT textRc = button;
        textRc.left = iconRc.right + iconGap;
        textRc.right -= Scale(state, 4);
        DrawTextW(targetDc, label, -1, &textRc,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    } else {
        DrawTextW(targetDc, label, -1, &button,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(targetDc, oldFont);
    if ((draw.itemState & ODS_FOCUS) != 0 && !disabled) {
        DrawFocusRing(targetDc, button, static_cast<float>(Scale(state, 6)),
            primary ? RGB(255, 240, 224) : kAccentColor);
    }

    if (offscreen) {
        BitBlt(draw.hDC, draw.rcItem.left, draw.rcItem.top, totalWidth, totalHeight,
            memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBitmap);
        DeleteObject(memBitmap);
        DeleteDC(memDc);
    }
    return true;
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    DialogState* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        state = reinterpret_cast<DialogState*>(create->lpCreateParams);
        if (state) {
            state->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        }
    }
    if (!state) return DefWindowProcW(hwnd, message, wParam, lParam);
    switch (message) {
        case WM_CREATE: {
            CreateControls(*state);
            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, kUiTimer, kUiTimerPeriodMs, nullptr);
            RECT client{};
            GetClientRect(hwnd, &client);
            LayoutControls(*state, client.right - client.left, client.bottom - client.top, true);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            RECT minimum{0, 0, Scale(*state, kMinimumClientWidth),
                Scale(*state, kMinimumClientHeight)};
            const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            if (!AdjustWindowRectExForDpi(&minimum, style, FALSE, exStyle, state->dpi))
                AdjustWindowRectEx(&minimum, style, FALSE, exStyle);
            info->ptMinTrackSize.x = minimum.right - minimum.left;
            info->ptMinTrackSize.y = minimum.bottom - minimum.top;
            return 0;
        }
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) return 0;
            LayoutControls(*state, LOWORD(lParam), HIWORD(lParam));
            return 0;
        case WM_DPICHANGED:
            HandleDpiChanged(*state, wParam, lParam);
            return 0;
        case WM_TIMER:
            if (wParam == kUiTimer) {
                const bool hadEvents = DrainEvents(*state);
                ReapWorkerIfReady(*state);
                if (!state->workerBusy && !state->closePending && !IsAutoExportIntent(*state)) {
                    StartPendingInspection(*state);
                }
                if (hadEvents || state->workerBusy) SetBusyControls(*state);
                if (!state->workerBusy && !state->closePending) {
                    bool queueEmpty = false;
                    {
                        std::lock_guard<std::mutex> lock(state->eventMutex);
                        queueEmpty = state->events.empty();
                    }
                    if (queueEmpty) KillTimer(hwnd, kUiTimer);
                }
            }
            return 0;
        case WM_DROPFILES:
            HandleDropFiles(*state, reinterpret_cast<HDROP>(wParam));
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd, &paint);
            RECT rc = paint.rcPaint;
            if (rc.right <= rc.left || rc.bottom <= rc.top) {
                GetClientRect(hwnd, &rc);
            }
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            HDC memDc = (w > 0 && h > 0) ? CreateCompatibleDC(dc) : nullptr;
            HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
            HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
            const bool offscreen = memDc && memBmp && oldBmp;
            if (memDc && !offscreen) {
                if (memBmp) DeleteObject(memBmp);
                DeleteDC(memDc);
                memDc = nullptr;
                memBmp = nullptr;
            }
            HDC targetDc = offscreen ? memDc : dc;
            if (offscreen) {
                SetViewportOrgEx(memDc, -rc.left, -rc.top, nullptr);
            }
            if (state->background) FillRect(targetDc, &rc, state->background);
            PaintDialogChrome(*state, targetDc);
            if (offscreen) {
                SetViewportOrgEx(memDc, 0, 0, nullptr);
                BitBlt(dc, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
                SelectObject(memDc, oldBmp);
                DeleteObject(memBmp);
                DeleteDC(memDc);
            }
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_MEASUREITEM: {
            auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (measure && measure->CtlType == ODT_COMBOBOX &&
                (measure->CtlID == kFormatCombo || measure->CtlID == kSizeLimitUnit)) {
                measure->itemWidth = 0u;
                measure->itemHeight = static_cast<UINT>(std::max(20, Scale(*state, 28)));
                return TRUE;
            }
            break;
        }
        case WM_DRAWITEM: {
            const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (draw && DrawBatchComboItem(*state, *draw)) return TRUE;
            if (draw && DrawBatchButton(*state, *draw)) return TRUE;
            break;
        }
        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lParam) == state->qualitySlider &&
                !state->suppressQualitySync && !state->workerBusy) {
                const int pos = std::clamp(
                    static_cast<int>(SendMessageW(state->qualitySlider, TBM_GETPOS, 0, 0)),
                    1, 100);
                state->suppressQualitySync = true;
                SetWindowTextSafe(state->qualityEdit, std::to_wstring(pos));
                state->suppressQualitySync = false;
                HandleOptionChange(*state);
                return 0;
            }
            break;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            const HWND control = reinterpret_cast<HWND>(lParam);
            const bool enabled = !control || IsWindowEnabled(control) != FALSE;
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, enabled ? kCardColor : kControlDisabledBgColor);
            SetTextColor(dc, enabled ? kTextColor : kDisabledTextColor);
            if (!enabled && state->disabledControlBackground) {
                return reinterpret_cast<LRESULT>(state->disabledControlBackground);
            }
            return reinterpret_cast<LRESULT>(state->cardBackground
                ? state->cardBackground : state->background);
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, TRANSPARENT);
            const HWND control = reinterpret_cast<HWND>(lParam);
            const bool enabled = !control || IsWindowEnabled(control) != FALSE;
            COLORREF color = kTextColor;
            if (!enabled) {
                color = kDisabledTextColor;
            } else if (control == state->alphaNotice) {
                color = (!IsAutoExportIntent(*state) && !state->validationError.empty())
                    ? kErrorColor : kMutedTextColor;
            } else if (control == state->qualitySuffix || control == state->maxLongEdgeSuffix ||
                       control == state->sizeLimitHint) {
                color = kMutedTextColor;
            }
            SetTextColor(dc, color);
            return reinterpret_cast<LRESULT>(state->cardBackground
                ? state->cardBackground : state->background);
        }
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, kTextColor);
            return reinterpret_cast<LRESULT>(state->cardBackground
                ? state->cardBackground : state->background);
        }
        case WM_COMMAND: {
            const UINT id = LOWORD(wParam);
            const UINT notification = HIWORD(wParam);
            if ((id == kFormatCombo || id == kSizeLimitUnit) &&
                (notification == CBN_DROPDOWN || notification == CBN_CLOSEUP)) {
                const HWND combo = reinterpret_cast<HWND>(lParam);
                if (combo) InvalidateRect(combo, nullptr, FALSE);
                return 0;
            }
            if (((id == kFormatCombo || id == kSizeLimitUnit) && notification == CBN_SELCHANGE) ||
                ((id == kQualityEdit || id == kMaxLongEdgeEdit || id == kSizeLimitEdit || id == kOutputDirectoryEdit) &&
                 notification == EN_CHANGE)) {
                HandleOptionChange(*state);
                return 0;
            }
            if (notification == BN_CLICKED || id == kStartButton || id == kCloseButton) {
                switch (id) {
                    case kBrowseOutputButton: BrowseOutputDirectory(*state); break;
                    case kAddButton: PickInputFiles(*state); break;
                    case kRemoveButton: RemoveSelected(*state); break;
                    case kClearButton: ClearRows(*state); break;
                    case kStartButton: StartConversion(*state); break;
                    case kCancelButton: CancelWorker(*state); break;
                    case kCloseButton: RequestClose(*state); break;
                    default: break;
                }
                return 0;
            }
            break;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                RequestClose(*state);
                return 0;
            }
            break;
        case WM_NOTIFY: {
            const auto* notification = reinterpret_cast<const NMHDR*>(lParam);
            if (notification && notification->code == NM_CUSTOMDRAW) {
                return HandleBatchCustomDraw(*state,
                    const_cast<NMHDR*>(notification));
            }
            if (notification && notification->hwndFrom == state->fileList &&
                notification->code == LVN_ITEMCHANGED) {
                const auto* changed = reinterpret_cast<const NMLISTVIEW*>(lParam);
                if (changed && (changed->uChanged & LVIF_STATE) != 0 &&
                    ((changed->uNewState ^ changed->uOldState) & LVIS_SELECTED) != 0) {
                    SetBusyControls(*state);
                }
            } else if (notification && notification->hwndFrom == state->fileList &&
                       notification->code == LVN_GETINFOTIPW) {
                auto* tip = reinterpret_cast<NMLVGETINFOTIPW*>(lParam);
                if (tip->iItem >= 0 && static_cast<std::size_t>(tip->iItem) < state->rows.size()) {
                    const BatchRow& row = state->rows[static_cast<std::size_t>(tip->iItem)];
                    std::wstring text = row.path;
                    const std::wstring& error = !row.result.error.empty()
                        ? row.result.error : row.preview.error;
                    if (!error.empty()) text += L"\n" + error;
                    AppendOutputPathsSummary(text, row, 8u);
                    if (tip->pszText && tip->cchTextMax > 0u) {
                        wcsncpy_s(tip->pszText, tip->cchTextMax, text.c_str(), _TRUNCATE);
                    }
                }
            } else if (notification && notification->hwndFrom == state->fileList &&
                       notification->code == NM_CLICK) {
                const auto* click = reinterpret_cast<const NMITEMACTIVATE*>(lParam);
                if (click->iSubItem == kOutputActionColumn &&
                    PointInOutputActionButton(*state, click->iItem, click->ptAction)) {
                    if (click->iItem >= 0 &&
                        static_cast<std::size_t>(click->iItem) < state->rows.size()) {
                        const BatchRow& row = state->rows[static_cast<std::size_t>(click->iItem)];
                        if (HasOpenableOutput(row)) OpenRowOutput(*state, click->iItem);
                        else if (HasFailedDetailsButton(row)) ShowRowDetails(*state, click->iItem);
                    }
                    return 0;
                }
            } else if (notification && notification->hwndFrom == state->fileList &&
                       notification->code == NM_DBLCLK) {
                const auto* click = reinterpret_cast<const NMITEMACTIVATE*>(lParam);
                if (click->iSubItem == kOutputActionColumn &&
                    PointInOutputActionButton(*state, click->iItem, click->ptAction)) {
                    return 0;
                }
                const int selected = ListView_GetNextItem(
                    state->fileList, -1, LVNI_SELECTED);
                if (selected >= 0 && static_cast<std::size_t>(selected) < state->rows.size()) {
                    ShowRowDetails(*state, selected);
                }
            }
            break;
        }
        case WM_CLOSE:
            RequestClose(*state);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kUiTimer);
            DragAcceptFiles(hwnd, FALSE);
            state->windowClosed = true;
            state->surfaceCache.Clear();
            state->glyphCache.Clear();
            if (state->imageList) {
                ListView_SetImageList(state->fileList, nullptr, LVSIL_SMALL);
                ImageList_Destroy(state->imageList);
                state->imageList = nullptr;
            }
            for (auto& row : state->rows) DestroyRow(row);
            if (state->font) {
                DeleteObject(state->font);
                state->font = nullptr;
            }
            if (state->emphasisFont) {
                DeleteObject(state->emphasisFont);
                state->emphasisFont = nullptr;
            }
            if (state->titleFont) {
                DeleteObject(state->titleFont);
                state->titleFont = nullptr;
            }
            if (state->smallFont) {
                DeleteObject(state->smallFont);
                state->smallFont = nullptr;
            }
            if (state->background) {
                DeleteObject(state->background);
                state->background = nullptr;
            }
            if (state->cardBackground) {
                DeleteObject(state->cardBackground);
                state->cardBackground = nullptr;
            }
            if (state->disabledControlBackground) {
                DeleteObject(state->disabledControlBackground);
                state->disabledControlBackground = nullptr;
            }
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool RegisterDialogClass(HINSTANCE instance) {
    static const wchar_t kClassName[] = L"QiewerBatchConversionDialog";
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DialogProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    windowClass.hIconSm = windowClass.hIcon;
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = kClassName;
    if (RegisterClassExW(&windowClass) != 0) return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

} // namespace

bool ShowBatchConversionDialog(
    HWND owner,
    HINSTANCE instance,
    const std::vector<std::wstring>& initialPaths,
    BatchConversionCallbacks callbacks,
    ImageOutputIntent intent) {
    if (!callbacks.inspect || !callbacks.convert) return false;
    if (!instance) instance = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES |
        ICC_PROGRESS_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&commonControls);
    if (!RegisterDialogClass(instance)) return false;

    DialogState state;
    state.owner = owner;
    state.instance = instance;
    state.callbacks = std::move(callbacks);
    state.options.intent = intent;
    const UINT dpi = owner
        ? std::max<UINT>(96u, GetDpiForWindow(owner))
        : std::max<UINT>(96u, GetDpiForSystem());
    state.dpi = dpi;
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    DWORD exStyle = WS_EX_APPWINDOW;
    RECT desired{0, 0, MulDiv(static_cast<int>(kInitialWidth), static_cast<int>(dpi), 96),
        MulDiv(static_cast<int>(kInitialHeight), static_cast<int>(dpi), 96)};
    if (!AdjustWindowRectExForDpi(&desired, style, FALSE, exStyle, dpi)) {
        AdjustWindowRectEx(&desired, style, FALSE, exStyle);
    }
    RECT workArea{};
    if (!owner || !GetWindowRect(owner, &workArea)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    }
    const int width = desired.right - desired.left;
    const int height = desired.bottom - desired.top;
    const int x = static_cast<int>(workArea.left) + std::max(0,
        (static_cast<int>(workArea.right - workArea.left) - width) / 2);
    const int y = static_cast<int>(workArea.top) + std::max(0,
        (static_cast<int>(workArea.bottom - workArea.top) - height) / 2);
    static const wchar_t kClassName[] = L"QiewerBatchConversionDialog";
    const wchar_t* dialogTitle = intent == ImageOutputIntent::AutoExportImage
        ? L"导出图片"
        : (initialPaths.size() <= 1u ? L"转换与导出" : L"批量转换与导出");
    HWND window = CreateWindowExW(exStyle, kClassName,
        dialogTitle, style,
        x, y, width, height, owner, nullptr, instance, &state);
    if (!window) return false;
    const bool restoreOwner = owner && IsWindow(owner) && IsWindowEnabled(owner) != FALSE;
    if (restoreOwner) EnableWindow(owner, FALSE);
    AddPaths(state, initialPaths);
    // After AddPaths the existing UI owner freezes this run's options,
    // performs decode/encode on its serial executor, and owns cancel/close.
    // Enter worker-busy state before ShowWindow so observers never see a
    // pre-start enabled flash or "待处理" summary on AutoExportImage launch.
    if (intent == ImageOutputIntent::AutoExportImage && !state.rows.empty()) {
        StartConversion(state);
    }
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    SetForegroundWindow(window);

    MSG message{};
    bool repostQuit = false;
    WPARAM quitCode = 0;
    while (IsWindow(window)) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result == 0) {
            repostQuit = true;
            quitCode = message.wParam;
            break;
        }
        if (result < 0) break;
        if (message.hwnd == state.fileList && message.message == WM_KEYDOWN &&
            message.wParam == VK_RETURN) {
            const int focused = ListView_GetNextItem(state.fileList, -1, LVNI_FOCUSED);
            if (focused >= 0 && static_cast<std::size_t>(focused) < state.rows.size() &&
                HasOpenableOutput(state.rows[static_cast<std::size_t>(focused)])) {
                OpenRowOutput(state, focused);
                continue;
            }
        }
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE &&
            numeric_scrub::CancelActiveNumericScrub(GetCapture())) {
            continue;
        }
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    state.closePending = true;
    state.cancelRequested.store(true, std::memory_order_release);
    if (state.worker.joinable()) state.worker.join();
    {
        std::lock_guard<std::mutex> lock(state.eventMutex);
        for (auto& event : state.events) DestroyPreview(event.preview);
        state.events.clear();
    }
    if (!state.windowClosed && IsWindow(window)) DestroyWindow(window);
    if (restoreOwner && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    if (repostQuit) PostQuitMessage(static_cast<int>(quitCode));
    return true;
}

} // namespace fasticc
