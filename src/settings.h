#pragma once

#include <windows.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

namespace fasticc {

constexpr std::uint8_t kShortcutModifierCtrl = 1u << 0;
constexpr std::uint8_t kShortcutModifierShift = 1u << 1;
constexpr std::uint8_t kShortcutModifierAlt = 1u << 2;
constexpr std::uint16_t MakeShortcutBinding(std::uint8_t virtualKey, std::uint8_t modifiers = 0u) noexcept {
    return static_cast<std::uint16_t>(virtualKey) | (static_cast<std::uint16_t>(modifiers & 0x07u) << 8u);
}
constexpr std::uint8_t ShortcutVirtualKey(std::uint16_t binding) noexcept {
    return static_cast<std::uint8_t>(binding & 0xffu);
}
constexpr std::uint8_t ShortcutModifiers(std::uint16_t binding) noexcept {
    return static_cast<std::uint8_t>((binding >> 8u) & 0x07u);
}

// Shortcut actions and contexts are deliberately data-only.  The window
// dispatcher owns the side effects; this header owns the answer to whether a
// binding means an action and whether that action is safe in the current
// workspace.  Keeping the policy inline also lets the settings persistence
// contract test exercise the exact production rules without linking the GUI.
enum class ShortcutAction : std::uint8_t {
    None,
    Open,
    Save,
    Copy,
    Invert,
    Undo,
    Redo,
    Fit,
    Actual,
    Fullscreen,
    ColorSampler,
    Previous,
    Next,
    ToggleFileDetails,
    ToggleThumbnailBrowser,
    QuickCrop,
    RotateLeft,
    RotateRight,
    ZoomIn,
    ZoomOut,
    SwitchRawJpeg,
    Reload,
    Delete,
    Paste,
};

enum class ShortcutContext : std::uint8_t {
    Normal,
    Thumbnail,
    Compare,
    Edit,
    Pdf,
    Sequence,
    Model3D,
    Ocr
};

enum class ShortcutBindingStatus : std::uint8_t {
    Valid,
    Empty,
    InvalidEncoding,
    Reserved
};

enum class ShortcutValidationIssue : std::uint8_t {
    None,
    Empty,
    InvalidEncoding,
    Reserved,
    Duplicate,
    ModifierRequired
};

struct AppSettings;

struct ShortcutSetValidation {
    bool valid = true;
    ShortcutValidationIssue issue = ShortcutValidationIssue::None;
    std::size_t firstIndex = (std::numeric_limits<std::size_t>::max)();
    std::size_t conflictingIndex = (std::numeric_limits<std::size_t>::max)();
    std::uint16_t binding = 0u;

