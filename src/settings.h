#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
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

struct AppSettings {
    int lastSequenceFps = 30;
    int cropJpegQuality = 95;
    int quickJpegQuality = 90;
    int quickPngQuality = 90;
    int chromaLastCombineMode = 0;  // 0=Replace, 1=Add, 2=Subtract
    int browseSortMode = 0;         // 0=FollowExplorer, 1=NameAsc, 2=NameDesc, 3=ModifiedDesc, 4=ModifiedAsc, 5=SizeDesc, 6=SizeAsc
    int wheelBehavior = 0;           // 0=Zoom, 1=Previous/Next, 2=Long-image scroll
    bool sequenceAutoLoop = true;
    bool preferRasterCompanion = true;
    bool overwriteOriginal = false;
    bool rotateAutoSave = false;
    bool autoFit = true;
    bool fileDetailsHidden = false;
    bool thumbnailSidebarExpanded = true;
    int thumbnailSidebarWidth = 280;
    int thumbnailSortMode = 0;
    std::wstring thumbnailRecentFolders;
    std::wstring thumbnailFrequentFolders;
    std::wstring thumbnailFavoriteFolders;
    bool toolbarShowOnStartup = false;
    bool toolbarAutoHideEnabled = true;
    double toolbarAutoHideSeconds = 0.25;
    bool startMaximized = true;
    bool openLastSessionOnStartup = false;
    bool rightMouseGestures = true;
    bool showGestureResultHint = true;
    bool preserveTemporaryGroup = true;
    bool compareDefaultSync = true;
    bool rememberZoomMode = false;
    bool confirmDelete = false;
    bool autoRefreshExternalChanges = true;
    bool uiAnimations = true;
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

std::wstring SettingsFilePath();
AppSettings LoadSettings();
bool SaveSettings(AppSettings& settings);
bool SaveSettings(const AppSettings& settings);
// Fast, independent persistence for the last real normal-window rectangle.
// This deliberately bypasses the heavier merged settings writer so window
// move/resize never waits on DPAPI/INI merge/cross-process settings retries.
bool SaveWindowPlacementState(const AppSettings& settings);
SettingsDialogResult ShowSettingsDialog(
    HWND owner,
    HINSTANCE instance,
    AppSettings& settings,
    OcrConfigFocus focus = OcrConfigFocus::None);
bool RegisterOpenWithCurrentExecutable(HWND owner, std::uint64_t associationExtensionMask);
// Repairs stale per-user associations created from a development build so Explorer
// no longer watches build\vscode\Qiewer.exe as an icon source. This is silent and
// intentionally does not broadcast SHCNE_ASSOCCHANGED on normal startup.
void RepairDevelopmentAssociationBinding();
bool UnregisterOpenWithCurrentExecutable(HWND owner);
void OpenWindowsDefaultAppsSettings(HWND owner);

}  // namespace fasticc