    constexpr explicit operator bool() const noexcept { return valid; }
};

inline bool IsTextInputShortcutBinding(std::uint16_t binding) noexcept {
    const std::uint8_t key = ShortcutVirtualKey(binding);
    const std::uint8_t modifiers = ShortcutModifiers(binding);
    const bool control = (modifiers & kShortcutModifierCtrl) != 0u;
    const bool shift = (modifiers & kShortcutModifierShift) != 0u;
    // These are native Edit/ComboBox commands.  Ctrl+Shift+Z is deliberately
    // left available because it is Qiewer's default Redo binding.  This helper
    // is intentionally separate from global reservation: the text child owns
    // these combinations, while Normal can still use defaults such as Ctrl+C
    // and Ctrl+Z for image actions.
    if (control && (key == 'A' || key == 'C' || key == 'V' || key == 'X' || key == 'Y')) return true;
    if (control && key == 'Z' && !shift) return true;
    if (key == VK_INSERT && (control || shift)) return true;
    if (key == VK_DELETE && shift) return true;
    if (key == VK_BACK && control) return true;
    // Text controls use these combinations for caret movement/selection.
    if ((control || shift) && (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN)) return true;
    if ((control || shift) && (key == VK_HOME || key == VK_END)) return true;
    return false;
}

inline bool IsReservedShortcutBinding(std::uint16_t binding) noexcept {
    const std::uint8_t key = ShortcutVirtualKey(binding);
    const std::uint8_t modifiers = ShortcutModifiers(binding);
    if (key == VK_ESCAPE || key == VK_RETURN) return true;
    // Any Alt+F4 variant remains the operating-system close gesture.
    return key == VK_F4 && (modifiers & kShortcutModifierAlt) != 0u;
}

inline ShortcutBindingStatus ValidateShortcutBinding(std::uint16_t binding) noexcept {
    const std::uint8_t key = ShortcutVirtualKey(binding);
    if (key == 0u) return ShortcutBindingStatus::Empty;
    // MakeShortcutBinding uses exactly eleven bits.  Reject hand-edited INI
    // values that contain unknown bits instead of silently normalizing them.
    if ((binding & static_cast<std::uint16_t>(~0x07ffu)) != 0u || ShortcutModifiers(binding) > 0x07u) {
        return ShortcutBindingStatus::InvalidEncoding;
    }
    return IsReservedShortcutBinding(binding)
        ? ShortcutBindingStatus::Reserved : ShortcutBindingStatus::Valid;
}

inline bool IsShortcutBindingValid(std::uint16_t binding) noexcept {
    return ValidateShortcutBinding(binding) == ShortcutBindingStatus::Valid;
}

inline std::uint16_t ShortcutBindingAt(const AppSettings& settings, std::size_t index) noexcept;

inline ShortcutSetValidation ValidateShortcutSet(const AppSettings& settings) noexcept;

inline ShortcutAction ResolveConfiguredShortcut(const AppSettings& settings,
    std::uint16_t binding) noexcept;

inline bool ShortcutActionAllowed(ShortcutAction action, ShortcutContext context) noexcept;

inline ShortcutAction FixedShortcutFallback(std::uint16_t binding,
    ShortcutContext context) noexcept;

struct AppSettings {
    int lastSequenceFps = 30;
    int cropJpegQuality = 95;
    int quickJpegQuality = 90;
    int quickPngQuality = 90;
    int chromaLastCombineMode = 0;  // 0=Replace, 1=Add, 2=Subtract
    int wheelBehavior = 0;           // 0=Zoom, 1=Previous/Next, 2=Long-image scroll
    bool sequenceAutoLoop = true;
    bool preferRasterCompanion = true;
    bool rawJpegGroupBrowse = true;
    bool overwriteOriginal = false;
    bool rotateAutoSave = false;
    bool autoFit = true;
    bool fileDetailsHidden = false;
    bool thumbnailSidebarExpanded = true;
    int thumbnailSidebarWidth = 280;
    int thumbnailSortMode = 0;
    int thumbnailSizeMode = 1;       // 0=Small, 1=Medium, 2=Large
    int thumbnailCustomCellDip = 0;  // 0=use preset, otherwise 84..520 DIP
    std::wstring thumbnailRecentFolders;
    std::wstring thumbnailFrequentFolders;
    std::wstring thumbnailFavoriteFolders;
    bool toolbarShowOnStartup = true;
    bool toolbarAutoHideEnabled = true;
    double toolbarAutoHideSeconds = 1.5;
    bool startMaximized = true;
    bool openLastSessionOnStartup = false;
    bool rightMouseGestures = true;
    bool showGestureResultHint = true;
    bool preserveTemporaryGroup = true;
    bool compareDefaultSync = true;
    bool rememberZoomMode = false;
    bool confirmDelete = true;
    bool autoRefreshExternalChanges = true;
    bool uiAnimations = true;
    bool showModeHelpButton = true;
    // User-editable shortcuts for the normal browser/common actions. Modal
    // workspaces keep their documented safety keys so a remap cannot make Esc/
    // Enter/selection confirmation unreachable.
    std::uint16_t shortcutOpen = MakeShortcutBinding('O', kShortcutModifierCtrl);
    std::uint16_t shortcutSave = MakeShortcutBinding('S', kShortcutModifierCtrl);
    std::uint16_t shortcutCopy = MakeShortcutBinding('C', kShortcutModifierCtrl);
    std::uint16_t shortcutInvert = MakeShortcutBinding('I', kShortcutModifierCtrl);
    std::uint16_t shortcutUndo = MakeShortcutBinding('Z', kShortcutModifierCtrl);
    std::uint16_t shortcutRedo = MakeShortcutBinding('Z', kShortcutModifierCtrl | kShortcutModifierShift);
    std::uint16_t shortcutFit = MakeShortcutBinding('0');
    std::uint16_t shortcutActual = MakeShortcutBinding('1');
    std::uint16_t shortcutFullscreen = MakeShortcutBinding(VK_F11);
    std::uint16_t shortcutColorSampler = MakeShortcutBinding('I');
    std::uint16_t shortcutPrevious = MakeShortcutBinding(VK_LEFT);
    std::uint16_t shortcutNext = MakeShortcutBinding(VK_RIGHT);
    std::uint16_t shortcutRotateLeft = MakeShortcutBinding(VK_UP);
    std::uint16_t shortcutRotateRight = MakeShortcutBinding(VK_DOWN);
    std::uint16_t shortcutZoomIn = MakeShortcutBinding(VK_ADD);
    std::uint16_t shortcutZoomOut = MakeShortcutBinding(VK_SUBTRACT);
    std::uint16_t shortcutThumbnail = MakeShortcutBinding('F');
    std::uint16_t shortcutFileDetails = MakeShortcutBinding('H');
    std::uint16_t shortcutQuickCrop = MakeShortcutBinding('C');
    std::uint16_t shortcutSwitchRawJpeg = MakeShortcutBinding('J');
    bool autoSaveEdits = false;
    bool replaceSourceAfterFormatChange = false;
    bool editorAutoDetectionCompleted = false;
    // Internal per-extension mask used for Windows file associations. The Settings UI
    // exposes five groups (static / animated / RAW / PSD / AI). PSD/PSB and AI are
    // deliberately opt-in so Qiewer never steals professional authoring formats on
    // first run.
    std::uint64_t associationExtensionMask =
        (((std::uint64_t{1} << 55) - 1) &
         ~((std::uint64_t{1} << 19) | (std::uint64_t{1} << 20) | (std::uint64_t{1} << 51)));
    std::wstring staticImageEditorExecutable;
    std::wstring rawEditorExecutable;
    std::wstring psdEditorExecutable;
    std::wstring aiEditorExecutable;
    std::wstring lastViewedPath;
    // Last user-sized/restored top-level window rectangle. It is used when startup
    // maximization is disabled and as the Restore rectangle underneath a maximized
    // window, so startup behavior can change without losing the user-sized window. Coordinates/sizes are stored in physical pixels
    // together with the DPI at capture time.
    bool normalWindowPlacementValid = false;
    int normalWindowLeft = 0;
    int normalWindowTop = 0;
    int normalWindowWidth = 1280;
    int normalWindowHeight = 820;
    int normalWindowDpi = 96;
    int ocrEngine = 0;  // 0=WindowsLocal, 1=TencentCloud
    std::wstring ocrSecretId;
    std::wstring ocrSecretKey;
};

using ShortcutMember = std::uint16_t AppSettings::*;
struct ShortcutDefinition {
    ShortcutAction action;
    ShortcutMember member;
    const wchar_t* iniKey;
    const wchar_t* label;
    bool optional = false;
    bool requiresModifier = false;
};
inline constexpr std::array<ShortcutDefinition, 20> kShortcutDefinitions = {{
    {ShortcutAction::Open, &AppSettings::shortcutOpen, L"Open", L"打开"},
    {ShortcutAction::Save, &AppSettings::shortcutSave, L"Save", L"保存"},
    {ShortcutAction::Copy, &AppSettings::shortcutCopy, L"Copy", L"复制图片"},
    {ShortcutAction::Invert, &AppSettings::shortcutInvert, L"Invert", L"反相"},
    {ShortcutAction::Undo, &AppSettings::shortcutUndo, L"Undo", L"撤销"},
    {ShortcutAction::Redo, &AppSettings::shortcutRedo, L"Redo", L"重做"},
    {ShortcutAction::Fit, &AppSettings::shortcutFit, L"Fit", L"适应窗口"},
    {ShortcutAction::Actual, &AppSettings::shortcutActual, L"Actual", L"实际大小"},
    {ShortcutAction::Fullscreen, &AppSettings::shortcutFullscreen, L"Fullscreen", L"全屏"},
    {ShortcutAction::ColorSampler, &AppSettings::shortcutColorSampler, L"ColorSampler", L"取色"},
    {ShortcutAction::Previous, &AppSettings::shortcutPrevious, L"Previous", L"上一张"},
    {ShortcutAction::Next, &AppSettings::shortcutNext, L"Next", L"下一张"},
    {ShortcutAction::RotateLeft, &AppSettings::shortcutRotateLeft, L"RotateLeft", L"向左旋转", true},
    {ShortcutAction::RotateRight, &AppSettings::shortcutRotateRight, L"RotateRight", L"向右旋转", true},
    {ShortcutAction::ZoomIn, &AppSettings::shortcutZoomIn, L"ZoomIn", L"放大", true},
    {ShortcutAction::ZoomOut, &AppSettings::shortcutZoomOut, L"ZoomOut", L"缩小", true},
    {ShortcutAction::ToggleThumbnailBrowser, &AppSettings::shortcutThumbnail, L"ThumbnailBrowser", L"缩略图", true},
    {ShortcutAction::ToggleFileDetails, &AppSettings::shortcutFileDetails, L"FileDetails", L"文件信息", true},
    {ShortcutAction::QuickCrop, &AppSettings::shortcutQuickCrop, L"QuickCrop", L"快速裁剪", true},
    {ShortcutAction::SwitchRawJpeg, &AppSettings::shortcutSwitchRawJpeg, L"SwitchRawJpeg", L"RAW/JPEG", true},
}};

inline std::uint16_t ShortcutBindingAt(const AppSettings& settings, std::size_t index) noexcept {
    return index < kShortcutDefinitions.size() ? settings.*kShortcutDefinitions[index].member : 0u;
}

inline ShortcutSetValidation ValidateShortcutSet(const AppSettings& settings) noexcept {
    ShortcutSetValidation result{};
    for (std::size_t index = 0u; index < kShortcutDefinitions.size(); ++index) {
        const std::uint16_t binding = ShortcutBindingAt(settings, index);
        const auto& definition = kShortcutDefinitions[index];
        if (binding == 0u && definition.optional) continue;
        switch (ValidateShortcutBinding(binding)) {
        case ShortcutBindingStatus::Valid:
            break;
        case ShortcutBindingStatus::Empty:
            result.valid = false;
            result.issue = ShortcutValidationIssue::Empty;
            result.firstIndex = index;
            result.binding = binding;
            return result;
        case ShortcutBindingStatus::InvalidEncoding:
            result.valid = false;
            result.issue = ShortcutValidationIssue::InvalidEncoding;
            result.firstIndex = index;
            result.binding = binding;
            return result;
        case ShortcutBindingStatus::Reserved:
            result.valid = false;
            result.issue = ShortcutValidationIssue::Reserved;
            result.firstIndex = index;
            result.binding = binding;
            return result;
        }
        if (definition.optional &&
            (binding == MakeShortcutBinding('R') || ShortcutVirtualKey(binding) == VK_DELETE)) {
            return {false, ShortcutValidationIssue::Reserved, index, index, binding};
        }
        if (definition.requiresModifier && ShortcutModifiers(binding) == 0u) {
            return {false, ShortcutValidationIssue::ModifierRequired, index, index, binding};
        }
        for (std::size_t previous = 0u; previous < index; ++previous) {
            if (binding != ShortcutBindingAt(settings, previous)) continue;
            result.valid = false;
            result.issue = ShortcutValidationIssue::Duplicate;
            result.firstIndex = previous;
            result.conflictingIndex = index;
            result.binding = binding;
            return result;
        }
    }
    return result;
}

inline short ViewportZoomShortcutDelta(const AppSettings& settings, std::uint16_t binding) noexcept {
    const auto action = ResolveConfiguredShortcut(settings, binding);
    if (action == ShortcutAction::ZoomIn) return WHEEL_DELTA;
    if (action == ShortcutAction::ZoomOut) return -WHEEL_DELTA;
    if (action != ShortcutAction::None ||
        (ShortcutModifiers(binding) & (kShortcutModifierCtrl | kShortcutModifierAlt))) return 0;
    // The main keyboard's + / = and - remain aliases for the original keypad
    // bindings until that action is rebound. Shift produces '+' on many layouts.
    if (ShortcutVirtualKey(binding) == VK_OEM_PLUS && settings.shortcutZoomIn == MakeShortcutBinding(VK_ADD))
        return WHEEL_DELTA;
    if (ShortcutVirtualKey(binding) == VK_OEM_MINUS && settings.shortcutZoomOut == MakeShortcutBinding(VK_SUBTRACT))
        return -WHEEL_DELTA;
    return 0;
}

inline ShortcutAction ResolveConfiguredShortcut(const AppSettings& settings,
    std::uint16_t binding) noexcept {
    if (binding == 0u) return ShortcutAction::None;
    ShortcutAction result = ShortcutAction::None;
    bool found = false;
    const auto consider = [&](std::uint16_t candidate, ShortcutAction action) noexcept {
        if (candidate != binding) return;
        if (found) {
            result = ShortcutAction::None;
            return;
        }
        found = true;
        result = action;
    };
    for (const auto& definition : kShortcutDefinitions) consider(settings.*definition.member, definition.action);
    return result;
}

inline bool ShortcutActionAllowed(ShortcutAction action, ShortcutContext context) noexcept {
    if (action == ShortcutAction::None) return false;
    switch (context) {
    case ShortcutContext::Normal:
        return true;
    case ShortcutContext::Thumbnail:
        return action == ShortcutAction::Fullscreen || action == ShortcutAction::ToggleFileDetails ||
            action == ShortcutAction::ToggleThumbnailBrowser || action == ShortcutAction::Delete;
    case ShortcutContext::Compare:
        return action == ShortcutAction::Copy || action == ShortcutAction::Fit ||
            action == ShortcutAction::Actual || action == ShortcutAction::Fullscreen ||
            action == ShortcutAction::ColorSampler || action == ShortcutAction::ToggleFileDetails ||
            action == ShortcutAction::ToggleThumbnailBrowser || action == ShortcutAction::Paste ||
            action == ShortcutAction::ZoomIn || action == ShortcutAction::ZoomOut;
    case ShortcutContext::Edit:
        return action == ShortcutAction::Fit || action == ShortcutAction::Actual ||
            action == ShortcutAction::Fullscreen;
    case ShortcutContext::Pdf:
        return action == ShortcutAction::Fit || action == ShortcutAction::Actual ||
            action == ShortcutAction::Fullscreen || action == ShortcutAction::Previous ||
            action == ShortcutAction::Next || action == ShortcutAction::ToggleFileDetails;
    case ShortcutContext::Sequence:
        return action == ShortcutAction::Fit || action == ShortcutAction::Actual ||
            action == ShortcutAction::Fullscreen || action == ShortcutAction::Previous ||
            action == ShortcutAction::Next;
    case ShortcutContext::Model3D:
        return action == ShortcutAction::Fit || action == ShortcutAction::ToggleFileDetails ||
            action == ShortcutAction::Fullscreen;
    case ShortcutContext::Ocr:
        return action == ShortcutAction::Fit || action == ShortcutAction::Actual ||
            action == ShortcutAction::Fullscreen;
    }
    return false;
}

inline ShortcutAction FixedShortcutFallback(std::uint16_t binding,
    ShortcutContext context) noexcept {
    ShortcutAction action = ShortcutAction::None;
    if (binding == MakeShortcutBinding('R')) {
        action = ShortcutAction::Reload;
    } else if (binding == MakeShortcutBinding('I')) {
        action = ShortcutAction::ColorSampler;
    } else if (binding == MakeShortcutBinding(VK_DELETE)) {
        action = ShortcutAction::Delete;
    } else if (binding == MakeShortcutBinding('V', kShortcutModifierCtrl)) {
        action = ShortcutAction::Paste;
    }
    if (action == ShortcutAction::Reload) {
        return ShortcutActionAllowed(action, context) ? action : ShortcutAction::None;
    }
    if (action == ShortcutAction::ColorSampler) {
        return ShortcutActionAllowed(action, context) ? action : ShortcutAction::None;
    }
    if (action == ShortcutAction::Delete) {
        return ShortcutActionAllowed(action, context) ? action : ShortcutAction::None;
    }
    if (action == ShortcutAction::Paste) {
        return ShortcutActionAllowed(action, context) ? action : ShortcutAction::None;
    }
    return ShortcutActionAllowed(action, context) ? action : ShortcutAction::None;
}

constexpr UINT kSettingsRequestClearCaches = WM_APP + 512;
constexpr UINT kSettingsCacheClearCompleted = WM_APP + 513;

struct SettingsDialogResult {
    bool accepted = false;
    bool clearMemoryCache = false;
    bool settingsChanged = false;
};

enum class OcrConfigFocus : std::uint8_t {
    None,
    SecretId,
    SecretKey
};

enum class SettingsSection : int {
    General = 0,
    Viewing = 1,
    EditingOcr = 2,
    FilesSystem = 3,
    Shortcuts = 4,
    Help = 5,
};

std::wstring SettingsFilePath();
AppSettings LoadSettings();
bool SaveSettings(AppSettings& settings, bool ocrSecretExplicitlyEdited = false);
bool SaveSettings(const AppSettings& settings, bool ocrSecretExplicitlyEdited = false);
// The most recent failed settings save may be queued again only when its
// failure occurred before physical publication was submitted.
bool SettingsSaveCanRetry() noexcept;
// Final destination or durable recovery object to inspect after an ambiguous
// or recovery-bearing save failure. Empty means no inspection path exists.
std::wstring SettingsSaveInspectionPath();
// Fast, independent persistence for the last real normal-window rectangle.
// This deliberately bypasses the heavier merged settings writer so window
// move/resize never waits on DPAPI/INI merge/cross-process settings retries.
bool SaveWindowPlacementState(const AppSettings& settings);
SettingsDialogResult ShowSettingsDialog(
    HWND owner,
    HINSTANCE instance,
    AppSettings& settings,
    OcrConfigFocus focus = OcrConfigFocus::None,
    SettingsSection initialSection = SettingsSection::General);
bool RegisterOpenWithCurrentExecutable(HWND owner, std::uint64_t associationExtensionMask);
// Repairs stale per-user associations created from a development build so Explorer
// no longer watches build\vscode\Qiewer.exe as an icon source. This is silent and
// intentionally does not broadcast SHCNE_ASSOCCHANGED on normal startup.
void RepairDevelopmentAssociationBinding();
bool UnregisterOpenWithCurrentExecutable(HWND owner);
void OpenWindowsDefaultAppsSettings(HWND owner);

}  // namespace fasticc
