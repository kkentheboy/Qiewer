#include "settings.h"
#include "editor_shell_theme.h"
#include "ui_theme.h"
#include "file_associations.h"
#include "settings_persistence.h"
#include "win32_dialogs.h"
#include "editor_integration.h"
#include "tooltip_catalog.h"
#include "diagnostics.h"
#include "thumbnail_registration.h"
#include "temporary_group.h"
#include "thread_pool.h"
#include "edit_control_centering.h"
#include "ui/numeric_scrub_edit.h"
#include "ui/lucide_icons.h"
#include "operation_gate.h"
#include "save_policy.h"
#include "ipc/isolated_process_launch.h"

#include <commctrl.h>
#include <richedit.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <dpapi.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <map>
#include <string>
#include <atomic>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

#ifndef QIEWER_VERSION_WIDE
#define QIEWER_VERSION_WIDE L"unknown"
#endif

namespace fasticc {
namespace {

constexpr COLORREF SettingsColor(UiRgb color) noexcept { return RGB(color.r, color.g, color.b); }

constexpr wchar_t kSettingsClassName[] = L"QiewerSettingsWindow";
constexpr UINT_PTR kSettingsFieldBorderSubclassId = 0x53464252; // 'SFBR'
constexpr UINT kIdJpegQuality = 2003;
constexpr UINT kIdQuickJpegQuality = 2004;
constexpr UINT kIdQuickPngQuality = 2005;
constexpr UINT kIdAutoLoop = 2010;
constexpr UINT kIdPreferRaster = 2011;
constexpr UINT kIdRegister = 2013;
constexpr UINT kIdUnregister = 2014;
constexpr UINT kIdDefaultApps = 2015;
constexpr UINT kIdClearCache = 2016;
constexpr UINT kIdSave = 2017;
constexpr UINT kIdCancel = 2018;
constexpr UINT kIdOverwriteOriginal = 2019;
constexpr UINT kIdStaticEditorPath = 2040;
constexpr UINT kIdBrowseStaticEditor = 2041;
constexpr UINT kIdRawEditorPath = 2042;
constexpr UINT kIdBrowseRawEditor = 2043;
constexpr UINT kIdPsdEditorPath = 2044;
constexpr UINT kIdBrowsePsdEditor = 2045;
constexpr UINT kIdAiEditorPath = 2046;
constexpr UINT kIdBrowseAiEditor = 2047;
constexpr UINT kIdDetectEditors = 2048;
constexpr UINT kIdAutoFit = 2031;
constexpr UINT kIdToolbarAutoHideEnabled = 2069;
constexpr UINT kIdToolbarAutoHideSeconds = 2035;
constexpr UINT kIdRightMouseGestures = 2070;
constexpr UINT kIdShowGestureResultHint = 2071;
constexpr UINT kIdPreserveTemporaryGroup = 2072;
constexpr UINT kIdCompareDefaultSync = 2073;
constexpr UINT kIdRememberZoomMode = 2074;
constexpr UINT kIdConfirmDelete = 2075;
constexpr UINT kIdAutoRefreshExternalChanges = 2076;
constexpr UINT kIdUiAnimations = 2077;
constexpr UINT kIdClearTemporaryGroup = 2079;
constexpr UINT kIdToolbarShowOnStartup = 2080;
constexpr UINT kIdStartMaximized = 2081;
constexpr UINT kIdOpenLastSessionOnStartup = 2082;
constexpr UINT kIdWheelBehavior = 2083;
constexpr UINT kIdOcrEngine = 2084;
constexpr UINT kIdAutoSaveEdits = 2032;
constexpr UINT kIdReplaceSourceAfterFormatChange = 2033;
constexpr UINT kIdSettingsTabGeneral = 2036;
constexpr UINT kIdSettingsTabViewing = 2085;
constexpr UINT kIdSettingsTabEditing = 2037;
constexpr UINT kIdSettingsTabFiles = 2038;
constexpr UINT kIdSettingsTabShortcuts = 2086;
constexpr UINT kIdSettingsTabHelp = 2039;
constexpr UINT kIdShowModeHelpButton = 2087;
constexpr UINT kIdRawJpegGroupBrowse = 2088;
constexpr UINT kIdSaveOpaqueAsJpeg = 2089;
constexpr UINT kIdEditDefaultSaveFormat = 2090;
constexpr UINT kIdOpenPreferredRawJpegMember = 2091;
constexpr UINT kIdShortcutBase = 2300;
constexpr UINT kIdShortcutReset = 2400;
constexpr UINT kIdShortcutStatus = 2401;
constexpr UINT kIdSettingsSearch = 2220;
constexpr UINT kIdSettingsSearchClear = 2221;
constexpr UINT kIdSettingsSearchCount = 2222;
constexpr UINT kIdSettingsSearchResults = 2223;
constexpr int kSettingsGeneralTab = 0;
constexpr int kSettingsViewingTab = 1;
constexpr int kSettingsEditingOcrTab = 2;
constexpr int kSettingsFilesSystemTab = 3;
constexpr int kSettingsShortcutTab = 4;
constexpr int kSettingsHelpTab = 5;
constexpr std::array<UINT, 6> kSettingsTabIds = {
    kIdSettingsTabGeneral, kIdSettingsTabViewing, kIdSettingsTabEditing,
    kIdSettingsTabFiles, kIdSettingsTabShortcuts, kIdSettingsTabHelp
};

int SettingsSectionTabIndex(SettingsSection section) noexcept {
    // Keep the public semantic section separate from the left-navigation order.
    // Callers target a section, while this table owns the current presentation
    // index; reordering the navigation must not silently retarget a deep link.
    switch (section) {
    case SettingsSection::General: return kSettingsGeneralTab;
    case SettingsSection::Viewing: return kSettingsViewingTab;
    case SettingsSection::EditingOcr: return kSettingsEditingOcrTab;
    case SettingsSection::FilesSystem: return kSettingsFilesSystemTab;
    case SettingsSection::Shortcuts: return kSettingsShortcutTab;
    case SettingsSection::Help: return kSettingsHelpTab;
    }
    return kSettingsGeneralTab;
}

constexpr auto kShortcutMembers = []() constexpr {
    std::array<ShortcutMember, kShortcutDefinitions.size()> members{};
    for (std::size_t index = 0u; index < members.size(); ++index) members[index] = kShortcutDefinitions[index].member;
    return members;
}();
constexpr auto kShortcutLabels = []() constexpr {
    std::array<const wchar_t*, kShortcutDefinitions.size()> labels{};
    for (std::size_t index = 0u; index < labels.size(); ++index) labels[index] = kShortcutDefinitions[index].label;
    return labels;
}();
constexpr UINT kIdThumbnailStatus = 2053;
constexpr UINT kIdThumbnailRepair = 2054;
constexpr UINT kIdThumbnailRefresh = 2055;
constexpr UINT kIdOcrSecretId = 2056;
constexpr UINT kIdOcrSecretKey = 2057;
constexpr UINT kIdHelpNavBase = 2060;
constexpr UINT kHelpNavCount = 8;
constexpr UINT kIdAssociationGroupBase = 2100;
constexpr UINT kSettingsEditorsDetected = WM_APP + 0x71;
constexpr UINT kSettingsThumbnailCheckCompleted = WM_APP + 0x72;
constexpr UINT kSettingsFocusRawJpegOpen = WM_APP + 0x73;
constexpr DWORD kThumbnailSelfCheckTimeoutMs = 5000u;
std::atomic<std::uint64_t> gSettingsWindowToken{1u};


constexpr std::array<const wchar_t*, kHelpNavCount> kHelpSectionHeadings = {
    L"浏览", L"编辑", L"裁剪", L"对比", L"OCR", L"压缩", L"选片篮", L"快捷键"
};

std::wstring FormatHelpKey(std::uint16_t binding) {
    const std::wstring formatted = FormatShortcutBinding(binding);
    return formatted.empty() ? L"未设置" : formatted;
}

std::wstring BuildSettingsHelpText(const AppSettings& settings) {
    const std::wstring prev = FormatHelpKey(settings.shortcutPrevious);
    const std::wstring next = FormatHelpKey(settings.shortcutNext);
    const std::wstring first = FormatHelpKey(settings.shortcutFirstItem);
    const std::wstring last = FormatHelpKey(settings.shortcutLastItem);
    const std::wstring rotL = FormatHelpKey(settings.shortcutRotateLeft);
    const std::wstring rotR = FormatHelpKey(settings.shortcutRotateRight);
    const std::wstring fit = FormatHelpKey(settings.shortcutFit);
    const std::wstring actual = FormatHelpKey(settings.shortcutActual);
    const std::wstring zoomIn = FormatHelpKey(settings.shortcutZoomIn);
    const std::wstring zoomOut = FormatHelpKey(settings.shortcutZoomOut);
    const std::wstring lockZoom = FormatHelpKey(settings.shortcutLockZoom);
    const std::wstring fullscreen = FormatHelpKey(settings.shortcutFullscreen);
    const std::wstring invert = FormatHelpKey(settings.shortcutInvert);
    const std::wstring bw = FormatHelpKey(settings.shortcutBlackWhitePreview);
    const std::wstring copy = FormatHelpKey(settings.shortcutCopy);
    const std::wstring paste = FormatHelpKey(settings.shortcutPaste);
    const std::wstring del = FormatHelpKey(settings.shortcutDelete);
    const std::wstring reload = FormatHelpKey(settings.shortcutReload);
    const std::wstring open = FormatHelpKey(settings.shortcutOpen);
    const std::wstring save = FormatHelpKey(settings.shortcutSave);
    const std::wstring undo = FormatHelpKey(settings.shortcutUndo);
    const std::wstring redo = FormatHelpKey(settings.shortcutRedo);
    const std::wstring sampler = FormatHelpKey(settings.shortcutColorSampler);
    const std::wstring crop = FormatHelpKey(settings.shortcutQuickCrop);
    const std::wstring resize = FormatHelpKey(settings.shortcutQuickResize);
    const std::wstring thumb = FormatHelpKey(settings.shortcutThumbnail);
    const std::wstring details = FormatHelpKey(settings.shortcutFileDetails);
    const std::wstring rawJpg = FormatHelpKey(settings.shortcutSwitchRawJpeg);
    const std::wstring help = FormatHelpKey(settings.shortcutModeHelp);
    const std::wstring playPause = FormatHelpKey(settings.shortcutPlayPause);
    const std::wstring framePrev = FormatHelpKey(settings.shortcutStepFramePrev);
    const std::wstring frameNext = FormatHelpKey(settings.shortcutStepFrameNext);
    const std::wstring diff = FormatHelpKey(settings.shortcutDifferencePreview);
    const std::wstring cmpPrev = FormatHelpKey(settings.shortcutCompareGroupPrev);
    const std::wstring cmpNext = FormatHelpKey(settings.shortcutCompareGroupNext);
    const std::wstring editOrig = FormatHelpKey(settings.shortcutEditToggleOriginal);
    const std::wstring pdfSearch = FormatHelpKey(settings.shortcutPdfSearch);
    const std::wstring rollHold = FormatHelpKey(settings.shortcutModelRollHold);
    const std::wstring rollReset = FormatHelpKey(settings.shortcutModelResetRoll);

    std::wstring text;
    text += L"浏览\r\n";
    text += L"• 当前切换与视图：" + prev + L" / " + next + L" 上一张/下一张、" + first + L" / " + last +
        L" 首张/末张、" + rotL + L" / " + rotR + L" 向左/向右旋转、" + fit + L" 适应窗口、" + actual +
        L" 实际大小、" + zoomIn + L" / " + zoomOut + L" 放大/缩小、" + lockZoom + L" 锁定当前比例、" +
        fullscreen + L" 全屏。\r\n";
    text += L"• 画面效果与常用操作：" + invert + L" 反相、" + bw + L" 黑白预览、" + undo + L" / " + redo +
        L" 撤销/重做、" + thumb + L" 缩略图栏、" + details + L" 文件信息、" + rawJpg +
        L" 切换 RAW/JPEG、" + reload + L" 重新加载、" + del + L" 删除、" + help + L" 打开操作帮助。\r\n";
    text += L"• GIF 默认在普通浏览模式按原始帧时间自动播放（同样支持 APNG 等动态图像），可用 " + playPause + L" 播放/暂停、" +
        framePrev + L" / " + frameNext + L" 步进帧；也可手动进入序列帧模式。\r\n";
    text += L"• " + paste + L" 粘贴图片时按场景提供“取消 / 进入对比 / 替换”，避免直接覆盖当前浏览内容。\r\n";
    text += L"• 启用右键手势时，在单图上按住右键向右拖动越过视口宽度 32% 并松开可进入双图对比，向上拖动可加入顶部选片篮，圈选闭合区域可快速打码或文字识别。\r\n\r\n";

    text += L"编辑\r\n";
    text += L"怎么开始\r\n";
    text += L"• 自动优化：拖动参数先快速预览，松手后完成处理；按住 Space 临时查看原图。\r\n";
    text += L"• 完整编辑：支持 " + undo + L" / " + redo + L" 撤销与重做、" + save + L" 保存、" + crop +
        L" 切换裁剪、" + editOrig + L" 切换对比原图、按住 " + diff + L" 查看差异热力图。\r\n";
    text += L"• 批注打码：选框 / 套索 / 画笔均直接作用于图片；画笔滚轮调节大小；Enter——确认；Esc——退出。\r\n";
    text += L"• 快速打码：普通浏览时按住右键围出闭合区域并选择“快速打码”，直接以套索马赛克填充圈内。\r\n";
    text += L"• 取色操作：快捷键 " + sampler + L"，移动鼠标查看颜色，单击复制 HEX；Esc——退出。\r\n";
    text += L"• 抠像：范围分为“全图同色 / 相连区域”，操作分为“移除 / 恢复”；单击图片只产生本次预览，点“应用”提交，Ctrl+Z——撤销上一条已应用操作；Enter——应用 / 完成；Esc——撤销本次 / 退出。\r\n\r\n";

    text += L"裁剪\r\n";
    text += L"• 浏览时按 " + crop + L" 进入快速裁剪，Ctrl + 滚轮切换裁剪比例。完整编辑的裁剪工具也可从菜单选比例。\r\n";
    text += L"• 浏览时按 " + resize + L" 进入快速缩放变换，宽高输入框内按 Enter 应用预览；输入框外按 Enter 确认并安全保存，Esc 取消并返回浏览。\r\n";
    text += L"• 快速裁剪按原图像素裁切，不放大。锁定比例时，尺寸达到图像边界后会按比例限制。\r\n";
    text += L"• 拖动边框或四角——调整范围；四角外侧拖动——旋转裁剪框；按住 Shift——旋转吸附 15°。\r\n";
    text += L"• Enter——确认；快速裁剪中按 Esc——取消未确认的裁剪并返回浏览。\r\n\r\n";

    text += L"对比\r\n";
    text += L"怎么开始\r\n";
    text += L"• 进入对比：保留当前图片；最多显示 4 个分栏，可通过 ← / → 切换当前窗格单图，或 " + cmpPrev +
        L" / " + cmpNext + L" 执行显式成组导航（仅按当前组临时切换，不建立或保存版本集合）。\r\n";
    text += L"• 常用键位：按住 " + diff + L" 查看差异热力图；" + bw + L" 黑白预览；" + sampler +
        L" 取色；" + copy + L" / " + paste + L" 复制与粘贴；" + fit + L" / " + actual + L" 适应与实际大小；" +
        thumb + L" 缩略图；" + details + L" 文件信息；Esc——退出对比。\r\n";
    text += L"• 普通单图浏览时，从资源管理器把图片拖到画面左 / 右 / 上 / 下边缘——进入对应方向的双图对比；拖当前分栏图片到另一分栏——交换。\r\n";
    text += L"• 空分栏会直接显示当前原图所在文件夹的图片缩略图，图片较多时在空分栏内滚轮浏览。\r\n\r\n";

    text += L"OCR\r\n";
    text += L"• 默认使用“Windows 本地（默认）”离线识别引擎，识别计算在本机完成，无需任何云端配置，也不会把图像发送到网络。\r\n";
    text += L"• 如需更高复杂场景精度，可在“编辑与 OCR”中将识别引擎切换为“腾讯云”，展开并填写 SecretId / SecretKey 后使用。\r\n";
    text += L"• 右键围出区域后选择“文字识别”可只识别圈内区域；PDF 阅读模式支持 " + pdfSearch + L" 全文搜索与内容识别。\r\n\r\n";

    text += L"压缩与导出\r\n";
    text += L"• 快速压缩——结果显示体积变化、输出尺寸和目标文件，确认按钮会说明如何处理原图（压缩对比中按住 " + diff + L" 可查看差异热力图）。\r\n";
    text += L"• 转换磁盘文件——支持 JPG、PNG、BMP、TIFF，可设置质量、最长边或体积上限。要导出未保存的编辑，请在编辑器中选择“保存副本”。\r\n";
    text += L"• Qiewer 不会为了满足尺寸主动把小图放大。\r\n\r\n";

    text += L"选片篮\r\n";
    text += L"• 在图片上按住鼠标右键向上拖动并松开——加入顶部选片篮；最多 12 张。\r\n";
    text += L"• 拖动过程中画面中心偏下会显示“松开：…”提示，真正动作只在松开右键时提交。\r\n";
    text += L"• 右键临时图片——取消固定；右侧按钮——清空、导出或收起；收起后点击顶部中央的小展开按钮——重新展开。\r\n";
    text += L"• 选片篮只保存用户主动加入的图片。固定目录请用缩略图侧栏的「常用文件夹」。\r\n\r\n";

    text += L"快捷键\r\n";
    text += L"• 所有浏览、图像调整、面板、动图播放及模式专属快捷键均可在“快捷键”页直接点击录入修改；修改发生冲突时将实时提示替换、互换或取消。\r\n";
    text += L"• 当前文件与编辑：" + open + L" 打开、" + save + L" 保存、" + copy + L" 复制、" + paste + L" 粘贴、" +
        invert + L" 反相、" + bw + L" 黑白预览、" + undo + L" 撤销、" + redo + L" 重做、" + del + L" 删除、" + reload + L" 重载。\r\n";
    text += L"• 当前 3D 视口：按住 " + rollHold + L" 拖动鼠标旋转镜头，" + rollReset + L" 重置旋转角，" + fit + L" 适应窗口，" + details + L" 文件信息。\r\n";
    text += L"• 保留安全键：Esc、Enter、Tab、Alt+F4 以及模式内确认/退出类安全键始终保留，不可被普通快捷键覆盖。\r\n";
    return text;
}

// Performance/storage tuning is a product runtime policy (runtime_tuning.h),
// not a user preference. Legacy INI keys are simply ignored by this UI.

constexpr wchar_t kSettingsSwitchStateProperty[] = L"Qiewer.SettingsSwitchState";
constexpr UINT_PTR kSettingsSwitchOff = 1u;
constexpr UINT_PTR kSettingsSwitchOn = 2u;

bool SettingsSwitchChecked(HWND control, bool fallback = false) noexcept {
    if (!control) return fallback;
    const HANDLE value = GetPropW(control, kSettingsSwitchStateProperty);
    if (!value) return fallback;
    return reinterpret_cast<UINT_PTR>(value) == kSettingsSwitchOn;
}

void SetSettingsSwitchChecked(HWND control, bool checked, bool redraw = true) noexcept {
    if (!control) return;
    SetPropW(control, kSettingsSwitchStateProperty,
        reinterpret_cast<HANDLE>(checked ? kSettingsSwitchOn : kSettingsSwitchOff));
    if (redraw) InvalidateRect(control, nullptr, TRUE);
}

std::uint64_t AssociationMaskFromGroupChecks(
    const std::array<HWND, static_cast<std::size_t>(AssociationGroup::Count)>& checks,
    std::uint64_t fallbackMask) {
    std::uint64_t mask = 0;
    for (std::size_t index = 0; index < checks.size(); ++index) {
        const HWND control = checks[index];
        const bool checked = SettingsSwitchChecked(
            control, (fallbackMask & AssociationGroupMask(static_cast<AssociationGroup>(index))) != 0);
        if (checked) mask |= AssociationGroupMask(static_cast<AssociationGroup>(index));
    }
    return mask & AllAssociationExtensionMask();
}

std::wstring ExecutablePath() {
    std::vector<wchar_t> buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::wstring(buffer.data(), length);
}

int Scale(HWND hwnd, int value) {
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96u;
    return MulDiv(value, static_cast<int>(dpi == 0 ? 96u : dpi), 96);
}

std::wstring ControlText(HWND control) {
    if (!control) {
        return {};
    }
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<std::size_t>(std::max(0, length)) + 1, L'\0');
    GetWindowTextW(control, text.data(), static_cast<int>(text.size()));
    text.resize(static_cast<std::size_t>(std::max(0, length)));
    return text;
}

void SetControlText(HWND control, const std::wstring& text) {
    if (control) {
        SetWindowTextW(control, text.c_str());
    }
}

WORD HotkeyControlWordFromBinding(std::uint16_t binding) noexcept {
    BYTE modifiers = 0u;
    const std::uint8_t virtualKey = ShortcutVirtualKey(binding);
    const std::uint8_t stored = ShortcutModifiers(binding);
    if ((stored & kShortcutModifierCtrl) != 0u) modifiers |= HOTKEYF_CONTROL;
    if ((stored & kShortcutModifierShift) != 0u) modifiers |= HOTKEYF_SHIFT;
    if ((stored & kShortcutModifierAlt) != 0u) modifiers |= HOTKEYF_ALT;
    switch (virtualKey) {
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_INSERT:
    case VK_DELETE:
    case VK_DIVIDE:
        modifiers |= HOTKEYF_EXT;
        break;
    default:
        break;
    }
    return MAKEWORD(virtualKey, modifiers);
}

std::uint16_t BindingFromHotkeyControlWord(WORD hotkey) noexcept {
    const BYTE virtualKey = LOBYTE(hotkey);
    const BYTE hotkeyModifiers = HIBYTE(hotkey);
    if (virtualKey == 0u) return 0u;
    std::uint8_t modifiers = 0u;
    if ((hotkeyModifiers & HOTKEYF_CONTROL) != 0u) modifiers |= kShortcutModifierCtrl;
    if ((hotkeyModifiers & HOTKEYF_SHIFT) != 0u) modifiers |= kShortcutModifierShift;
    if ((hotkeyModifiers & HOTKEYF_ALT) != 0u) modifiers |= kShortcutModifierAlt;
    return MakeShortcutBinding(virtualKey, modifiers);
}


long ParseLong(HWND control, long fallback, long minimum, long maximum) {
    const std::wstring text = ControlText(control);
    wchar_t* end = nullptr;
    const long value = wcstol(text.c_str(), &end, 10);
    if (!end || end == text.c_str()) {
        return fallback;
    }
    return std::clamp(value, minimum, maximum);
}

double ParseAutoHideSeconds(HWND control, double fallback, double minimum, double maximum) {
    std::wstring text = ControlText(control);
    std::replace(text.begin(), text.end(), L',', L'.');
    wchar_t* end = nullptr;
    const double value = wcstod(text.c_str(), &end);
    if (!end || end == text.c_str() || !std::isfinite(value)) return fallback;
    return std::clamp(value, minimum, maximum);
}

std::wstring FormatAutoHideSeconds(double value) {
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%.2f", value);
    return buffer;
}

struct ControlPlacement {
    HWND hwnd = nullptr;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int tab = 0;  // 0..5 content tabs, -1 footer, -2 header chrome, -4 backdrops
    bool collapsed = false;
};

struct CachedChildClip {
    bool active = false;
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    int width = 0;
    int height = 0;
};

struct SectionCard {
    std::wstring title;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int tab = 0;
};

struct SettingsSearchEntry {
    HWND target = nullptr;
    int tab = 0;
    std::wstring section;
    std::wstring label;
    std::wstring indexedText;
};

struct SettingsWindowState;
bool IsSettingsSwitch(const SettingsWindowState& state, HWND control);

LRESULT CALLBACK SettingsOwnerDrawSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR subclassId,
    DWORD_PTR refData);

LRESULT CALLBACK SettingsFieldBorderSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR subclassId,
    DWORD_PTR refData);

struct SettingsAsyncState {
    std::atomic_bool editorDetectionCancel{false};
    std::atomic<std::uint64_t> editorDetectionGeneration{0u};
    std::mutex editorDetectionMutex;
    std::optional<DetectedEditors> pendingDetectedEditors;

    std::atomic_bool thumbnailCheckCancel{false};
    std::atomic<std::uint64_t> thumbnailCheckGeneration{0u};
    std::mutex thumbnailCheckMutex;
    std::optional<ThumbnailProviderStatus> pendingThumbnailStatus;
    bool pendingThumbnailCheckTimedOut = false;
};

struct SettingsWindowState {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    AppSettings edited;
    AppSettings* liveSettings = nullptr;
    SettingsDialogResult result;
    qiewer::editorshell::RoundRectSurfaceCache controlSurfaceCache;
    HFONT font = nullptr;
    HFONT emphasisFont = nullptr;
    HFONT tabFont = nullptr;
    HFONT numericFont = nullptr;
    HBRUSH background = nullptr;
    HBRUSH cardBackground = nullptr;
    HBRUSH fieldBackground = nullptr;
    UINT dpi = 96;
    std::uint64_t windowToken = 0u;
    bool editorDetectionBusy = false;
    bool editorDetectionShowResult = false;
    bool thumbnailCheckBusy = false;
    bool suppressOcrSecretEditTracking = false;
    bool ocrSecretExplicitlyEdited = false;
    std::shared_ptr<SettingsAsyncState> async = std::make_shared<SettingsAsyncState>();
    int scrollY = 0;
    int scrollX = 0; // right-content horizontal fallback for narrow work areas
    int wheelRemainder = 0;
    int activeTab = 0;
    bool tabVisibilityInitialized = false;
    int creationTab = 0;
    OcrConfigFocus ocrFocus = OcrConfigFocus::None;
    std::vector<ControlPlacement> controls;
    std::vector<SectionCard> sectionCards;
    // Recomputed per viewport: original descriptors retain their immutable geometry.
    std::vector<ControlPlacement> measuredControls;
    std::vector<SectionCard> measuredCards;
    int navigationWidthLogical = 164;
    bool narrowLayout = false;
    // The measured descriptors stay valid while the user scrolls.  Keeping
    // this bit separate from scrollY avoids rebuilding every card and control
    // for each wheel tick; WM_SIZE/WM_DPICHANGED force a fresh pass.
    bool layoutDirty = true;

    // Search is a presentation-only index over the existing native controls.
    // It never owns an AppSettings value or participates in persistence.
    HWND searchEdit = nullptr;
    HWND searchClear = nullptr;
    HWND searchCount = nullptr;
    HWND searchResults = nullptr;
    std::vector<SettingsSearchEntry> searchEntries;
    std::vector<std::size_t> searchMatches;

    HWND jpegQuality = nullptr;
    HWND quickJpegQuality = nullptr;
    HWND quickPngQuality = nullptr;
    std::array<HWND, kSettingsTabIds.size()> tabs{};
    HWND tabSeparator = nullptr;
    HWND headerBackdrop = nullptr;
    HWND contentHeaderBackdrop = nullptr;
    HWND footerBackdrop = nullptr;
    HWND cancelButton = nullptr;
    HWND saveButton = nullptr;
    HWND hoveredControl = nullptr;
    int verticalScrollMaximum = 0;
    bool verticalScrollVisible = false;
    bool verticalScrollbarHovered = false;
    bool horizontalScrollVisible = false;
    bool scrollbarVisibilityInitialized = false;
    HWND tooltipWindow = nullptr;
    std::map<HWND, std::wstring> tooltipTexts;
    std::vector<HWND> switchControls;
    std::array<HWND, kHelpNavCount> helpNavButtons{};
    HWND helpText = nullptr;
    int activeHelpSection = 0;
    std::array<LONG, kHelpNavCount> helpSectionOffsets{};
    bool helpSectionOffsetsReady = false;
    HWND autoLoop = nullptr;
    HWND preferRaster = nullptr;
    HWND rawJpegGroupBrowse = nullptr;
    HWND openPreferredRawJpegMember = nullptr;
    HWND overwriteOriginal = nullptr;
    HWND saveOpaqueAsJpeg = nullptr;
    HWND editDefaultSaveFormatLabel = nullptr;
    HWND editDefaultSaveFormat = nullptr;
    HWND staticEditorPath = nullptr;
    HWND rawEditorPath = nullptr;
    HWND psdEditorPath = nullptr;
    HWND aiEditorPath = nullptr;
    HWND ocrEngineLabel = nullptr;
    HWND ocrEngine = nullptr;
    HWND ocrSecretIdLabel = nullptr;
    HWND ocrSecretId = nullptr;
    HWND ocrSecretKeyLabel = nullptr;
    HWND ocrSecretKey = nullptr;
    HWND ocrLocalHint = nullptr;
    HWND wheelLabel = nullptr;
    HWND qualityRangeHint = nullptr;
    std::array<std::pair<HWND, HWND>, 3> qualityPairs{};
    struct EditorRowControls {
        HWND label = nullptr;
        HWND path = nullptr;
        HWND browse = nullptr;
    };
    std::array<EditorRowControls, 4> editorRows{};
    HWND detectEditorsButton = nullptr;
    HWND registerButton = nullptr;
    HWND shortcutStatusLabel = nullptr;
    HWND shortcutResetButton = nullptr;
    HWND shortcutSafetyText = nullptr;
    bool suppressShortcutChangeHandling = false;
    std::size_t conflictHighlightFirst = (std::numeric_limits<std::size_t>::max)();
    std::size_t conflictHighlightSecond = (std::numeric_limits<std::size_t>::max)();
    std::array<HWND, kShortcutMembers.size()> shortcutRowLabels{};
    std::unordered_map<HWND, CachedChildClip> clipCache;
    HWND autoFit = nullptr;
    HWND toolbarShowOnStartup = nullptr;
    HWND toolbarAutoHideEnabled = nullptr;
    HWND toolbarAutoHideSecondsLabel = nullptr;
    HWND startMaximized = nullptr;
    HWND openLastSessionOnStartup = nullptr;
    HWND toolbarAutoHideSeconds = nullptr;
    HWND toolbarAutoHideSecondsUnit = nullptr;
    HWND showModeHelpButton = nullptr;
    HWND rightMouseGestures = nullptr;
    HWND showGestureResultHint = nullptr;
    HWND preserveTemporaryGroup = nullptr;
    HWND compareDefaultSync = nullptr;
    HWND rememberZoomMode = nullptr;
    HWND confirmDelete = nullptr;
    HWND autoRefreshExternalChanges = nullptr;
    HWND uiAnimations = nullptr;
    HWND wheelBehavior = nullptr;
    HWND clearTemporaryGroup = nullptr;
    HWND autoSaveEdits = nullptr;
    HWND replaceSourceAfterFormatChange = nullptr;
    HWND thumbnailStatus = nullptr;
    HWND thumbnailDetail = nullptr;
    std::array<HWND, static_cast<std::size_t>(AssociationGroup::Count)> associationGroupChecks{};
    std::array<HWND, kShortcutMembers.size()> shortcutControls{};
};

void ApplyHelpTextFormatting(SettingsWindowState& state);
void CacheHelpSectionOffsets(SettingsWindowState& state);

void RefreshSettingsHelpText(SettingsWindowState& state) {
    if (!state.helpText || !IsWindow(state.helpText)) return;
    const std::wstring text = BuildSettingsHelpText(state.edited);
    SetWindowTextW(state.helpText, text.c_str());
    CacheHelpSectionOffsets(state);
    ApplyHelpTextFormatting(state);
}

void ClearShortcutConflictHighlight(SettingsWindowState& state) {
    const std::size_t first = state.conflictHighlightFirst;
    const std::size_t second = state.conflictHighlightSecond;
    state.conflictHighlightFirst = (std::numeric_limits<std::size_t>::max)();
    state.conflictHighlightSecond = (std::numeric_limits<std::size_t>::max)();
    if (first < state.shortcutControls.size() && state.shortcutControls[first]) {
        RedrawWindow(state.shortcutControls[first], nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
    if (second < state.shortcutControls.size() && state.shortcutControls[second]) {
        RedrawWindow(state.shortcutControls[second], nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
}

void SetShortcutStatusMessage(SettingsWindowState& state, const std::wstring& message) {
    if (!state.shortcutStatusLabel || !IsWindow(state.shortcutStatusLabel)) return;
    SetControlText(state.shortcutStatusLabel, message);
    InvalidateRect(state.shortcutStatusLabel, nullptr, TRUE);
}

void SyncSingleShortcutControl(SettingsWindowState& state, std::size_t index) {
    if (index >= state.shortcutControls.size()) return;
    HWND control = state.shortcutControls[index];
    if (!control) return;
    const bool prevSuppress = state.suppressShortcutChangeHandling;
    state.suppressShortcutChangeHandling = true;
    SendMessageW(control, HKM_SETHOTKEY,
        HotkeyControlWordFromBinding(state.edited.*kShortcutMembers[index]), 0);
    state.suppressShortcutChangeHandling = prevSuppress;
    RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
}

void PopulateShortcutControls(SettingsWindowState& state) {
    const bool prevSuppress = state.suppressShortcutChangeHandling;
    state.suppressShortcutChangeHandling = true;
    for (std::size_t index = 0; index < state.shortcutControls.size(); ++index) {
        HWND control = state.shortcutControls[index];
        if (!control) continue;
        SendMessageW(control, HKM_SETHOTKEY,
            HotkeyControlWordFromBinding(state.edited.*kShortcutMembers[index]), 0);
    }
    state.suppressShortcutChangeHandling = prevSuppress;
    ClearShortcutConflictHighlight(state);
}

void ReadShortcutControls(SettingsWindowState& state) {
    for (std::size_t index = 0; index < state.shortcutControls.size(); ++index) {
        HWND control = state.shortcutControls[index];
        if (!control) continue;
        const WORD hotkey = LOWORD(SendMessageW(control, HKM_GETHOTKEY, 0, 0));
        state.edited.*kShortcutMembers[index] = BindingFromHotkeyControlWord(hotkey);
    }
}

bool HandleShortcutControlInput(SettingsWindowState& state, std::size_t index, std::uint16_t candidate) {
    if (index >= kShortcutDefinitions.size()) return false;
    const std::uint16_t previousBinding = state.edited.*kShortcutMembers[index];
    const auto& definition = kShortcutDefinitions[index];
    if (candidate == 0u) {
        if (!definition.optional) {
            SyncSingleShortcutControl(state, index);
            SetShortcutStatusMessage(state,
                std::wstring(L"“") + definition.label + L"”为必填快捷键，不能清空。");
            return false;
        }
        ClearShortcutConflictHighlight(state);
        state.edited.*kShortcutMembers[index] = 0u;
        SyncSingleShortcutControl(state, index);
        SetShortcutStatusMessage(state,
            std::wstring(L"已清空“") + definition.label + L"”的快捷键。");
        RefreshSettingsHelpText(state);
        return true;
    }

    if (ValidateShortcutBinding(candidate) != ShortcutBindingStatus::Valid) {
        SyncSingleShortcutControl(state, index);
        SetShortcutStatusMessage(state,
            L"Esc、Enter、Tab、Alt+F4 为系统或模式安全保留键，无法分配。");
        return false;
    }
    if (definition.requiresModifier && ShortcutModifiers(candidate) == 0u) {
        SyncSingleShortcutControl(state, index);
        SetShortcutStatusMessage(state,
            std::wstring(L"“") + definition.label + L"”需要包含 Ctrl、Alt 或 Shift。");
        return false;
    }
    if (candidate == previousBinding) {
        ClearShortcutConflictHighlight(state);
        SyncSingleShortcutControl(state, index);
        return true;
    }

    const std::size_t conflictIdx = FindConflictingShortcutIndex(state.edited, index, candidate);
    if (conflictIdx >= kShortcutDefinitions.size()) {
        ClearShortcutConflictHighlight(state);
        state.edited.*kShortcutMembers[index] = candidate;
        SyncSingleShortcutControl(state, index);
        SetShortcutStatusMessage(state,
            std::wstring(L"已将“") + definition.label + L"”设为 " +
            FormatShortcutBinding(candidate) + L"（已同步更新帮助说明）。");
        RefreshSettingsHelpText(state);
        return true;
    }

    // Immediate live conflict resolution.
    state.conflictHighlightFirst = index;
    state.conflictHighlightSecond = conflictIdx;
    if (state.shortcutControls[index]) {
        RedrawWindow(state.shortcutControls[index], nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }
    if (state.shortcutControls[conflictIdx]) {
        RedrawWindow(state.shortcutControls[conflictIdx], nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
    }

    const auto& conflictDef = kShortcutDefinitions[conflictIdx];
    const std::wstring keyLabel = FormatShortcutBinding(candidate);
    SetShortcutStatusMessage(state,
        keyLabel + L" 与同一模式下的“" + conflictDef.label + L"”冲突，请选择处理方式。");

    // Check if swapping previousBinding onto conflictIdx is safe (no secondary conflict
    // and conflictDef allows empty if previousBinding == 0).
    const bool swapPossible =
        (previousBinding != 0u || conflictDef.optional) &&
        !(conflictDef.requiresModifier && ShortcutModifiers(previousBinding) == 0u) &&
        (previousBinding == 0u || [&]() {
            AppSettings probe = state.edited;
            probe.*kShortcutMembers[index] = candidate;
            probe.*kShortcutMembers[conflictIdx] = previousBinding;
            return FindConflictingShortcutIndex(probe, conflictIdx, previousBinding) >= kShortcutDefinitions.size();
        }());

    constexpr int kResolveReplaceClear = 101;
    constexpr int kResolveSwap = 102;
    std::array<TASKDIALOG_BUTTON, 3> buttons{};
    UINT buttonCount = 0u;
    std::wstring replaceCaption = std::wstring(L"替换并清空“") + conflictDef.label + L"”";
    std::wstring swapCaption = previousBinding != 0u
        ? std::wstring(L"与“") + conflictDef.label + L"”互换（变为 " + FormatShortcutBinding(previousBinding) + L"）"
        : std::wstring(L"与“") + conflictDef.label + L"”互换（原项将清空）";
    std::wstring cancelCaption = L"取消本次修改";
    if (swapPossible) {
        buttons[buttonCount++] = TASKDIALOG_BUTTON{kResolveSwap, swapCaption.c_str()};
    }
    if (conflictDef.optional) {
        buttons[buttonCount++] = TASKDIALOG_BUTTON{kResolveReplaceClear, replaceCaption.c_str()};
    }
    buttons[buttonCount++] = TASKDIALOG_BUTTON{IDCANCEL, cancelCaption.c_str()};

    const std::wstring instruction = keyLabel + L" 已被“" + conflictDef.label + L"”使用";
    std::wstring content = L"两个动作在同一操作模式下可能同时生效，无法绑定相同按键。";
    if (!swapPossible && !conflictDef.optional) {
        content += L"当前“" + std::wstring(definition.label) +
            L"”尚未设置其他按键，且“" + conflictDef.label + L"”为必填项，请先为前者设置其他快捷键或取消本次修改。";
    }

    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = state.hwnd;
    config.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"快捷键冲突";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = content.c_str();
    config.pButtons = buttons.data();
    config.cButtons = buttonCount;
    config.nDefaultButton = IDCANCEL;

    int pressed = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr))) {
        pressed = IDCANCEL;
    }

    ClearShortcutConflictHighlight(state);
    if (pressed == kResolveSwap && swapPossible) {
        state.edited.*kShortcutMembers[index] = candidate;
        state.edited.*kShortcutMembers[conflictIdx] = previousBinding;
        SyncSingleShortcutControl(state, index);
        SyncSingleShortcutControl(state, conflictIdx);
        SetShortcutStatusMessage(state,
            std::wstring(L"已互换“") + definition.label + L"”与“" + conflictDef.label + L"”的快捷键。");
        RefreshSettingsHelpText(state);
        return true;
    }
    if (pressed == kResolveReplaceClear && conflictDef.optional) {
        state.edited.*kShortcutMembers[index] = candidate;
        state.edited.*kShortcutMembers[conflictIdx] = 0u;
        SyncSingleShortcutControl(state, index);
        SyncSingleShortcutControl(state, conflictIdx);
        SetShortcutStatusMessage(state,
            std::wstring(L"已将“") + definition.label + L"”设为 " + keyLabel +
            L"，并清空“" + conflictDef.label + L"”。");
        RefreshSettingsHelpText(state);
        return true;
    }

    SyncSingleShortcutControl(state, index);
    SetShortcutStatusMessage(state, L"已保留原有快捷键。");
    return false;
}

bool ValidateShortcutControls(SettingsWindowState& state) {
    const ShortcutSetValidation validation = ValidateShortcutSet(state.edited);
    if (validation.valid) return true;
    const std::size_t index = validation.firstIndex;
    if (index >= kShortcutLabels.size()) return false;

    std::wstring message;
    const wchar_t* title = L"快捷键";
    switch (validation.issue) {
    case ShortcutValidationIssue::Empty:
        message = std::wstring(L"“") + kShortcutLabels[index] + L"”快捷键不能为空。";
        break;
    case ShortcutValidationIssue::InvalidEncoding:
        message = std::wstring(L"“") + kShortcutLabels[index] + L"”快捷键组合无效。";
        title = L"快捷键格式";
        break;
    case ShortcutValidationIssue::Reserved:
        message = std::wstring(L"“") + kShortcutLabels[index] +
            L"”使用了保留按键。Esc、Enter、Tab、Alt+F4 由系统或模式保留。";
        title = L"快捷键冲突";
        break;
    case ShortcutValidationIssue::ModifierRequired:
        message = std::wstring(L"“") + kShortcutLabels[index] + L"”需要带 Ctrl、Alt 或 Shift 的组合。";
        break;
    case ShortcutValidationIssue::Duplicate:
        if (validation.conflictingIndex < kShortcutLabels.size()) {
            state.conflictHighlightFirst = validation.firstIndex;
            state.conflictHighlightSecond = validation.conflictingIndex;
            message = std::wstring(L"“") + kShortcutLabels[validation.firstIndex] + L"”与“" +
                kShortcutLabels[validation.conflictingIndex] + L"”在同一模式下使用了相同快捷键，请修改其中一个。";
        }
        title = L"快捷键冲突";
        break;
    case ShortcutValidationIssue::None:
        break;
    }
    if (message.empty()) message = L"快捷键设置无效，请检查后重试。";
    ShowCenteredMessageBox(state.hwnd, message.c_str(), title, MB_OK | MB_ICONWARNING);
    if (state.shortcutControls[index]) SetFocus(state.shortcutControls[index]);
    return false;
}


bool RunIsolatedThumbnailSelfCheck(std::atomic_bool& cancel, bool& timedOut) {
    timedOut = false;
    const std::wstring executable = ExecutablePath();
    if (executable.empty()) return false;
    fasticc::ipc::BoundedProcessLaunchOptions launchOptions{};
    launchOptions.applicationPath = executable.c_str();
    launchOptions.commandLine = L"\"" + executable + L"\" --qiewer-thumbnail-self-check";
    launchOptions.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    launchOptions.enableEcoQos = true;
    // Allow at most one nested QiewerAiPreviewHost.exe for the AI PDF self-check
    // case while KILL_ON_JOB_CLOSE tears down the entire tree on cancel/parent exit.
    launchOptions.jobLimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    launchOptions.activeProcessLimit = 2u;
    launchOptions.processMemoryLimitBytes = fasticc::ipc::kThumbnailSelfCheckMemoryLimitBytes;
    launchOptions.requireJobObject = true;

    fasticc::ipc::BoundedProcessHandles launched{};
    DWORD launchError = ERROR_SUCCESS;
    if (!fasticc::ipc::LaunchBoundedChildProcess(launchOptions, launched, &launchError)) {
        AppendDiagnosticLog(L"THUMBNAIL_SELF_CHECK",
            L"LaunchBoundedChildProcess failed error=" + std::to_wstring(launchError));
        return false;
    }
    CloseHandle(launched.thread);
    const ULONGLONG started = GetTickCount64();
    bool completed = false;
    while (!cancel.load(std::memory_order_acquire)) {
        const DWORD wait = WaitForSingleObject(launched.process, 50u);
        if (wait == WAIT_OBJECT_0) {
            completed = true;
            break;
        }
        if (wait == WAIT_FAILED) {
            AppendDiagnosticLog(L"THUMBNAIL_SELF_CHECK",
                L"WaitForSingleObject failed error=" + std::to_wstring(GetLastError()));
            break;
        }
        if (GetTickCount64() - started >= kThumbnailSelfCheckTimeoutMs) {
            timedOut = true;
            AppendDiagnosticLog(L"THUMBNAIL_SELF_CHECK", L"timed out after 5000 ms");
            break;
        }
    }
    if (!completed) {
        // Cancellation is initiated from a background thread. Terminating the
        // job object tears down both the self-check process and any nested AI
        // preview host without stalling Settings close.
        if (launched.job) {
            TerminateJobObject(launched.job, timedOut ? ERROR_TIMEOUT : ERROR_CANCELLED);
        } else {
            TerminateProcess(launched.process, timedOut ? ERROR_TIMEOUT : ERROR_CANCELLED);
        }
    }
    DWORD exitCode = ERROR_GEN_FAILURE;
    if (completed && !GetExitCodeProcess(launched.process, &exitCode)) {
        AppendDiagnosticLog(L"THUMBNAIL_SELF_CHECK",
            L"GetExitCodeProcess failed error=" + std::to_wstring(GetLastError()));
        completed = false;
    }
    if (launched.job) CloseHandle(launched.job);
    CloseHandle(launched.process);
    return completed && exitCode == 0u;
}

int ScaleForSettings(const SettingsWindowState& state, int value) {
    return MulDiv(value, static_cast<int>(state.dpi == 0 ? 96u : state.dpi), 96);
}

void ApplySettingsTooltipStyle(SettingsWindowState& state) {
    if (!state.tooltipWindow) return;
    if (state.font) SendMessageW(state.tooltipWindow, WM_SETFONT,
        reinterpret_cast<WPARAM>(state.font), TRUE);
    SendMessageW(state.tooltipWindow, TTM_SETMAXTIPWIDTH, 0,
        ScaleForSettings(state, fasticc::UiTooltipStyle::settingsMaximumWidth));
    RECT margins{ScaleForSettings(state, fasticc::UiTooltipStyle::horizontalMargin),
        ScaleForSettings(state, fasticc::UiTooltipStyle::verticalMargin),
        ScaleForSettings(state, fasticc::UiTooltipStyle::horizontalMargin),
        ScaleForSettings(state, fasticc::UiTooltipStyle::verticalMargin)};
    SendMessageW(state.tooltipWindow, TTM_SETMARGIN, 0, reinterpret_cast<LPARAM>(&margins));
}

bool IsSettingsNumericFieldId(UINT id) noexcept {
    return id == kIdJpegQuality || id == kIdQuickJpegQuality ||
        id == kIdQuickPngQuality || id == kIdToolbarAutoHideSeconds;
}

void ApplySettingsNumericMargins(const SettingsWindowState& state, HWND control) {
    if (!control || !IsSettingsNumericFieldId(static_cast<UINT>(GetDlgCtrlID(control)))) return;
    const int margin = std::max(1, ScaleForSettings(state, 6));
    SendMessageW(control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
}

HFONT SettingsControlFont(const SettingsWindowState& state, HWND control) noexcept {
    return IsSettingsNumericFieldId(static_cast<UINT>(GetDlgCtrlID(control))) && state.numericFont
        ? state.numericFont : state.font;
}

void RecreateSettingsFont(SettingsWindowState& state) {
    // Replace the settings font family as one transaction. A partial DPI
    // allocation must not leave tabs, headings and native controls on mixed
    // generations or release a font still selected by an HWND.
    HFONT nextFont = CreateFontW(
        -ScaleForSettings(state, fasticc::UiTypography::compact), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT nextEmphasis = CreateFontW(
        -ScaleForSettings(state, fasticc::UiTypography::section), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT nextTab = CreateFontW(
        -ScaleForSettings(state, fasticc::UiTypography::compact), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT nextNumeric = CreateFontW(
        -ScaleForSettings(state, fasticc::UiTypography::numeric), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    if (!nextFont || !nextEmphasis || !nextTab || !nextNumeric) {
        for (HFONT replacement : {nextFont, nextEmphasis, nextTab, nextNumeric}) {
            if (replacement) DeleteObject(replacement);
        }
        return;
    }

    const auto previous = std::array<HFONT, 4>{state.font, state.emphasisFont, state.tabFont, state.numericFont};
    state.font = nextFont;
    state.emphasisFont = nextEmphasis;
    state.tabFont = nextTab;
    state.numericFont = nextNumeric;
    // Headings, navigation and body all use Regular; hierarchy comes from
    // font role, placement and spacing rather than synthetic weight.
    for (const ControlPlacement& placement : state.controls) {
        if (placement.hwnd) {
            SendMessageW(placement.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(SettingsControlFont(state, placement.hwnd)), TRUE);
            ApplySettingsNumericMargins(state, placement.hwnd);
        }
    }
    ApplySettingsTooltipStyle(state);
    for (HFONT oldFont : previous) if (oldFont) DeleteObject(oldFont);
}


bool IsHelpSectionHeading(const std::wstring& line) {
    return std::any_of(kHelpSectionHeadings.begin(), kHelpSectionHeadings.end(), [&](const wchar_t* heading) {
        return heading && (line == heading ||
            (wcscmp(heading, L"压缩") == 0 && line == L"压缩与导出"));
    });
}

std::wstring HelpTextBuffer(const SettingsWindowState& state) {
    if (!state.helpText || !IsWindow(state.helpText)) return {};
    GETTEXTLENGTHEX lengthEx{};
    lengthEx.flags = GTL_PRECISE | GTL_NUMCHARS;
    lengthEx.codepage = 1200;
    LONG textLength = static_cast<LONG>(SendMessageW(state.helpText, EM_GETTEXTLENGTHEX,
        reinterpret_cast<WPARAM>(&lengthEx), 0));
    if (textLength <= 0) textLength = GetWindowTextLengthW(state.helpText);
    std::wstring text(static_cast<std::size_t>(std::max<LONG>(0, textLength)) + 1u, L'\0');
    GETTEXTEX gt{};
    gt.cb = static_cast<DWORD>((textLength + 1) * sizeof(wchar_t));
    gt.flags = GT_RAWTEXT;
    gt.codepage = 1200;
    const LRESULT copied = SendMessageW(state.helpText, EM_GETTEXTEX,
        reinterpret_cast<WPARAM>(&gt), reinterpret_cast<LPARAM>(text.data()));
    if (copied > 0) {
        text.resize(static_cast<std::size_t>(copied));
    } else {
        GetWindowTextW(state.helpText, text.data(), textLength + 1);
        text.resize(static_cast<std::size_t>(std::max<LONG>(0, textLength)));
        text.erase(std::remove(text.begin(), text.end(), L'\r'), text.end());
    }
    return text;
}

void ApplyHelpTextFormatting(SettingsWindowState& state) {
    if (!state.helpText || !IsWindow(state.helpText)) return;
    // The fallback EDIT does not support RichEdit selection/format messages.
    wchar_t className[32]{};
    GetClassNameW(state.helpText, className, static_cast<int>(std::size(className)));
    if (_wcsicmp(className, L"EDIT") == 0) return;
    CHARRANGE previousSelection{};
    POINT previousScroll{};
    SendMessageW(state.helpText, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&previousSelection));
    SendMessageW(state.helpText, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&previousScroll));
    SendMessageW(state.helpText, WM_SETREDRAW, FALSE, 0);
    SendMessageW(state.helpText, EM_SETBKGNDCOLOR, 0, SettingsColor(UiPalette::kSurfaceCard));
    SendMessageW(state.helpText, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
        MAKELPARAM(ScaleForSettings(state, 18), ScaleForSettings(state, 20)));

    auto applyRange = [&](LONG begin, LONG end, int logicalDip, COLORREF color,
                          LONG spaceBefore, LONG spaceAfter, LONG indent, LONG offset,
                          LONG lineSpacing) {
        if (begin < 0 || end <= begin) return;
        CHARRANGE range{begin, end};
        SendMessageW(state.helpText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        CHARFORMAT2W format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_FACE | CFM_SIZE | CFM_BOLD | CFM_COLOR;
        format.dwEffects = 0;
        format.yHeight = logicalDip * 15;
        format.crTextColor = color;
        wcsncpy_s(format.szFaceName, std::size(format.szFaceName), fasticc::UiTypography::family, _TRUNCATE);
        SendMessageW(state.helpText, EM_SETCHARFORMAT, SCF_SELECTION,
            reinterpret_cast<LPARAM>(&format));

        PARAFORMAT2 para{};
        para.cbSize = sizeof(para);
        para.dwMask = PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_STARTINDENT | PFM_OFFSET |
            PFM_LINESPACING;
        para.dySpaceBefore = spaceBefore;
        para.dySpaceAfter = spaceAfter;
        para.dxStartIndent = indent;
        para.dxOffset = offset;
        para.bLineSpacingRule = 4; // exact spacing in twips
        para.dyLineSpacing = lineSpacing;
        SendMessageW(state.helpText, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&para));
    };

    // Obtain RichEdit's exact internal text buffer matching cpMin/cpMax character indexing 1:1.
    std::wstring richText = HelpTextBuffer(state);
    const LONG textLength = static_cast<LONG>(richText.size());
    applyRange(0, textLength, fasticc::UiTypography::compact, SettingsColor(UiPalette::kTextSecondary), 0, 40, 0, 0, 260);

    std::wstring source = BuildSettingsHelpText(state.edited);
    std::size_t sourceBegin = 0u;
    std::size_t searchFrom = 0u;
    while (sourceBegin <= source.size()) {
        const std::size_t newline = source.find(L'\n', sourceBegin);
        const std::size_t sourceEnd = newline == std::wstring::npos ? source.size() : newline;
        std::wstring line = source.substr(sourceBegin, sourceEnd - sourceBegin);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (!line.empty()) {
            const std::size_t position = richText.find(line, searchFrom);
            if (position != std::wstring::npos) {
                const LONG begin = static_cast<LONG>(position);
                const LONG end = static_cast<LONG>(position + line.size());
                if (IsHelpSectionHeading(line)) {
                    applyRange(begin, end, fasticc::UiTypography::title, SettingsColor(UiPalette::kBrandLightText), 320, 100, 0, 0, 360);
                } else if (line.rfind(L"• ", 0u) == 0u) {
                    applyRange(begin, end, fasticc::UiTypography::compact, SettingsColor(UiPalette::kTextPrimary), 20, 50, 0, 0, 260);
                } else {
                    applyRange(begin, end, fasticc::UiTypography::section, SettingsColor(UiPalette::kTextPrimary), 180, 40, 0, 0, 300);
                }
                searchFrom = position + line.size();
            }
        }
        if (newline == std::wstring::npos) break;
        sourceBegin = newline + 1u;
    }

    SendMessageW(state.helpText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&previousSelection));
    SendMessageW(state.helpText, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&previousScroll));
    SendMessageW(state.helpText, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(state.helpText, nullptr, TRUE);
}

void CacheHelpSectionOffsets(SettingsWindowState& state) {
    state.helpSectionOffsets.fill(-1);
    state.helpSectionOffsetsReady = false;
    const std::wstring text = HelpTextBuffer(state);
    std::size_t searchFrom = 0u;
    for (std::size_t index = 0; index < kHelpSectionHeadings.size(); ++index) {
        const wchar_t* heading = kHelpSectionHeadings[index];
        if (!heading) continue;
        const std::size_t position = text.find(heading, searchFrom);
        if (position == std::wstring::npos) continue;
        state.helpSectionOffsets[index] = static_cast<LONG>(position);
        searchFrom = position + wcslen(heading);
    }
    state.helpSectionOffsetsReady = true;
}

int SettingsNavigationWidthLogical(int clientWidth) {
    return clientWidth < 900 ? std::clamp(clientWidth / 4, 108, 164) : 164;
}

int SettingsContentClipLeftPx(const SettingsWindowState& state) {
    return ScaleForSettings(state, state.navigationWidthLogical + 6);
}

RECT SettingsContentViewport(const SettingsWindowState& state, const RECT& client) {
    const int top = ScaleForSettings(state, 12);
    const int footerTop = std::max(
        top + ScaleForSettings(state, 80),
        static_cast<int>(client.bottom) - ScaleForSettings(state, 58));
    RECT viewport{
        SettingsContentClipLeftPx(state),
        top,
        std::max(SettingsContentClipLeftPx(state), static_cast<int>(client.right)),
        std::max(top, footerTop)};
    return viewport;
}

bool IsSettingsComboFieldId(UINT id) noexcept {
    return id == kIdEditDefaultSaveFormat || id == kIdWheelBehavior || id == kIdOcrEngine;
}

bool IsSettingsOwnerDrawButton(HWND control) {
    if (!control) return false;
    wchar_t className[32]{};
    GetClassNameW(control, className, static_cast<int>(std::size(className)));
    if (_wcsicmp(className, L"Button") != 0) return false;
    return (static_cast<DWORD>(GetWindowLongPtrW(control, GWL_STYLE)) & BS_TYPEMASK) == BS_OWNERDRAW;
}

void RefreshSettingsHoverFromCursor(SettingsWindowState& state) {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    HWND hit = WindowFromPoint(cursor);
    HWND hovered = nullptr;
    for (const ControlPlacement& placement : state.controls) {
        if (placement.hwnd == hit &&
            (IsSettingsOwnerDrawButton(placement.hwnd) ||
             IsSettingsComboFieldId(static_cast<UINT>(GetDlgCtrlID(placement.hwnd)))) &&
            IsWindowVisible(placement.hwnd) && IsWindowEnabled(placement.hwnd)) {
            hovered = placement.hwnd;
            break;
        }
    }
    if (hovered == state.hoveredControl) return;
    const HWND previous = state.hoveredControl;
    state.hoveredControl = hovered;
    if (IsWindow(previous)) InvalidateRect(previous, nullptr, FALSE);
    if (IsWindow(hovered)) InvalidateRect(hovered, nullptr, FALSE);
}

LRESULT CALLBACK SettingsOwnerDrawSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR subclassId,
    DWORD_PTR refData) {
    auto* state = reinterpret_cast<SettingsWindowState*>(refData);
    switch (message) {
    case WM_MOUSEMOVE:
        if (state && IsWindowEnabled(hwnd) && state->hoveredControl != hwnd) {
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
        // The owner-draw switch paints the complete item rectangle in
        // WM_DRAWITEM; suppress the native square erase behind its rounded track.
        if (state && IsSettingsSwitch(*state, hwnd)) return 1;
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        if (state && IsSettingsSwitch(*state, hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_ENABLE:
    case WM_SHOWWINDOW:
        if (state && !wParam && state->hoveredControl == hwnd) {
            state->hoveredControl = nullptr;
        }
        if (state) InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_NCDESTROY:
        if (state && state->hoveredControl == hwnd) state->hoveredControl = nullptr;
        RemoveWindowSubclass(hwnd, SettingsOwnerDrawSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

bool IsSettingsFieldEdit(HWND control) {
    return control && IsSettingsNumericFieldId(static_cast<UINT>(GetDlgCtrlID(control)));
}

bool IsSettingsEditorPathDisplayId(UINT id) {
    return id == kIdStaticEditorPath || id == kIdRawEditorPath ||
        id == kIdPsdEditorPath || id == kIdAiEditorPath;
}

bool IsSettingsShortcutFieldId(UINT id) {
    return id >= kIdShortcutBase && id < kIdShortcutBase + static_cast<UINT>(kShortcutDefinitions.size());
}

bool IsSettingsFieldBorderId(UINT id) {
    if (IsSettingsShortcutFieldId(id)) return true;
    switch (id) {
    case kIdJpegQuality:
    case kIdQuickJpegQuality:
    case kIdQuickPngQuality:
    case kIdToolbarAutoHideSeconds:
    case kIdOcrEngine:
    case kIdOcrSecretId:
    case kIdOcrSecretKey:
        return true;
    default:
        return IsSettingsEditorPathDisplayId(id);
    }
}

bool IsSettingsFramedControlId(UINT id) {
    return IsSettingsFieldBorderId(id) || id == kIdSettingsSearch || IsSettingsComboFieldId(id);
}

void PaintSettingsFieldFrame(const SettingsWindowState& state, HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    RECT windowRect{};
    if (!GetWindowRect(hwnd, &windowRect)) return;
    const int width = std::max<LONG>(1, windowRect.right - windowRect.left);
    const int height = std::max<LONG>(1, windowRect.bottom - windowRect.top);
    HDC dc = GetWindowDC(hwnd);
    if (!dc) return;

    const UINT id = static_cast<UINT>(GetDlgCtrlID(hwnd));
    bool conflictHighlight = false;
    if (IsSettingsShortcutFieldId(id)) {
        const std::size_t idx = static_cast<std::size_t>(id - kIdShortcutBase);
        conflictHighlight = (idx == state.conflictHighlightFirst || idx == state.conflictHighlightSecond);
    }
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const bool focused = GetFocus() == hwnd;
    const COLORREF borderColor = !enabled
        ? SettingsColor(UiPalette::kDivider)
        : (conflictHighlight ? SettingsColor(UiPalette::kFeedbackError)
            : (focused ? SettingsColor(UiPalette::kToolAccent) : SettingsColor(UiPalette::kControlBorder)));
    const int borderWidth = std::max(1, ScaleForSettings(state, (focused || conflictHighlight) ? 2 : 1));
    HPEN border = CreatePen(PS_SOLID, borderWidth, borderColor);
    if (border) {
        HGDIOBJ oldPen = SelectObject(dc, border);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        const int inset = std::max(0, borderWidth / 2);
        // GDI RoundRect takes the corner ellipse diameter, not a radius.
        // The previous 5-DIP value produced almost square 2.5-DIP corners.
        const int cornerDiameter = std::max(2, ScaleForSettings(state, 10));
        RoundRect(dc, inset, inset, std::max(inset + 1, width - inset),
            std::max(inset + 1, height - inset), cornerDiameter, cornerDiameter);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(border);
    }
    ReleaseDC(hwnd, dc);
}

void PaintSettingsComboField(SettingsWindowState& state, HWND hwnd, HDC dc) {
    if (!dc) return;
    RECT client{};
    if (!GetClientRect(hwnd, &client) || client.right <= client.left || client.bottom <= client.top) return;

    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const bool focused = enabled && (GetFocus() == hwnd || SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0);
    const bool hovered = enabled && state.hoveredControl == hwnd;
    const COLORREF card = SettingsColor(UiPalette::kSurfaceCard);
    const COLORREF fill = enabled ? card : SettingsColor(UiPalette::kQuietControlFill);
    const COLORREF border = !enabled ? SettingsColor(UiPalette::kDivider)
        : focused ? SettingsColor(UiPalette::kToolAccent)
        : hovered ? SettingsColor(UiPalette::kToolSelectedBorder) : SettingsColor(UiPalette::kControlBorder);
    state.controlSurfaceCache.Paint(dc, client, static_cast<float>(ScaleForSettings(state, 5)),
        card, true, fill, true, border, static_cast<float>(std::max(1, ScaleForSettings(state, 1))));

    const int iconSize = std::max(1, ScaleForSettings(state, 14));
    const int iconX = client.right - ScaleForSettings(state, 7) - iconSize;
    const int iconY = (client.bottom - iconSize) / 2;
    const RECT iconRect{iconX, iconY, iconX + iconSize, iconY + iconSize};
    qiewer::lucide::Draw(dc, iconRect, qiewer::lucide::Icon::ChevronDown,
        enabled ? SettingsColor(UiPalette::kNeutralIcon) : SettingsColor(UiPalette::kTextDisabled));

    const LRESULT selected = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
    if (selected == CB_ERR) return;
    const LRESULT length = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(selected), 0);
    if (length <= 0) return;
    std::wstring text(static_cast<std::size_t>(length) + 1u, L'\0');
    if (SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(selected),
            reinterpret_cast<LPARAM>(text.data())) == CB_ERR) return;
    text.resize(static_cast<std::size_t>(length));
    RECT textRect = client;
    textRect.left += ScaleForSettings(state, 10);
    textRect.right = std::max<LONG>(textRect.left, iconX - ScaleForSettings(state, 6));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, enabled ? SettingsColor(UiPalette::kTextPrimary) : SettingsColor(UiPalette::kTextDisabled));
    HGDIOBJ oldFont = state.font ? SelectObject(dc, state.font) : nullptr;
    DrawTextW(dc, text.c_str(), -1, &textRect,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (oldFont) SelectObject(dc, oldFont);
}

LRESULT CALLBACK SettingsFieldBorderSubclassProc(
    HWND hwnd,
    UINT message,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR subclassId,
    DWORD_PTR refData) {
    auto* state = reinterpret_cast<SettingsWindowState*>(refData);
    const bool comboField = state && IsSettingsComboFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)));
    switch (message) {
    case WM_NCCALCSIZE: {
        // The combo is painted as a complete rounded surface. Keep native
        // nonclient bevels from showing through its corners.
        if (comboField) return 0;
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            // The common hotkey control reserves a native 2px nonclient bevel.
            // The rounded field is painted over the whole window, so that
            // bevel is never erased and can reveal stale parent pixels after
            // a tab switch. Keep the client equal to the window instead.
            return 0;
        }
        break;
    }
    case WM_ERASEBKGND: {
        if (comboField) return 1;
        // Keep the native HOTKEY class state/input behavior, but avoid its
        // square client bevel. The client is fully painted in WM_PAINT below.
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            return 1;
        }
        break;
    }
    case WM_PRINTCLIENT: {
        if (comboField) {
            PaintSettingsComboField(*state, hwnd, reinterpret_cast<HDC>(wParam));
            return 0;
        }
        break;
    }
    case WM_PAINT: {
        if (comboField) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd, &paint);
            if (dc) PaintSettingsComboField(*state, hwnd, dc);
            EndPaint(hwnd, &paint);
            return 0;
        }
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd, &paint);
            if (dc) {
                RECT client{};
                GetClientRect(hwnd, &client);
                HBRUSH background = state->cardBackground
                    ? state->cardBackground
                    : static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
                FillRect(dc, &client, background);

                const WORD hotkey = LOWORD(SendMessageW(hwnd, HKM_GETHOTKEY, 0, 0));
                const std::wstring label = FormatShortcutBinding(
                    BindingFromHotkeyControlWord(hotkey));
                RECT textRect = client;
                const int horizontalInset = ScaleForSettings(*state, 10);
                textRect.left += horizontalInset;
                textRect.right = std::max<LONG>(textRect.left, textRect.right - horizontalInset);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, IsWindowEnabled(hwnd)
                    ? SettingsColor(UiPalette::kTextPrimary)
                    : SettingsColor(UiPalette::kTextDisabled));
                HGDIOBJ oldFont = state->font ? SelectObject(dc, state->font) : nullptr;
                DrawTextW(dc, label.c_str(), static_cast<int>(label.size()), &textRect,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (oldFont) SelectObject(dc, oldFont);
            }
            EndPaint(hwnd, &paint);
            PaintSettingsFieldFrame(*state, hwnd);
            return 0;
        }
        if (state && IsSettingsEditorPathDisplayId(
                static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd, &paint);
            RECT client{};
            GetClientRect(hwnd, &client);
            HBRUSH background = state->cardBackground
                ? state->cardBackground : state->background;
            if (background) FillRect(dc, &client, background);

            const int textLength = std::max(0, GetWindowTextLengthW(hwnd));
            std::wstring text(static_cast<std::size_t>(textLength) + 1u, L'\0');
            if (textLength > 0) GetWindowTextW(hwnd, text.data(), textLength + 1);
            text.resize(static_cast<std::size_t>(textLength));
            const int horizontalInset = ScaleForSettings(*state, 8);
            RECT textRect{horizontalInset, 0,
                std::max<LONG>(horizontalInset, client.right - horizontalInset), client.bottom};
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, IsWindowEnabled(hwnd) ? SettingsColor(UiPalette::kTextPrimary) : SettingsColor(UiPalette::kTextDisabled));
            HGDIOBJ oldFont = state->font ? SelectObject(dc, state->font) : nullptr;
            DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &textRect,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (oldFont) SelectObject(dc, oldFont);
            EndPaint(hwnd, &paint);
            PaintSettingsFieldFrame(*state, hwnd);
            return 0;
        }
        // Keep native control content first, then draw the shared field frame
        // last so client painting cannot erase its lower or right edges.
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        if (state && IsSettingsFramedControlId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            PaintSettingsFieldFrame(*state, hwnd);
        }
        return result;
    }
    case WM_NCPAINT: {
        if (comboField) return 0;
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            // Do not let the common-control class repaint its square native
            // frame over the shared rounded field border.
            PaintSettingsFieldFrame(*state, hwnd);
            return 0;
        }
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        if (state && IsSettingsFramedControlId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            PaintSettingsFieldFrame(*state, hwnd);
        }
        return result;
    }
    case WM_MOUSEMOVE: {
        if (comboField && IsWindowEnabled(hwnd)) {
            if (state->hoveredControl != hwnd) {
                const HWND previous = state->hoveredControl;
                state->hoveredControl = hwnd;
                if (IsWindow(previous)) InvalidateRect(previous, nullptr, FALSE);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            // Layout can discover the hovered control before its first move.
            TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tracking);
        }
        break;
    }
    case WM_MOUSELEAVE: {
        if (comboField && state->hoveredControl == hwnd) {
            state->hoveredControl = nullptr;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case CB_SETCURSEL:
    case CB_SHOWDROPDOWN: {
        if (comboField) {
            const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
            InvalidateRect(hwnd, nullptr, FALSE);
            return result;
        }
        break;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return result;
    }
    case WM_ENABLE: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        return result;
    }
    case WM_MOUSEWHEEL: {
        if (state && IsSettingsFieldBorderId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            wchar_t cls[32]{};
            GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
            if (_wcsicmp(cls, L"ComboBox") == 0 && SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) == 0) {
                return SendMessageW(state->hwnd, WM_MOUSEWHEEL, wParam, lParam);
            }
            if (_wcsicmp(cls, L"msctls_hotkey32") == 0) {
                return SendMessageW(state->hwnd, WM_MOUSEWHEEL, wParam, lParam);
            }
        }
        break;
    }
    case WM_GETDLGCODE: {
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS;
        }
        break;
    }
    case HKM_SETHOTKEY: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        if (state && !state->suppressShortcutChangeHandling &&
            IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            const std::size_t idx = static_cast<std::size_t>(GetDlgCtrlID(hwnd) - kIdShortcutBase);
            if (idx < kShortcutMembers.size()) {
                state->edited.*kShortcutMembers[idx] = BindingFromHotkeyControlWord(static_cast<WORD>(wParam));
            }
        }
        return result;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            const std::size_t idx = static_cast<std::size_t>(GetDlgCtrlID(hwnd) - kIdShortcutBase);
            const std::uint8_t vk = static_cast<std::uint8_t>(wParam & 0xffu);
            if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
                vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
                vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
                vk == VK_LWIN || vk == VK_RWIN || vk == VK_CAPITAL ||
                vk == VK_NUMLOCK || vk == VK_SCROLL) {
                break;
            }
            std::uint8_t mods = 0u;
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= kShortcutModifierCtrl;
            if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= kShortcutModifierShift;
            if ((GetKeyState(VK_MENU) & 0x8000) != 0) mods |= kShortcutModifierAlt;
            if (vk == VK_F4 && mods == kShortcutModifierAlt) {
                return SendMessageW(state->hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
            }
            if (vk == VK_ESCAPE && mods == 0u) {
                SyncSingleShortcutControl(*state, idx);
                SetShortcutStatusMessage(*state, L"已取消快捷键录入。");
                if (state->tabs[kSettingsShortcutTab]) SetFocus(state->tabs[kSettingsShortcutTab]);
                return 0;
            }
            if (vk == VK_BACK && mods == 0u) {
                HandleShortcutControlInput(*state, idx, 0u);
                return 0;
            }
            const std::uint16_t candidate = MakeShortcutBinding(vk, mods);
            HandleShortcutControlInput(*state, idx, candidate);
            return 0;
        }
        break;
    }
    case WM_CHAR:
    case WM_SYSCHAR: {
        if (state && IsSettingsShortcutFieldId(static_cast<UINT>(GetDlgCtrlID(hwnd)))) {
            return 0;
        }
        break;
    }
    case WM_NCDESTROY:
        if (comboField && state->hoveredControl == hwnd) state->hoveredControl = nullptr;
        RemoveWindowSubclass(hwnd, SettingsFieldBorderSubclassProc, subclassId);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void SetSettingsChildClip(HWND control, int x, int y, int width, int height,
    const RECT& viewport, bool visible, bool redraw,
    std::unordered_map<HWND, CachedChildClip>* clipCache = nullptr) {
    if (!control) return;
    CachedChildClip* cached = clipCache ? &(*clipCache)[control] : nullptr;
    if (!visible) {
        if (!cached || cached->active) {
            SetWindowRgn(control, nullptr, FALSE);
            if (cached) *cached = CachedChildClip{};
        }
        return;
    }
    const int left = std::max<int>(0, viewport.left - x);
    const int top = std::max<int>(0, viewport.top - y);
    const int right = std::min<int>(width, viewport.right - x);
    const int bottom = std::min<int>(height, viewport.bottom - y);
    if (right <= left || bottom <= top) {
        if (!cached || cached->active) {
            SetWindowRgn(control, nullptr, FALSE);
            if (cached) *cached = CachedChildClip{};
        }
        return;
    }
    if (left == 0 && top == 0 && right == width && bottom == height) {
        if (!cached || cached->active) {
            SetWindowRgn(control, nullptr, redraw ? TRUE : FALSE);
            if (cached) *cached = CachedChildClip{};
        }
        return;
    }
    if (cached && cached->active &&
        cached->left == left && cached->top == top &&
        cached->right == right && cached->bottom == bottom &&
        cached->width == width && cached->height == height) {
        return;
    }
    HRGN region = CreateRectRgn(left, top, right, bottom);
    if (!region) return;
    if (!SetWindowRgn(control, region, redraw ? TRUE : FALSE)) {
        DeleteObject(region);
    } else if (cached) {
        *cached = CachedChildClip{true, left, top, right, bottom, width, height};
    }
}

void RaiseSettingsFixedShell(SettingsWindowState& state, bool redraw) {
    const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
        (redraw ? 0u : SWP_NOREDRAW);
    const auto raise = [flags](HWND control) {
        if (control) SetWindowPos(control, HWND_TOP, 0, 0, 0, 0, flags);
    };
    // Backdrops sit above the scrollable child HWNDs. Navigation and footer
    // actions are raised afterwards so they remain interactive over the shell.
    raise(state.headerBackdrop);
    raise(state.contentHeaderBackdrop);
    raise(state.footerBackdrop);
    raise(state.tabSeparator);
    for (HWND tab : state.tabs) raise(tab);
    raise(state.searchEdit);
    raise(state.searchCount);
    raise(state.searchClear);
    raise(state.searchResults);
    raise(state.cancelButton);
    raise(state.saveButton);
}

void PaintSettingsVerticalScrollbar(SettingsWindowState& state, HDC dc) {
    if (!dc || !state.verticalScrollVisible || state.verticalScrollMaximum <= 0) return;

    // Ask USER32 for the geometry it is actually using.  In particular, do
    // not reconstruct the thumb from nMax/nPage: themed scrollbars can reserve
    // different arrow and border sizes, and the native drag hit testing uses
    // this same rectangle.
    SCROLLBARINFO scrollbar{};
    scrollbar.cbSize = sizeof(scrollbar);
    if (!GetScrollBarInfo(state.hwnd, OBJID_VSCROLL, &scrollbar)) return;
    if ((scrollbar.rgstate[0] & STATE_SYSTEM_INVISIBLE) != 0) return;

    RECT window{};
    if (!GetWindowRect(state.hwnd, &window)) return;

    RECT scrollBar = scrollbar.rcScrollBar;
    OffsetRect(&scrollBar, -window.left, -window.top);
    if (scrollBar.right <= scrollBar.left || scrollBar.bottom <= scrollBar.top) return;

    // dxyLineButton is the actual native arrow extent.  Keep it untouched so
    // DefWindowProc's arrows remain visible and interactive, then paint only
    // the trough and the exact native thumb coordinates.
    const int scrollHeight = scrollBar.bottom - scrollBar.top;
    const int lineButton = std::clamp(
        std::max(0, scrollbar.dxyLineButton), 0, std::max(0, (scrollHeight - 1) / 2));
    const int border = std::max(1, ScaleForSettings(state, 1));
    RECT track = scrollBar;
    track.left += border;
    track.right -= border;
    track.top += lineButton;
    track.bottom -= lineButton;
    if (track.right <= track.left || track.bottom <= track.top) return;

    // Unlike rcScrollBar (screen coordinates), xyThumbTop/Bottom are measured
    // from the scrollbar's upper/left edge.  Add the converted scrollbar top
    // so the painted thumb matches USER32's native hit-test rectangle.
    const int nativeThumbTop = scrollBar.top + scrollbar.xyThumbTop;
    const int nativeThumbBottom = scrollBar.top + scrollbar.xyThumbBottom;
    const int thumbTop = std::clamp<int>(nativeThumbTop, track.top, track.bottom);
    const int thumbBottom = std::clamp<int>(nativeThumbBottom, thumbTop, track.bottom);
    if (thumbBottom <= thumbTop) return;
    const RECT thumb{track.left, thumbTop, track.right, thumbBottom};

    const COLORREF thumbColor = state.verticalScrollbarHovered
        ? SettingsColor(UiPalette::kTextSecondary) : SettingsColor(UiPalette::kTextMuted);

    HBRUSH trackBrush = CreateSolidBrush(SettingsColor(UiPalette::kGroupBg));
    HBRUSH thumbBrush = CreateSolidBrush(thumbColor);
    if (!trackBrush || !thumbBrush) {
        if (trackBrush) DeleteObject(trackBrush);
        if (thumbBrush) DeleteObject(thumbBrush);
        return;
    }

    const int saved = SaveDC(dc);
    if (IntersectClipRect(dc, scrollBar.left, scrollBar.top,
            scrollBar.right, scrollBar.bottom) == NULLREGION) {
        if (saved > 0) RestoreDC(dc, saved);
        DeleteObject(trackBrush);
        DeleteObject(thumbBrush);
        return;
    }
    const int radius = std::max(2, ScaleForSettings(state, 5));
    HGDIOBJ oldBrush = SelectObject(dc, trackBrush);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, track.left, track.top, track.right, track.bottom, radius, radius);
    SelectObject(dc, thumbBrush);
    RoundRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom, radius, radius);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    if (saved > 0) RestoreDC(dc, saved);
    DeleteObject(trackBrush);
    DeleteObject(thumbBrush);
}

void RefreshSettingsDynamicTextLayout(SettingsWindowState& state);

void SyncOcrCredentialLayout(SettingsWindowState& state, bool relayout = false) {
    int engine = std::clamp(state.edited.ocrEngine, 0, 1);
    if (state.ocrEngine && IsWindow(state.ocrEngine)) {
        const LRESULT selected = SendMessageW(state.ocrEngine, CB_GETCURSEL, 0, 0);
        if (selected != CB_ERR) engine = std::clamp(static_cast<int>(selected), 0, 1);
    }
    const bool showCloudCredentials = (engine == 1);
    const auto setCollapsed = [&](HWND target, bool collapsed) {
        if (!target) return;
        for (ControlPlacement& placement : state.controls) {
            if (placement.hwnd == target) {
                placement.collapsed = collapsed;
                break;
            }
        }
    };
    setCollapsed(state.ocrSecretIdLabel, !showCloudCredentials);
    setCollapsed(state.ocrSecretId, !showCloudCredentials);
    setCollapsed(state.ocrSecretKeyLabel, !showCloudCredentials);
    setCollapsed(state.ocrSecretKey, !showCloudCredentials);
    if (state.ocrSecretId) EnableWindow(state.ocrSecretId, showCloudCredentials ? TRUE : FALSE);
    if (state.ocrSecretKey) EnableWindow(state.ocrSecretKey, showCloudCredentials ? TRUE : FALSE);

    if (state.ocrLocalHint) {
        for (ControlPlacement& placement : state.controls) {
            if (placement.hwnd == state.ocrLocalHint) {
                placement.y = showCloudCredentials ? 492 : 412;
                break;
            }
        }
    }
    for (SectionCard& card : state.sectionCards) {
        if (card.tab == kSettingsEditingOcrTab && card.title == L"OCR") {
            card.height = showCloudCredentials ? 178 : 98;
            break;
        }
    }
    if (relayout) RefreshSettingsDynamicTextLayout(state);
}

// Layout reflow operates on descriptors, not HWND recreation or persistence state.
void MeasureSettingsLayout(SettingsWindowState& state) {
    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int logicalWidth = MulDiv(std::max<LONG>(1, client.right - client.left),
        96, std::max<UINT>(96u, state.dpi));
    const int logicalHeight = MulDiv(std::max<LONG>(1, client.bottom - client.top),
        96, std::max<UINT>(96u, state.dpi));
    state.navigationWidthLogical = SettingsNavigationWidthLogical(logicalWidth);
    state.narrowLayout = logicalWidth < 900;
    state.measuredControls = state.controls;
    state.measuredCards = state.sectionCards;
    state.layoutDirty = false;
    if (!state.narrowLayout) return;

    const int left = state.navigationWidthLogical + 16;
    const int cardWidth = std::max(110, logicalWidth - left - 16);
    const auto setMeasured = [&](HWND control, int x, int y, int width, int height) {
        for (ControlPlacement& measured : state.measuredControls) {
            if (measured.hwnd != control) continue;
            measured.x = x;
            measured.y = y;
            measured.width = width;
            measured.height = height;
            break;
        }
    };
    const auto isControlCollapsed = [&](HWND control) {
        for (const ControlPlacement& placement : state.controls) {
            if (placement.hwnd == control) return placement.collapsed;
        }
        return false;
    };

    for (int tab = kSettingsGeneralTab; tab <= kSettingsHelpTab; ++tab) {
        int nextCardY = 12;
        for (std::size_t cardIndex = 0; cardIndex < state.sectionCards.size(); ++cardIndex) {
            const SectionCard& originalCard = state.sectionCards[cardIndex];
            if (originalCard.tab != tab) continue;
            SectionCard& card = state.measuredCards[cardIndex];
            card.x = left;
            card.y = nextCardY;
            card.width = cardWidth;
            int cursor = nextCardY + 34;
            const bool helpCard = tab == kSettingsHelpTab;
            const int helpButtonGap = 6;
            const int helpButtonHeight = 28;
            const int helpInnerWidth = std::max(1, cardWidth - 24);
            // Four columns fit comfortably at the normal wide dialog width.
            // At very small clients two columns still keep the topic strip
            // compact without making Chinese labels unreadable; one column is
            // the final fallback when the card itself is tiny.
            const int helpColumns = helpCard
                ? std::clamp((helpInnerWidth + helpButtonGap) / (52 + helpButtonGap), 1, 4)
                : 1;
            const int helpRows = helpCard
                ? (static_cast<int>(kHelpNavCount) + helpColumns - 1) / helpColumns
                : 0;
            const int helpButtonWidth = helpCard
                ? std::max(1, (helpInnerWidth - (helpColumns - 1) * helpButtonGap) / helpColumns)
                : 0;
            const int helpNavTop = cursor;
            const int helpTextTop = helpCard
                ? helpNavTop + helpRows * (helpButtonHeight + helpButtonGap) + 8
                : cursor;
            const int helpTextHeight = helpCard
                ? std::max(190, logicalHeight - helpTextTop - 16 - 58 - 20)
                : 0;
            for (std::size_t i = 0; i < state.controls.size(); ++i) {
                const ControlPlacement& original = state.controls[i];
                if (original.tab != tab || !original.hwnd || original.collapsed ||
                    original.y < originalCard.y ||
                    original.y >= originalCard.y + originalCard.height) continue;
                ControlPlacement& item = state.measuredControls[i];

                if (helpCard) {
                    const auto helpButton = std::find(
                        state.helpNavButtons.begin(), state.helpNavButtons.end(), original.hwnd);
                    if (helpButton != state.helpNavButtons.end()) {
                        const int index = static_cast<int>(std::distance(
                            state.helpNavButtons.begin(), helpButton));
                        const int column = index % helpColumns;
                        const int row = index / helpColumns;
                        item.x = left + 12 + column * (helpButtonWidth + helpButtonGap);
                        item.y = helpNavTop + row * (helpButtonHeight + helpButtonGap);
                        item.width = helpButtonWidth;
                        item.height = helpButtonHeight;
                        continue;
                    }
                    if (original.hwnd == state.helpText) {
                        item.x = left + 12;
                        item.y = helpTextTop;
                        item.width = helpInnerWidth;
                        item.height = helpTextHeight;
                        continue;
                    }
                }

                // Keep shortcut action label + hotkey control on one horizontal row
                // (left description, right hotkey box) even in narrow viewports.
                const auto shortcutLabelIt = std::find(
                    state.shortcutRowLabels.begin(), state.shortcutRowLabels.end(), original.hwnd);
                if (shortcutLabelIt != state.shortcutRowLabels.end()) {
                    const std::size_t sIdx = static_cast<std::size_t>(
                        std::distance(state.shortcutRowLabels.begin(), shortcutLabelIt));
                    const int availableWidth = std::max(86, cardWidth - 24);
                    if (availableWidth >= 200) {
                        const int hotkeyWidth = std::clamp(availableWidth * 42 / 100, 96, 146);
                        const int labelWidth = std::max(64, availableWidth - hotkeyWidth - 8);
                        item.x = left + 12;
                        item.y = cursor;
                        item.width = labelWidth;
                        item.height = 28;
                        setMeasured(state.shortcutControls[sIdx],
                            left + 12 + labelWidth + 8, cursor, hotkeyWidth, 28);
                        cursor += 34;
                        continue;
                    }
                }
                if (std::find(state.shortcutControls.begin(), state.shortcutControls.end(),
                        original.hwnd) != state.shortcutControls.end()) {
                    if (cardWidth - 24 >= 200) continue;
                }

                // Keep quality label + input paired on one horizontal row when space permits.
                const auto qualityIt = std::find_if(state.qualityPairs.begin(), state.qualityPairs.end(),
                    [&](const auto& pair) { return pair.first == original.hwnd; });
                if (qualityIt != state.qualityPairs.end()) {
                    const int availableWidth = std::max(86, cardWidth - 24);
                    if (availableWidth >= 200) {
                        const int editWidth = 64;
                        item.x = left + 12;
                        item.y = cursor;
                        item.width = availableWidth - editWidth - 8;
                        item.height = 28;
                        setMeasured(qualityIt->second, left + 12 + availableWidth - editWidth, cursor, editWidth, 28);
                        cursor += 36;
                        continue;
                    }
                }
                if (std::any_of(state.qualityPairs.begin(), state.qualityPairs.end(),
                        [&](const auto& pair) { return pair.second == original.hwnd; })) {
                    if (cardWidth - 24 >= 200) continue;
                }

                // Keep editor row (type label + path + browse button) aligned when space permits.
                const auto editorIt = std::find_if(state.editorRows.begin(), state.editorRows.end(),
                    [&](const auto& row) { return row.label == original.hwnd; });
                if (editorIt != state.editorRows.end()) {
                    const int availableWidth = std::max(86, cardWidth - 24);
                    if (availableWidth >= 280) {
                        const int labelWidth = 82;
                        const int buttonWidth = 76;
                        const int pathWidth = std::max(40, availableWidth - labelWidth - buttonWidth - 12);
                        item.x = left + 12;
                        item.y = cursor;
                        item.width = labelWidth;
                        item.height = 27;
                        setMeasured(editorIt->path, left + 12 + labelWidth + 6, cursor, pathWidth, 27);
                        setMeasured(editorIt->browse, left + 12 + labelWidth + 6 + pathWidth + 6, cursor, buttonWidth, 27);
                        cursor += 35;
                        continue;
                    }
                }
                if (std::any_of(state.editorRows.begin(), state.editorRows.end(),
                        [&](const auto& row) { return row.path == original.hwnd || row.browse == original.hwnd; })) {
                    if (cardWidth - 24 >= 280) continue;
                }

                // Keep combo/OCR label + field on one row when space permits.
                const auto pairedField = [&]() -> HWND {
                    if (original.hwnd == state.wheelLabel) return state.wheelBehavior;
                    if (original.hwnd == state.editDefaultSaveFormatLabel) return state.editDefaultSaveFormat;
                    if (original.hwnd == state.ocrEngineLabel) return state.ocrEngine;
                    if (original.hwnd == state.ocrSecretIdLabel && !isControlCollapsed(state.ocrSecretId)) return state.ocrSecretId;
                    if (original.hwnd == state.ocrSecretKeyLabel && !isControlCollapsed(state.ocrSecretKey)) return state.ocrSecretKey;
                    return nullptr;
                }();
                if (pairedField != nullptr) {
                    const int availableWidth = std::max(86, cardWidth - 24);
                    if (availableWidth >= 240) {
                        const int labelWidth = pairedField == state.editDefaultSaveFormat ? 124 : 82;
                        const int fieldWidth = availableWidth - labelWidth - 8;
                        const bool isCombo = (pairedField == state.wheelBehavior || pairedField == state.ocrEngine ||
                            pairedField == state.editDefaultSaveFormat);
                        item.x = left + 12;
                        item.y = cursor;
                        item.width = labelWidth;
                        item.height = 28;
                        setMeasured(pairedField, left + 12 + labelWidth + 8, cursor, fieldWidth,
                            isCombo ? (pairedField == state.ocrEngine ? 100 : 180) : 29);
                        cursor += 36;
                        continue;
                    }
                }
                if ((original.hwnd == state.wheelBehavior || original.hwnd == state.ocrEngine ||
                        original.hwnd == state.editDefaultSaveFormat ||
                        original.hwnd == state.ocrSecretId || original.hwnd == state.ocrSecretKey) &&
                    cardWidth - 24 >= 240) {
                    continue;
                }

                const bool delayLabel = original.hwnd == state.toolbarAutoHideSecondsLabel;
                const bool delayField = original.hwnd == state.toolbarAutoHideSeconds;
                const bool delayUnit = original.hwnd == state.toolbarAutoHideSecondsUnit;
                if (delayLabel) {
                    constexpr int kDelayLabelWidth = 88;
                    constexpr int kDelayFieldWidth = 54;
                    constexpr int kDelayUnitWidth = 30;
                    constexpr int kDelayLabelGap = 8;
                    constexpr int kDelayUnitGap = 6;
                    constexpr int kDelayRowHeight = 28;
                    constexpr int kDelayRowGap = 8;
                    const int contentLeft = left + 12;
                    const int availableWidth = std::max(1, cardWidth - 24);
                    const int naturalGroupWidth = kDelayLabelWidth + kDelayLabelGap +
                        kDelayFieldWidth + kDelayUnitGap + kDelayUnitWidth;
                    const bool horizontalGroup = availableWidth >= naturalGroupWidth;
                    const int labelWidth = horizontalGroup
                        ? kDelayLabelWidth : availableWidth;
                    const int unitGap = horizontalGroup
                        ? kDelayUnitGap : std::min(kDelayUnitGap,
                            std::max(0, availableWidth / 12));
                    const int unitWidth = horizontalGroup
                        ? kDelayUnitWidth : std::min(kDelayUnitWidth,
                            std::max(0, availableWidth - unitGap - 1));
                    const int fieldWidth = horizontalGroup
                        ? kDelayFieldWidth
                        : std::max(0, availableWidth - unitGap - unitWidth);
                    const int controlsWidth = fieldWidth + unitGap + unitWidth;
                    const int groupLeft = horizontalGroup
                        ? contentLeft + (availableWidth - naturalGroupWidth) / 2
                        : contentLeft + std::max(0, (availableWidth - controlsWidth) / 2);
                    const int controlsTop = horizontalGroup
                        ? cursor : cursor + kDelayRowHeight + kDelayRowGap;
                    item.x = horizontalGroup ? groupLeft : contentLeft;
                    item.y = cursor;
                    item.width = labelWidth;
                    item.height = kDelayRowHeight;

                    setMeasured(state.toolbarAutoHideSeconds,
                        groupLeft + (horizontalGroup
                            ? kDelayLabelWidth + kDelayLabelGap : 0),
                        controlsTop, fieldWidth, kDelayRowHeight);
                    setMeasured(state.toolbarAutoHideSecondsUnit,
                        groupLeft + (horizontalGroup
                            ? kDelayLabelWidth + kDelayLabelGap + kDelayFieldWidth + kDelayUnitGap
                            : fieldWidth + unitGap),
                        controlsTop, unitWidth, kDelayRowHeight);
                    cursor += horizontalGroup
                        ? kDelayRowHeight + kDelayRowGap
                        : (kDelayRowHeight * 2) + kDelayRowGap + kDelayRowGap;
                    continue;
                }
                if (delayField || delayUnit) continue;

                item.x = left + 12;
                item.y = cursor;
                item.width = std::max(86, cardWidth - 24);
                const bool combo = original.hwnd == state.ocrEngine ||
                    original.hwnd == state.wheelBehavior ||
                    original.hwnd == state.editDefaultSaveFormat;
                if (original.hwnd == state.helpText) {
                    item.height = std::max(190, std::min(400, logicalHeight - 200));
                } else if (!combo) {
                    // Long labels expand instead of truncating on narrow windows.
                    wchar_t cls[32]{};
                    GetClassNameW(original.hwnd, cls, static_cast<int>(std::size(cls)));
                    const bool label = _wcsicmp(cls, L"Static") == 0;
                    const bool toggle = std::find(state.switchControls.begin(),
                        state.switchControls.end(), original.hwnd) != state.switchControls.end();
                    if (label || toggle) {
                        const int chars = GetWindowTextLengthW(original.hwnd);
                        const int usable = std::max(56, item.width - (toggle ? 65 : 12));
                        const int perLine = std::max(5, usable / 13);
                        const int rows = std::max(1, (chars + perLine - 1) / perLine);
                        item.height = std::max(item.height, rows * 22 + 8);
                    }
                }
                // A Win32 CBS_DROPDOWNLIST uses the tall HWND height for its list,
                // but occupies only one line of card layout while collapsed.
                cursor += (combo ? 30 : item.height) + 8;
            }
            if (helpCard) {
                card.height = std::max(68, helpTextTop + helpTextHeight - nextCardY + 8);
            } else {
                card.height = std::max(68, cursor - nextCardY + 8);
            }
            nextCardY += card.height + 12;
        }
    }
}

int ActiveSettingsContentHeightLogical(const SettingsWindowState& state) {
    int bottom = 80;
    for (const SectionCard& card : state.measuredCards) {
        if (card.tab == state.activeTab) bottom = std::max(bottom, card.y + card.height);
    }
    for (const ControlPlacement& placement : state.measuredControls) {
        if (placement.tab == state.activeTab && !placement.collapsed) {
            const bool combo = placement.hwnd == state.ocrEngine ||
                placement.hwnd == state.wheelBehavior;
            bottom = std::max(bottom, placement.y + (combo ? 30 : placement.height));
        }
    }
    return bottom + 32;
}

void UpdateSettingsScrollInfo(SettingsWindowState& state, bool relayout);

void CloseSettingsComboDropdowns(const SettingsWindowState& state) {
    for (HWND combo : {state.ocrEngine, state.wheelBehavior}) {
        if (combo && SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) != 0) {
            // A dropdown list is a native popup owned by the combo.  Finish it
            // before moving or hiding the parent so it cannot remain over a new
            // section after a scroll, resize, DPI reflow, or tab switch.
            SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
        }
    }
}

bool SettingsControlHasFocus(HWND control, HWND focused) {
    if (!control || !focused) return false;
    for (HWND current = focused; current; current = GetParent(current)) {
        if (current == control) return true;
    }
    return false;
}

void LayoutSettingsControls(SettingsWindowState& state, bool redrawChildren = true,
    bool contentOnly = false) {
    if (state.layoutDirty) MeasureSettingsLayout(state);
    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int clientWidthPx = std::max<int>(1, static_cast<int>(client.right - client.left));
    const int clientHeightPx = std::max<int>(1, static_cast<int>(client.bottom - client.top));
    const int logicalClientWidth = MulDiv(clientWidthPx, 96, std::max<UINT>(96u, state.dpi));
    const int logicalClientHeight = MulDiv(clientHeightPx, 96, std::max<UINT>(96u, state.dpi));
    const int extraX = std::max(0, logicalClientWidth - 912);
    const int extraY = std::max(0, logicalClientHeight - 650);
    const int topContentPx = ScaleForSettings(state, 12);
    const int footerHeightPx = ScaleForSettings(state, 58);
    const int footerTopPx = std::max(topContentPx + ScaleForSettings(state, 80),
        clientHeightPx - footerHeightPx);
    const RECT contentViewport = SettingsContentViewport(state, client);
    const UINT moveFlags = SWP_NOZORDER | SWP_NOACTIVATE |
        (redrawChildren ? 0u : SWP_NOREDRAW);
    const int footerTopLogical = MulDiv(footerTopPx, 96,
        std::max<UINT>(96u, state.dpi));
    // Search replaces only the navigation rail while a query is active. This
    // leaves the existing settings page visible and avoids compressing all six
    // categories to unreadable slivers on a short high-DPI window.
    const bool searchActive = state.searchEdit && !ControlText(state.searchEdit).empty();
    const int navigationTop = 54;
    const int navigationStride = std::clamp((footerTopLogical - navigationTop - 8) /
        static_cast<int>(state.tabs.size()), 1, 44);
    const int searchTop = 16;
    const int searchResultsTop = 100;
    const int navigationButtonHeight = std::max(1, std::min(38, navigationStride - 2));
    bool retireHiddenFocus = false;

    // Native hover text cannot stay at its old screen position when its
    // control is scrolled, resized, or moved into a different page.
    if (state.tooltipWindow) SendMessageW(state.tooltipWindow, TTM_POP, 0, 0);
    CloseSettingsComboDropdowns(state);
    const HWND focused = GetFocus();

    struct PendingChildMove {
        HWND hwnd = nullptr;
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        int paintedHeight = 0;
        int tab = 0;
        UINT flags = 0;
        bool visible = true;
    };
    std::vector<PendingChildMove> moves;
    moves.reserve(state.measuredControls.size());

    for (const ControlPlacement& placement : state.measuredControls) {
        if (!placement.hwnd) continue;
        // During scrolling the fixed shell and inactive pages are unchanged.
        // Avoid touching those HWNDs; this also keeps native child redraw work
        // proportional to the visible page instead of the whole dialog.
        if (contentOnly && placement.tab != state.activeTab) continue;
        int logicalX = placement.x;
        int logicalY = placement.y;
        int logicalWidth = placement.width;
        int logicalHeight = placement.height;
        const int tab = placement.tab;

        if (tab == -4) {
            int bx = 0, by = 0, bw = 1, bh = 1;
            if (placement.hwnd == state.headerBackdrop) {
                bw = ScaleForSettings(state, state.navigationWidthLogical);
                bh = footerTopPx;
            } else if (placement.hwnd == state.contentHeaderBackdrop) {
                bx = contentViewport.left;
                bw = std::max<int>(1, clientWidthPx - contentViewport.left);
                bh = std::max(1, topContentPx);
            } else {
                by = footerTopPx;
                bw = clientWidthPx;
                bh = std::max(1, clientHeightPx - footerTopPx);
            }
            SetWindowRgn(placement.hwnd, nullptr, redrawChildren ? TRUE : FALSE);
            moves.push_back(PendingChildMove{placement.hwnd, bx, by, bw, bh, bh, tab, moveFlags, true});
            continue;
        }

        if (tab == -2) {
            if (placement.hwnd == state.tabSeparator) {
                logicalX = state.navigationWidthLogical;
                logicalY = 16;
                logicalWidth = 1;
                logicalHeight = std::max(100, logicalClientHeight - 16 - 58);
            } else if (placement.hwnd == state.searchEdit ||
                       placement.hwnd == state.searchCount ||
                       placement.hwnd == state.searchClear ||
                       placement.hwnd == state.searchResults) {
                const int searchWidth = std::max(1, state.navigationWidthLogical - 28);
                logicalX = 16;
                logicalWidth = searchWidth;
                if (placement.hwnd == state.searchEdit) {
                    logicalY = searchTop;
                    logicalHeight = 26;
                } else if (placement.hwnd == state.searchCount) {
                    logicalY = searchTop + 30;
                    logicalHeight = 22;
                } else if (placement.hwnd == state.searchClear) {
                    logicalY = searchTop + 54;
                    logicalHeight = 24;
                } else {
                    logicalY = searchResultsTop;
                    logicalHeight = std::max(1, footerTopLogical - logicalY - 10);
                }
                const bool fits = logicalY + logicalHeight <= footerTopLogical - 4 && logicalHeight > 0;
                if (!fits && SettingsControlHasFocus(placement.hwnd, focused)) {
                    retireHiddenFocus = true;
                }
                if (!fits) logicalHeight = 1;
            } else {
                const auto iterator = std::find(state.tabs.begin(), state.tabs.end(), placement.hwnd);
                if (iterator != state.tabs.end()) {
                    const int index = static_cast<int>(std::distance(state.tabs.begin(), iterator));
                    logicalX = 16;
                    logicalY = navigationTop + index * navigationStride;
                    logicalWidth = state.navigationWidthLogical - 28;
                    logicalHeight = navigationButtonHeight;
                }
            }
        } else if (tab == -1) {
            const int buttonWidth = placement.width;
            const int bottomMargin = 16;
            const int gap = 10;
            logicalY = std::max(72, logicalClientHeight - bottomMargin - placement.height);
            if (placement.hwnd == state.saveButton) {
                logicalX = std::max(16, logicalClientWidth - 24 - buttonWidth);
            } else if (placement.hwnd == state.cancelButton) {
                logicalX = std::max(16, logicalClientWidth - 24 - buttonWidth * 2 - gap);
            }
        } else if (tab >= 0) {
            logicalY = 16 + placement.y;
            if (placement.hwnd == state.helpText && !state.narrowLayout) {
                logicalWidth += extraX;
                logicalHeight += extraY;
            } else if (!state.narrowLayout && tab == kSettingsShortcutTab) {
                if (placement.hwnd == state.shortcutResetButton) {
                    logicalX += extraX;
                } else if (placement.width >= 400) {
                    logicalWidth += extraX;
                } else if (extraX > 0) {
                    const int halfExtra = extraX / 2;
                    if (placement.x >= 530) {
                        logicalX += halfExtra;
                    }
                    if (placement.width >= 150) {
                        logicalWidth += halfExtra;
                    } else if (placement.x >= 530 && placement.width < 150) {
                        logicalX += halfExtra;
                    } else if (placement.x < 530 && placement.width < 150) {
                        logicalX += halfExtra;
                    }
                }
            } else if (placement.width >= 400 && placement.hwnd != state.helpText) {
                logicalWidth += extraX;
            }
        }

        const int xPx = ScaleForSettings(state, logicalX) - (tab >= 0 ? state.scrollX : 0);
        int yPx = ScaleForSettings(state, logicalY);
        const int widthPx = ScaleForSettings(state, logicalWidth);
        int heightPx = ScaleForSettings(state, logicalHeight);
        if (tab >= 0) yPx -= state.scrollY;

        if (tab >= 0 && placement.hwnd == state.helpText &&
            yPx >= contentViewport.top && yPx < contentViewport.bottom) {
            heightPx = std::max<int>(1, std::min<int>(heightPx, contentViewport.bottom - yPx));
        }

        int paintedHeightPx = heightPx;
        if (placement.hwnd == state.ocrEngine || placement.hwnd == state.wheelBehavior) {
            paintedHeightPx = ScaleForSettings(state, 30);
            RECT field{};
            if (GetWindowRect(placement.hwnd, &field)) {
                paintedHeightPx = std::max<int>(1, field.bottom - field.top);
            }
        }

        UINT flags = moveFlags;
        bool visible = !placement.collapsed;
        if (tab == -2 && (placement.hwnd == state.searchEdit ||
                          placement.hwnd == state.searchCount ||
                          placement.hwnd == state.searchClear ||
                          placement.hwnd == state.searchResults)) {
            visible = (placement.hwnd == state.searchEdit || searchActive) &&
                logicalY + logicalHeight <= footerTopLogical - 4 && logicalHeight > 1;
            flags |= visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        } else if (tab == -2 && std::find(state.tabs.begin(), state.tabs.end(), placement.hwnd) != state.tabs.end()) {
            visible = !searchActive;
            if (!visible && SettingsControlHasFocus(placement.hwnd, focused)) retireHiddenFocus = true;
            flags |= visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        }
        if (tab >= 0) {
            const bool inActiveTab = tab == state.activeTab;
            const bool horizontalIntersection = xPx + widthPx > contentViewport.left &&
                xPx < contentViewport.right;
            const bool verticalIntersection = yPx + paintedHeightPx > contentViewport.top &&
                yPx < contentViewport.bottom;
            visible = !placement.collapsed && inActiveTab && horizontalIntersection && verticalIntersection;
            if (SettingsControlHasFocus(placement.hwnd, focused) && !visible) {
                retireHiddenFocus = true;
            }
            flags |= visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW;
        }

        // Apply clip regions to visible/clipped children before moving/showing so
        // no unclipped frame flashes over the fixed header or footer.
        if (tab >= 0) {
            SetSettingsChildClip(placement.hwnd, xPx, yPx, widthPx, paintedHeightPx,
                contentViewport, visible, redrawChildren, &state.clipCache);
        } else {
            SetWindowRgn(placement.hwnd, nullptr, redrawChildren ? TRUE : FALSE);
        }
        moves.push_back(PendingChildMove{
            placement.hwnd, xPx, yPx, widthPx, heightPx, paintedHeightPx, tab, flags, visible});
    }

    HDWP batch = moves.empty() ? nullptr : BeginDeferWindowPos(static_cast<int>(moves.size()));
    bool batchFailed = (batch == nullptr);
    if (batch) {
        for (const PendingChildMove& m : moves) {
            HDWP next = DeferWindowPos(batch, m.hwnd, nullptr, m.x, m.y, m.width, m.height, m.flags);
            if (!next) {
                batchFailed = true;
                batch = nullptr;
                break;
            }
            batch = next;
        }
        if (batch && !EndDeferWindowPos(batch)) batchFailed = true;
    }
    if (batchFailed) {
        for (const PendingChildMove& m : moves) {
            SetWindowPos(m.hwnd, nullptr, m.x, m.y, m.width, m.height, m.flags);
        }
    }

    if (retireHiddenFocus) {
        HWND fallback = searchActive ? state.searchEdit : state.tabs[static_cast<std::size_t>(std::clamp(
            state.activeTab, 0, static_cast<int>(state.tabs.size()) - 1))];
        if (!fallback) fallback = state.saveButton ? state.saveButton : state.cancelButton;
        if (fallback) SetFocus(fallback);
    }

    if (!contentOnly) RaiseSettingsFixedShell(state, redrawChildren);
    RefreshSettingsHoverFromCursor(state);
}


void UpdateHelpNavigationFromScroll(SettingsWindowState& state) {
    if (!state.helpText || state.activeTab != kSettingsHelpTab) return;
    if (!state.helpSectionOffsetsReady) CacheHelpSectionOffsets(state);
    const LONG firstVisualLine = static_cast<LONG>(
        SendMessageW(state.helpText, EM_GETFIRSTVISIBLELINE, 0, 0));
    const LONG firstCharacter = firstVisualLine >= 0
        ? static_cast<LONG>(SendMessageW(state.helpText, EM_LINEINDEX,
            static_cast<WPARAM>(firstVisualLine), 0))
        : 0;
    if (firstCharacter < 0) return;

    int active = 0;
    for (std::size_t index = 0; index < kHelpSectionHeadings.size(); ++index) {
        const LONG position = state.helpSectionOffsets[index];
        if (position < 0) continue;
        if (position <= firstCharacter + 2) {
            active = static_cast<int>(index);
        } else {
            break;
        }
    }
    if (active == state.activeHelpSection) return;
    state.activeHelpSection = active;
    for (HWND button : state.helpNavButtons) {
        if (button) InvalidateRect(button, nullptr, TRUE);
    }
}


void JumpHelpSection(SettingsWindowState& state, int section) {
    if (!state.helpText) return;
    state.activeHelpSection = std::clamp(section, 0, static_cast<int>(kHelpNavCount) - 1);
    if (!state.helpSectionOffsetsReady) CacheHelpSectionOffsets(state);
    const LONG character = state.helpSectionOffsets[
        static_cast<std::size_t>(state.activeHelpSection)];
    if (character < 0) return;
    const LONG targetVisualLine = static_cast<LONG>(SendMessageW(
        state.helpText, EM_LINEFROMCHAR, static_cast<WPARAM>(character), 0));
    const LONG firstLine = static_cast<LONG>(SendMessageW(state.helpText, EM_GETFIRSTVISIBLELINE, 0, 0));
    if (targetVisualLine >= 0) {
        SendMessageW(state.helpText, EM_LINESCROLL, 0, targetVisualLine - firstLine);
    }
    CHARRANGE caret{character, character};
    SendMessageW(state.helpText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&caret));
    for (HWND button : state.helpNavButtons) {
        if (button) InvalidateRect(button, nullptr, TRUE);
    }
}


void SetSettingsTab(SettingsWindowState& state, int tab) {
    const int nextTab = std::clamp(tab, 0, static_cast<int>(kSettingsTabIds.size()) - 1);
    if (nextTab == state.activeTab && state.tabVisibilityInitialized) return;

    // Child moves already use SWP_NOREDRAW. Keep the parent drawable so a
    // pending resize paint for the fixed shell survives this page transition.
    // If a hidden content control owned focus, retire it before switching to
    // the new page; otherwise Tab/IME may still target an invisible child HWND.
    const HWND focused = GetFocus();
    for (const ControlPlacement& placement : state.controls) {
        if (placement.hwnd == focused && placement.tab >= 0 && placement.tab != nextTab) {
            SetFocus(state.tabs[static_cast<std::size_t>(nextTab)]);
            break;
        }
    }
    if (state.tooltipWindow) {
        SendMessageW(state.tooltipWindow, TTM_ACTIVATE, FALSE, 0);
        SendMessageW(state.tooltipWindow, TTM_POP, 0, 0);
    }
    state.activeTab = nextTab;
    state.scrollX = 0;
    state.wheelRemainder = 0;
    state.tabVisibilityInitialized = true;
    for (const ControlPlacement& placement : state.controls) {
        if (!placement.hwnd) continue;
        const int controlTab = placement.tab;
        const bool visible = controlTab == -4 || controlTab == -2 ||
            controlTab == -1 || controlTab == state.activeTab;
        SetWindowPos(placement.hwnd, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW |
            (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }
    // Native Hotkey painting continuously reinvalidates a WS_EX_COMPOSITED
    // ancestor on Windows. Let this page use normal native painting; retain
    // the buffered parent/child frame for every other page. Apply this after
    // visibility changes, including the initial page and search navigation.
    const LONG_PTR exStyle = GetWindowLongPtrW(state.hwnd, GWL_EXSTYLE);
    const LONG_PTR nextExStyle = state.activeTab == kSettingsShortcutTab
        ? exStyle & ~static_cast<LONG_PTR>(WS_EX_COMPOSITED)
        : exStyle | static_cast<LONG_PTR>(WS_EX_COMPOSITED);
    if (nextExStyle != exStyle) {
        SetWindowLongPtrW(state.hwnd, GWL_EXSTYLE, nextExStyle);
    }
    state.scrollY = 0;
    UpdateSettingsScrollInfo(state, false);
    LayoutSettingsControls(state, false);
    if (state.tooltipWindow) SendMessageW(state.tooltipWindow, TTM_ACTIVATE, TRUE, 0);

    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int contentTop = ScaleForSettings(state, 12);
    const int footerTop = std::max(contentTop + ScaleForSettings(state, 80),
        static_cast<int>(client.bottom) - ScaleForSettings(state, 58));
    RECT dirty{SettingsContentClipLeftPx(state), contentTop, client.right, footerTop};
    RedrawWindow(state.hwnd, &dirty, nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    for (HWND tabButton : state.tabs) {
        if (tabButton) InvalidateRect(tabButton, nullptr, FALSE);
    }
}

void UpdateSettingsScrollInfo(SettingsWindowState& state, bool relayout = true) {
    // A scroll position change does not change measured geometry.  Resize and
    // DPI paths call this with relayout=true, which deliberately remeasure the
    // descriptors before laying out the controls.
    if (relayout || state.layoutDirty) MeasureSettingsLayout(state);
    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int clientHeight = std::max<int>(1, static_cast<int>(client.bottom - client.top));
    const int topContent = ScaleForSettings(state, 12);
    const int footerHeight = ScaleForSettings(state, 58);
    const int contentBottom = std::max(topContent + ScaleForSettings(state, 80),
        clientHeight - footerHeight);
    const int viewportHeight = std::max(1, contentBottom - topContent);
    const int contentHeight = ScaleForSettings(state, ActiveSettingsContentHeightLogical(state));
    const int maxScroll = std::max(0, contentHeight - viewportHeight);
    state.scrollY = std::clamp(state.scrollY, 0, maxScroll);
    state.verticalScrollMaximum = maxScroll;
    const bool verticalScrollVisible = maxScroll > 0;
    const bool verticalVisibilityChanged = !state.scrollbarVisibilityInitialized ||
        state.verticalScrollVisible != verticalScrollVisible;
    state.verticalScrollVisible = verticalScrollVisible;
    if (!state.verticalScrollVisible) state.verticalScrollbarHovered = false;
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin = 0;
    info.nMax = std::max(0, contentHeight - 1);
    info.nPage = static_cast<UINT>(viewportHeight);
    info.nPos = state.scrollY;
    SetScrollInfo(state.hwnd, SB_VERT, &info, FALSE);
    if (verticalVisibilityChanged) {
        ShowScrollBar(state.hwnd, SB_VERT, state.verticalScrollVisible ? TRUE : FALSE);
    }

    // Content uses one column below 900 DIP; horizontal overflow is a fallback
    // only when even the minimum 110-DIP card does not fit.
    const int visibleWidth = std::max(1, static_cast<int>(client.right) -
        ScaleForSettings(state, state.navigationWidthLogical + 32));
    const int fullWidth = ScaleForSettings(state,
        state.narrowLayout ? std::max(110, state.measuredCards.empty() ? 110 :
            state.measuredCards.front().width) : 696);
    const int maxHorizontal = std::max(0, fullWidth - visibleWidth);
    const bool horizontalScrollVisible = maxHorizontal > 0;
    const bool horizontalVisibilityChanged = !state.scrollbarVisibilityInitialized ||
        state.horizontalScrollVisible != horizontalScrollVisible;
    state.horizontalScrollVisible = horizontalScrollVisible;
    state.scrollX = std::clamp(state.scrollX, 0, maxHorizontal);
    SCROLLINFO horizontal{};
    horizontal.cbSize = sizeof(horizontal);
    horizontal.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    horizontal.nMin = 0;
    horizontal.nMax = std::max(0, fullWidth - 1);
    horizontal.nPage = static_cast<UINT>(visibleWidth);
    horizontal.nPos = state.scrollX;
    SetScrollInfo(state.hwnd, SB_HORZ, &horizontal, FALSE);
    if (horizontalVisibilityChanged) {
        ShowScrollBar(state.hwnd, SB_HORZ, state.horizontalScrollVisible ? TRUE : FALSE);
    }
    state.scrollbarVisibilityInitialized = true;
    if (!verticalVisibilityChanged && !horizontalVisibilityChanged) {
        // SetScrollInfo is intentionally non-redrawing above; repaint only the
        // nonclient frame now, so the thumb follows the new position without
        // erasing and repainting the scrolled page on each wheel tick.
        SendMessageW(state.hwnd, WM_NCPAINT, 1, 0);
    }
    if (relayout) LayoutSettingsControls(state);
}

void ScrollSettingsHorizontalTo(SettingsWindowState& state, int position) {
    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int visibleWidth = std::max(1, static_cast<int>(client.right) -
        ScaleForSettings(state, state.navigationWidthLogical + 32));
    const int fullWidth = ScaleForSettings(state,
        state.narrowLayout ? std::max(110, state.measuredCards.empty() ? 110 :
            state.measuredCards.front().width) : 696);
    const int maxHorizontal = std::max(0, fullWidth - visibleWidth);
    const int next = std::clamp(position, 0, maxHorizontal);
    if (next == state.scrollX) return;
    state.scrollX = next;
    UpdateSettingsScrollInfo(state, false);
    LayoutSettingsControls(state, false, true);
    const RECT dirty = SettingsContentViewport(state, client);
    RedrawWindow(state.hwnd, &dirty, nullptr,
        RDW_INVALIDATE | RDW_NOERASE | RDW_ALLCHILDREN);
}

void ScrollSettingsTo(SettingsWindowState& state, int position) {
    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int clientHeight = std::max<int>(1, static_cast<int>(client.bottom - client.top));
    const int topContent = ScaleForSettings(state, 12);
    const int footerHeight = ScaleForSettings(state, 58);
    const int contentBottom = std::max(topContent + ScaleForSettings(state, 80),
        clientHeight - footerHeight);
    const int viewportHeight = std::max(1, contentBottom - topContent);
    const int contentHeight = ScaleForSettings(state, ActiveSettingsContentHeightLogical(state));
    const int maxScroll = std::max(0, contentHeight - viewportHeight);
    const int next = std::clamp(position, 0, maxScroll);
    if (next == state.scrollY) return;
    state.scrollY = next;
    UpdateSettingsScrollInfo(state, false);
    LayoutSettingsControls(state, false, true);
    RECT dirty{SettingsContentClipLeftPx(state), topContent, client.right, contentBottom};
    RedrawWindow(state.hwnd, &dirty, nullptr,
        RDW_INVALIDATE | RDW_NOERASE | RDW_ALLCHILDREN);
}

HWND AddControl(
    SettingsWindowState& state,
    const wchar_t* className,
    const wchar_t* text,
    DWORD style,
    DWORD exStyle,
    int x,
    int y,
    int width,
    int height,
    UINT id) {
    DWORD resolvedStyle = style;
    DWORD resolvedExStyle = exStyle;
    const bool fieldBorder = IsSettingsFramedControlId(id);
    if (fieldBorder || (className && wcscmp(className, L"EDIT") == 0 &&
        (resolvedStyle & ES_MULTILINE) == 0)) {
        // The old STATICEDGE/CLIENTEDGE creates a retained top/left bevel inside
        // our white cards after scrolling/tab switches. Paint these field borders
        // ourselves after the native control so every field keeps all four sides.
        resolvedExStyle &= ~(WS_EX_STATICEDGE | WS_EX_CLIENTEDGE);
    }
    if (className && wcscmp(className, L"BUTTON") == 0) {
        const DWORD type = style & BS_TYPEMASK;
        if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) {
            resolvedStyle = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
        }
    }
    HWND control = CreateWindowExW(
        resolvedExStyle,
        className,
        text,
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | resolvedStyle,
        ScaleForSettings(state, x),
        ScaleForSettings(state, state.creationTab >= 0 ? 16 + y : y),
        ScaleForSettings(state, width),
        ScaleForSettings(state, height),
        state.hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
        state.instance,
        nullptr);
    if (control) {
        state.controls.push_back(ControlPlacement{control, x, y, width, height, state.creationTab});
        if (state.font) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(SettingsControlFont(state, control)), TRUE);
        }
        if (className && wcscmp(className, L"EDIT") == 0 && (resolvedStyle & ES_MULTILINE) == 0) {
            fasticc::MakeEditControlVerticallyCentered(control);
            ApplySettingsNumericMargins(state, control);
        }
        if (fieldBorder) {
            SetWindowSubclass(control, SettingsFieldBorderSubclassProc,
                kSettingsFieldBorderSubclassId, reinterpret_cast<DWORD_PTR>(&state));
            SetWindowPos(control, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                SWP_FRAMECHANGED);
            RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        }
        if (className && wcscmp(className, L"BUTTON") == 0 &&
            (resolvedStyle & BS_TYPEMASK) == BS_OWNERDRAW) {
            SetWindowSubclass(control, SettingsOwnerDrawSubclassProc, 1u,
                reinterpret_cast<DWORD_PTR>(&state));
        }
    }
    return control;
}

HWND AddSwitchControl(
    SettingsWindowState& state,
    const wchar_t* text,
    int x,
    int y,
    int width,
    UINT id) {
    HWND control = AddControl(state, L"BUTTON", text,
        WS_TABSTOP | BS_OWNERDRAW, 0, x, y, width, 30, id);
    if (control) {
        state.switchControls.push_back(control);
        SetSettingsSwitchChecked(control, false, false);
    }
    return control;
}

bool IsSettingsSwitch(const SettingsWindowState& state, HWND control) {
    return control && std::find(state.switchControls.begin(), state.switchControls.end(), control) !=
        state.switchControls.end();
}

void AddSectionCard(
    SettingsWindowState& state,
    const wchar_t* title,
    int x,
    int y,
    int width,
    int height,
    int tab) {
    state.sectionCards.push_back(SectionCard{title, x, y, width, height, tab});
}

int SettingsCardY(const SectionCard& card) {
    return 16 + card.y;
}

// Owner-draw controls are opaque; erase their full old item before drawing
// a smaller rounded surface. No additional invalidation or layout is needed.
void PaintSettingsControlSurface(SettingsWindowState& state, HDC dc, const RECT& rect,
    float radius, COLORREF base, COLORREF fill, bool drawBorder, COLORREF border) {
    const int w = rect.right - rect.left;
    const int h = rect.bottom - rect.top;
    if (w <= 0 || h <= 0) return;
    // Keep wide controls on the inexpensive native path instead of rasterizing
    // a large uncached surface on every hover or scroll.
    if (w <= qiewer::editorshell::RoundRectSurfaceCache::kMaxCachedWidth &&
        h <= qiewer::editorshell::RoundRectSurfaceCache::kMaxCachedHeight) {
        state.controlSurfaceCache.Paint(dc, rect, radius, base, true, fill, drawBorder, border);
        return;
    }
    const int saved = SaveDC(dc);
    if (!saved) return;
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, border);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(drawBorder ? DC_PEN : NULL_PEN));
    const int diameter = std::max(1, static_cast<int>(std::lround(radius * 2.0f)));
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
    RestoreDC(dc, saved);
}

void PaintSettingsNavItem(SettingsWindowState& state, const DRAWITEMSTRUCT& draw,
    const RECT& item, bool selected, bool pressed, bool hovered, COLORREF base) {
    SetDCBrushColor(draw.hDC, base);
    FillRect(draw.hDC, &draw.rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    const COLORREF fill = selected ? SettingsColor(pressed ? UiPalette::kToolSelectedPress :
        hovered ? UiPalette::kToolSelectedHover : UiPalette::kToolSelectedFill) :
        (pressed ? SettingsColor(UiPalette::kQuietControlPress) :
        hovered ? SettingsColor(UiPalette::kQuietControlHover) : base);
    if (selected || pressed || hovered) {
        PaintSettingsControlSurface(state, draw.hDC, item, static_cast<float>(ScaleForSettings(state, 5)),
            base, fill, false, fill);
    }
    if (selected) {
        RECT indicator{item.left + ScaleForSettings(state, 4), item.top + ScaleForSettings(state, 7),
            item.left + ScaleForSettings(state, 7), item.bottom - ScaleForSettings(state, 7)};
        SetDCBrushColor(draw.hDC, SettingsColor(UiPalette::kBrandAccent));
        FillRect(draw.hDC, &indicator, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
}

void PaintSettingsKeyboardFocus(const DRAWITEMSTRUCT& draw, RECT bounds, int inset) {
    if ((draw.itemState & ODS_FOCUS) && !(draw.itemState & ODS_NOFOCUSRECT)) {
        InflateRect(&bounds, -inset, -inset);
        if (bounds.right > bounds.left && bounds.bottom > bounds.top) DrawFocusRect(draw.hDC, &bounds);
    }
}

void PaintSettingsCards(SettingsWindowState& state, HDC dc) {
    RECT windowClient{};
    GetClientRect(state.hwnd, &windowClient);
    const RECT contentViewport = SettingsContentViewport(state, windowClient);
    const int savedDc = SaveDC(dc);
    IntersectClipRect(dc, contentViewport.left, contentViewport.top,
        contentViewport.right, contentViewport.bottom);
    for (const SectionCard& section : state.measuredCards) {
        if (section.tab != state.activeTab) continue;
        RECT client{};
        GetClientRect(state.hwnd, &client);
        const int logicalClientWidth = MulDiv(std::max<LONG>(1L, client.right - client.left), 96,
            std::max<UINT>(96u, state.dpi));
        const int logicalClientHeight = MulDiv(std::max<LONG>(1L, client.bottom - client.top), 96,
            std::max<UINT>(96u, state.dpi));
        const int extraX = std::max(0, logicalClientWidth - 912);
        const int extraY = std::max(0, logicalClientHeight - 650);
        const int cardExtraX = section.width >= 600 ? extraX : 0;
        // Narrow-layout measurement already includes the viewport-sized help
        // body.  Adding the tall-window extension a second time would leave a
        // large empty tail below the card and inflate the scroll range.
        const int cardExtraY = section.tab == kSettingsHelpTab && !state.narrowLayout
            ? extraY : 0;
        RECT card{
            ScaleForSettings(state, section.x) - state.scrollX,
            ScaleForSettings(state, SettingsCardY(section)) - state.scrollY,
            ScaleForSettings(state, section.x + section.width + cardExtraX) - state.scrollX,
            ScaleForSettings(state, SettingsCardY(section) + section.height + cardExtraY) - state.scrollY};
        HPEN border = CreatePen(PS_SOLID, 1, SettingsColor(UiPalette::kDivider));
        HGDIOBJ oldBrush = SelectObject(dc, state.cardBackground);
        HGDIOBJ oldPen = SelectObject(dc, border);
        const int radius = ScaleForSettings(state, 14);
        RoundRect(dc, card.left, card.top, card.right, card.bottom, radius, radius);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(border);

        RECT accent{
            card.left + ScaleForSettings(state, 16),
            card.top + ScaleForSettings(state, 8),
            card.left + ScaleForSettings(state, 20),
            card.top + ScaleForSettings(state, 22)};
        HBRUSH accentBrush = CreateSolidBrush(SettingsColor(UiPalette::kBrandAccent));
        FillRect(dc, &accent, accentBrush);
        DeleteObject(accentBrush);
        RECT title{
            card.left + ScaleForSettings(state, 28),
            card.top + ScaleForSettings(state, 3),
            card.right - ScaleForSettings(state, 16),
            card.top + ScaleForSettings(state, 25)};
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, SettingsColor(UiPalette::kTextPrimary));
        HGDIOBJ oldFont = SelectObject(dc,
            state.emphasisFont ? state.emphasisFont : state.font);
        DrawTextW(dc, section.title.c_str(), -1, &title,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, oldFont);
    }
    if (savedDc != 0) RestoreDC(dc, savedDc);
}


void SetSettingsTooltip(SettingsWindowState& state, HWND control, const std::wstring& text) {
    if (!state.tooltipWindow || !control) return;
    auto [iterator, inserted] = state.tooltipTexts.insert_or_assign(control, text);
    TOOLINFOW tool{};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = state.hwnd;
    tool.uId = reinterpret_cast<UINT_PTR>(control);
    tool.lpszText = const_cast<LPWSTR>(iterator->second.c_str());
    SendMessageW(
        state.tooltipWindow,
        inserted ? TTM_ADDTOOLW : TTM_UPDATETIPTEXTW,
        0,
        reinterpret_cast<LPARAM>(&tool));
}

void ScrollToSettingsControl(SettingsWindowState& state, HWND target) {
    if (!target) return;
    for (const ControlPlacement& placement : state.measuredControls) {
        if (placement.hwnd != target) continue;
        const int targetTop = ScaleForSettings(state, 16 + placement.y);
        const int topContent = ScaleForSettings(state, 16);
        ScrollSettingsTo(state, std::max(0, targetTop - topContent - ScaleForSettings(state, 48)));
        RECT client{};
        GetClientRect(state.hwnd, &client);
        const int logicalLeft = ScaleForSettings(state, placement.x);
        const int contentStart = ScaleForSettings(state, state.navigationWidthLogical + 16);
        const int contentWidth = std::max(1, static_cast<int>(client.right) -
            ScaleForSettings(state, state.navigationWidthLogical + 32));
        if (logicalLeft - state.scrollX < contentStart ||
            logicalLeft - state.scrollX >= contentStart + contentWidth) {
            ScrollSettingsHorizontalTo(state, logicalLeft - contentStart);
        }
        SetFocus(target);
        return;
    }
}

void FocusOcrControl(SettingsWindowState& state) {
    if (state.ocrEngine && state.edited.ocrEngine != 1) {
        state.edited.ocrEngine = 1;
        SendMessageW(state.ocrEngine, CB_SETCURSEL, 1, 0);
        SyncOcrCredentialLayout(state, true);
    }
    HWND target = state.ocrFocus == OcrConfigFocus::SecretKey
        ? state.ocrSecretKey : state.ocrSecretId;
    ScrollToSettingsControl(state, target);
    if (target) SendMessageW(target, EM_SETSEL, 0, -1);
}

void AddLabel(SettingsWindowState& state, const wchar_t* text, int x, int y, int width) {
    AddControl(state, L"STATIC", text, SS_LEFT | SS_CENTERIMAGE, 0, x, y, width, 28, 0);
}

std::wstring LowerSettingsText(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(towlower(ch));
    });
    return value;
}

bool IsSettingsSearchControl(const SettingsWindowState& state, HWND control) {
    return control && (control == state.searchEdit || control == state.searchClear ||
        control == state.searchCount || control == state.searchResults);
}

bool IsSettingsSearchPathDisplay(const SettingsWindowState& state, HWND control) {
    return control == state.staticEditorPath || control == state.rawEditorPath ||
        control == state.psdEditorPath || control == state.aiEditorPath;
}

bool IsSettingsSearchClass(HWND control, const wchar_t* expected) {
    if (!control || !expected) return false;
    wchar_t className[64]{};
    GetClassNameW(control, className, static_cast<int>(std::size(className)));
    return _wcsicmp(className, expected) == 0;
}

bool IsSettingsSearchTarget(const SettingsWindowState& state, HWND control) {
    if (!control || IsSettingsSearchControl(state, control) ||
        IsSettingsSearchPathDisplay(state, control) || control == state.helpText ||
        std::find(state.tabs.begin(), state.tabs.end(), control) != state.tabs.end() ||
        std::find(state.helpNavButtons.begin(), state.helpNavButtons.end(), control) !=
            state.helpNavButtons.end()) {
        return false;
    }
    return IsSettingsSearchClass(control, L"BUTTON") ||
        IsSettingsSearchClass(control, L"EDIT") ||
        IsSettingsSearchClass(control, L"COMBOBOX") ||
        IsSettingsSearchClass(control, L"msctls_hotkey32");
}

std::wstring SettingsSearchSection(const SettingsWindowState& state,
    const ControlPlacement& placement) {
    for (const SectionCard& card : state.sectionCards) {
        if (card.tab == placement.tab && placement.y >= card.y &&
            placement.y < card.y + card.height) {
            return card.title;
        }
    }
    return {};
}

std::wstring SettingsSearchNearbyLabel(const SettingsWindowState& state,
    const ControlPlacement& target) {
    const std::wstring targetSection = SettingsSearchSection(state, target);
    const int targetCenterY = target.y + target.height / 2;
    int bestScore = std::numeric_limits<int>::max();
    std::wstring best;
    for (const ControlPlacement& candidate : state.controls) {
        if (!candidate.hwnd || candidate.hwnd == target.hwnd || candidate.tab != target.tab ||
            IsSettingsSearchPathDisplay(state, candidate.hwnd) ||
            IsSettingsSearchControl(state, candidate.hwnd)) {
            continue;
        }
        if (SettingsSearchSection(state, candidate) != targetSection) continue;
        const bool staticLabel = IsSettingsSearchClass(candidate.hwnd, L"STATIC");
        const bool buttonLabel = IsSettingsSearchClass(candidate.hwnd, L"BUTTON");
        if (!staticLabel && !buttonLabel) continue;
        const std::wstring text = ControlText(candidate.hwnd);
        if (text.empty() || text == L"更换…") continue;

        const int candidateCenterY = candidate.y + candidate.height / 2;
        const int verticalDistance = std::abs(candidateCenterY - targetCenterY);
        const bool toLeft = candidate.x + candidate.width <= target.x + 4;
        const bool toRight = candidate.x >= target.x + target.width - 4;
        // Prefer a caption immediately to the left.  This keeps the existing
        // "秒" suffix from winning over the toolbar switch caption, while
        // still allowing a right-side suffix when no row label exists.
        const int directionPenalty = toLeft ? 0 : (toRight ? 800 : 1600);
        const int score = verticalDistance * 1000 + directionPenalty +
            std::abs(candidate.x - target.x);
        if (score < bestScore) {
            bestScore = score;
            best = text;
        }
    }
    return best;
}

std::wstring SettingsSearchLabel(const SettingsWindowState& state, HWND control) {
    if (IsSettingsSearchPathDisplay(state, control)) return {};
    for (std::size_t index = 0; index < state.shortcutControls.size(); ++index) {
        if (control == state.shortcutControls[index]) return kShortcutLabels[index];
    }

    const auto placement = std::find_if(state.controls.begin(), state.controls.end(),
        [&](const ControlPlacement& item) { return item.hwnd == control; });
    if (placement == state.controls.end()) return {};
    const bool input = IsSettingsSearchClass(control, L"EDIT") ||
        IsSettingsSearchClass(control, L"COMBOBOX") ||
        IsSettingsSearchClass(control, L"msctls_hotkey32");
    const std::wstring nearby = SettingsSearchNearbyLabel(state, *placement);
    if (input) {
        // Never index the live contents of edits or combos.  In particular,
        // OCR credentials and editor paths stay outside the search metadata.
        return nearby;
    }

    const std::wstring text = ControlText(control);
    if (text == L"更换…" && !nearby.empty()) return nearby + L" " + text;
    return text;
}

std::wstring SettingsSearchTab(const SettingsWindowState& state, int tab) {
    if (tab < 0 || tab >= static_cast<int>(state.tabs.size())) return {};
    return ControlText(state.tabs[static_cast<std::size_t>(tab)]);
}

void BuildSettingsSearchIndex(SettingsWindowState& state) {
    state.searchEntries.clear();
    for (const ControlPlacement& placement : state.controls) {
        if (placement.tab < 0 || !IsSettingsSearchTarget(state, placement.hwnd)) continue;
        std::wstring label = SettingsSearchLabel(state, placement.hwnd);
        if (label.empty()) continue;
        const std::wstring section = SettingsSearchSection(state, placement);
        const std::wstring tab = SettingsSearchTab(state, placement.tab);
        std::wstring indexed = label + L" " + section + L" " + tab;
        const auto tooltip = state.tooltipTexts.find(placement.hwnd);
        if (tooltip != state.tooltipTexts.end()) indexed += L" " + tooltip->second;
        state.searchEntries.push_back(SettingsSearchEntry{
            placement.hwnd, placement.tab, section, std::move(label), LowerSettingsText(std::move(indexed))});
    }
}

std::wstring SettingsSearchResultLabel(const SettingsSearchEntry& entry) {
    if (entry.section.empty()) return entry.label;
    return entry.label + L" · " + entry.section;
}

void UpdateSettingsSearchResults(SettingsWindowState& state) {
    if (!state.searchEdit || !state.searchResults) return;
    const std::wstring query = LowerSettingsText(ControlText(state.searchEdit));
    state.searchMatches.clear();
    SendMessageW(state.searchResults, LB_RESETCONTENT, 0, 0);
    if (query.empty()) {
        SetControlText(state.searchCount, L"输入关键词搜索设置");
        LayoutSettingsControls(state);
        InvalidateRect(state.hwnd, nullptr, FALSE);
        return;
    }
    for (std::size_t index = 0; index < state.searchEntries.size(); ++index) {
        const SettingsSearchEntry& entry = state.searchEntries[index];
        bool collapsed = false;
        for (const ControlPlacement& placement : state.controls) {
            if (placement.hwnd == entry.target) {
                collapsed = placement.collapsed;
                break;
            }
        }
        if (collapsed) continue;
        if (entry.indexedText.find(query) == std::wstring::npos) continue;
        const std::wstring display = SettingsSearchResultLabel(entry);
        const LRESULT row = SendMessageW(state.searchResults, LB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(display.c_str()));
        if (row == LB_ERR || row == LB_ERRSPACE) continue;
        state.searchMatches.push_back(index);
    }
    if (state.searchMatches.empty()) {
        SetControlText(state.searchCount, L"无匹配设置");
    } else {
        SetControlText(state.searchCount, L"匹配 " +
            std::to_wstring(state.searchMatches.size()) + L" 项");
    }
    LayoutSettingsControls(state);
    InvalidateRect(state.hwnd, nullptr, FALSE);
}

void FocusSettingsSearchResult(SettingsWindowState& state, std::size_t matchIndex) {
    if (matchIndex >= state.searchMatches.size()) return;
    const std::size_t entryIndex = state.searchMatches[matchIndex];
    if (entryIndex >= state.searchEntries.size()) return;
    const SettingsSearchEntry& entry = state.searchEntries[entryIndex];
    for (const ControlPlacement& placement : state.controls) {
        if (placement.hwnd == entry.target && placement.collapsed) return;
    }
    SetSettingsTab(state, entry.tab);
    const auto placement = std::find_if(state.measuredControls.begin(), state.measuredControls.end(),
        [&](const ControlPlacement& item) { return item.hwnd == entry.target; });
    if (placement == state.measuredControls.end()) return;

    const int targetTop = ScaleForSettings(state, 16 + placement->y);
    const int topContent = ScaleForSettings(state, 16);
    ScrollSettingsTo(state, std::max(0, targetTop - topContent - ScaleForSettings(state, 48)));

    RECT client{};
    GetClientRect(state.hwnd, &client);
    const int logicalLeft = ScaleForSettings(state, placement->x);
    const int contentStart = ScaleForSettings(state, state.navigationWidthLogical + 16);
    const int contentWidth = std::max(1, static_cast<int>(client.right) -
        ScaleForSettings(state, state.navigationWidthLogical + 32));
    if (logicalLeft - state.scrollX < contentStart ||
        logicalLeft - state.scrollX >= contentStart + contentWidth) {
        ScrollSettingsHorizontalTo(state, logicalLeft - contentStart);
    }
    SetFocus(entry.target);
}

std::wstring EditorDisplayName(const std::wstring& executable) {
    if (executable.empty()) return L"未设置";
    std::filesystem::path path(executable);
    const std::wstring filename = LowerSettingsText(path.filename().wstring());
    if (filename == L"photoshop.exe") {
        const std::wstring folder = path.parent_path().filename().wstring();
        return folder.empty() ? L"Adobe Photoshop" : folder;
    }
    if (filename == L"lightroom.exe") {
        const std::wstring folder = path.parent_path().filename().wstring();
        return folder.empty() ? L"Adobe Lightroom Classic" : folder;
    }
    if (filename == L"illustrator.exe") {
        std::filesystem::path cursor = path.parent_path();
        for (int depth = 0; depth < 5 && !cursor.empty(); ++depth) {
            const std::wstring folder = cursor.filename().wstring();
            if (LowerSettingsText(folder).find(L"illustrator") != std::wstring::npos) {
                return folder;
            }
            cursor = cursor.parent_path();
        }
        return L"Adobe Illustrator";
    }
    const std::wstring stem = path.stem().wstring();
    return stem.empty() ? executable : stem;
}

void RefreshSettingsDynamicTextLayout(SettingsWindowState& state) {
    // Wrapped label heights depend on asynchronous status/editor text as well
    // as viewport size. Populate defers layout until all controls are ready.
    state.layoutDirty = true;
    if (!state.tabVisibilityInitialized) return;
    UpdateSettingsScrollInfo(state, true);
    InvalidateRect(state.hwnd, nullptr, TRUE);
}

void RefreshEditorDisplayControls(SettingsWindowState& state) {
    SetControlText(state.staticEditorPath, EditorDisplayName(state.edited.staticImageEditorExecutable));
    SetControlText(state.rawEditorPath, EditorDisplayName(state.edited.rawEditorExecutable));
    SetControlText(state.psdEditorPath, EditorDisplayName(state.edited.psdEditorExecutable));
    SetControlText(state.aiEditorPath, EditorDisplayName(state.edited.aiEditorExecutable));
    SetSettingsTooltip(state, state.staticEditorPath,
        state.edited.staticImageEditorExecutable.empty()
            ? L"未设置静态图片编辑器" : state.edited.staticImageEditorExecutable);
    SetSettingsTooltip(state, state.rawEditorPath,
        state.edited.rawEditorExecutable.empty()
            ? L"未设置 RAW 编辑器" : state.edited.rawEditorExecutable);
    SetSettingsTooltip(state, state.psdEditorPath,
        state.edited.psdEditorExecutable.empty()
            ? L"未设置 PSD/PSB 编辑器" : state.edited.psdEditorExecutable);
    SetSettingsTooltip(state, state.aiEditorPath,
        state.edited.aiEditorExecutable.empty()
            ? L"未设置 AI 编辑器" : state.edited.aiEditorExecutable);
    RefreshSettingsDynamicTextLayout(state);
}

bool ExistingExecutable(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void ApplyDetectedEditors(SettingsWindowState& state, const DetectedEditors& detected, bool showResult) {
    // Automatic detection repairs empty or stale paths only. A valid
    // user-selected executable remains authoritative.
    if (!detected.photoshop.empty()) {
        if (!ExistingExecutable(state.edited.staticImageEditorExecutable)) {
            state.edited.staticImageEditorExecutable = detected.photoshop;
        }
        if (!ExistingExecutable(state.edited.psdEditorExecutable)) {
            state.edited.psdEditorExecutable = detected.photoshop;
        }
    }
    if (!ExistingExecutable(state.edited.rawEditorExecutable)) {
        if (!detected.lightroom.empty()) state.edited.rawEditorExecutable = detected.lightroom;
        else if (!detected.photoshop.empty()) state.edited.rawEditorExecutable = detected.photoshop;
    }
    if (!detected.illustrator.empty() && !ExistingExecutable(state.edited.aiEditorExecutable)) {
        state.edited.aiEditorExecutable = detected.illustrator;
    }
    state.edited.editorAutoDetectionCompleted = true;
    if (state.hwnd && IsWindow(state.hwnd)) RefreshEditorDisplayControls(state);

    // Discovery is a cache result, not a Settings edit. Persist it even if the
    // dialog is immediately cancelled after the scan finishes.
    if (state.liveSettings) {
        AppSettings persisted = *state.liveSettings;
        if (!detected.photoshop.empty()) {
            if (!ExistingExecutable(persisted.staticImageEditorExecutable)) {
                persisted.staticImageEditorExecutable = detected.photoshop;
            }
            if (!ExistingExecutable(persisted.psdEditorExecutable)) {
                persisted.psdEditorExecutable = detected.photoshop;
            }
        }
        if (!ExistingExecutable(persisted.rawEditorExecutable)) {
            if (!detected.lightroom.empty()) persisted.rawEditorExecutable = detected.lightroom;
            else if (!detected.photoshop.empty()) persisted.rawEditorExecutable = detected.photoshop;
        }
        if (!detected.illustrator.empty() && !ExistingExecutable(persisted.aiEditorExecutable)) {
            persisted.aiEditorExecutable = detected.illustrator;
        }
        persisted.editorAutoDetectionCompleted = true;
        *state.liveSettings = persisted;
        SaveSettings(*state.liveSettings);
    }

    if (showResult && state.hwnd && IsWindow(state.hwnd)) {
        std::wstring found;
        if (!detected.photoshop.empty()) found += L"Photoshop";
        if (!detected.lightroom.empty())
            found += (found.empty() ? L"" : L"、") + std::wstring(L"Lightroom Classic");
        if (!detected.illustrator.empty())
            found += (found.empty() ? L"" : L"、") + std::wstring(L"Illustrator");
        const std::wstring messageText = found.empty()
            ? L"没有检测到常用 Adobe 编辑器，可手动选择。"
            : L"已检测到：" + found;
        ShowCenteredMessageBox(state.hwnd, messageText.c_str(), L"Qiewer", MB_OK | MB_ICONINFORMATION);
    }
}

bool ConsumePendingEditorDetection(SettingsWindowState& state, bool showResult) {
    std::optional<DetectedEditors> detected;
    const auto async = state.async;
    if (!async) return false;
    {
        std::lock_guard<std::mutex> lock(async->editorDetectionMutex);
        if (async->pendingDetectedEditors) {
        detected = std::move(async->pendingDetectedEditors);
            async->pendingDetectedEditors.reset();
        }
    }
    if (!detected) return false;
    ApplyDetectedEditors(state, *detected, showResult);
    return true;
}

void StopSettingsEditorDetection(SettingsWindowState& state, bool cancel, bool applyCompleted) {
    const auto async = state.async;
    if (!async) return;
    if (cancel) {
        async->editorDetectionCancel.store(true, std::memory_order_release);
        async->editorDetectionGeneration.fetch_add(1u, std::memory_order_acq_rel);
    }
    if (applyCompleted && !cancel) ConsumePendingEditorDetection(state, false);
    else if (cancel) {
        std::lock_guard<std::mutex> lock(async->editorDetectionMutex);
        async->pendingDetectedEditors.reset();
    }
    state.editorDetectionBusy = false;
    state.editorDetectionShowResult = false;
}

void StartSettingsEditorDetection(SettingsWindowState& state, bool showResult) {
    if (state.editorDetectionBusy || !state.hwnd || !state.async) return;
    const auto async = state.async;
    const std::uint64_t generation =
        async->editorDetectionGeneration.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    async->editorDetectionCancel.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(async->editorDetectionMutex);
        async->pendingDetectedEditors.reset();
    }
    state.editorDetectionBusy = true;
    state.editorDetectionShowResult = showResult;
    HWND button = GetDlgItem(state.hwnd, kIdDetectEditors);
    if (button) {
        EnableWindow(button, FALSE);
        SetWindowTextW(button, L"检测中…");
    }
    const HWND targetWindow = state.hwnd;
    const std::uint64_t token = state.windowToken;
    try {
        GlobalThreadPool().Submit([async, targetWindow, token, generation]() {
            PrepareCurrentThreadCrashDiagnostics();
            const auto shouldCancel = [async, generation]() {
                return async->editorDetectionCancel.load(std::memory_order_acquire) ||
                    async->editorDetectionGeneration.load(std::memory_order_acquire) != generation;
            };
            DetectedEditors detected = DetectInstalledEditors(shouldCancel);
            if (shouldCancel()) return;
            {
                std::lock_guard<std::mutex> lock(async->editorDetectionMutex);
                if (shouldCancel()) return;
                async->pendingDetectedEditors = std::move(detected);
            }
            if (!shouldCancel() && IsWindow(targetWindow)) {
                PostMessageW(targetWindow, kSettingsEditorsDetected,
                    static_cast<WPARAM>(token), 0);
            }
        }, TaskPriority::Background);
    } catch (...) {
        state.editorDetectionBusy = false;
        state.editorDetectionShowResult = false;
        async->editorDetectionCancel.store(true, std::memory_order_release);
        if (button) {
            EnableWindow(button, TRUE);
            SetWindowTextW(button, L"重新检测 Adobe 编辑器");
        }
    }
}

void ApplyThumbnailProviderStatus(SettingsWindowState& state,
    const ThumbnailProviderStatus& status, bool timedOut) {
    SetControlText(state.thumbnailStatus, ThumbnailProviderStatusText(status));
    std::wstring detail = ThumbnailProviderDetailText(status);
    if (timedOut && status.dllPresent && status.classRegistered) {
        if (!detail.empty()) detail += L"    ";
        detail += L"Provider 自检超时";
    } else if (status.providerChecked && !status.providerHealthy) {
        if (!detail.empty()) detail += L"    ";
        detail += L"Provider 生成测试失败";
    }
    SetControlText(state.thumbnailDetail,
        detail.empty() ? L"14 种格式的 Thumbnail Handler 均正常" : detail);
    RefreshSettingsDynamicTextLayout(state);
}

bool ConsumePendingThumbnailCheck(SettingsWindowState& state) {
    std::optional<ThumbnailProviderStatus> status;
    bool timedOut = false;
    const auto async = state.async;
    if (!async) return false;
    {
        std::lock_guard<std::mutex> lock(async->thumbnailCheckMutex);
        if (async->pendingThumbnailStatus) {
            status = std::move(async->pendingThumbnailStatus);
            async->pendingThumbnailStatus.reset();
            timedOut = async->pendingThumbnailCheckTimedOut;
            async->pendingThumbnailCheckTimedOut = false;
        }
    }
    if (!status) return false;
    ApplyThumbnailProviderStatus(state, *status, timedOut);
    return true;
}

void StopThumbnailProviderCheck(SettingsWindowState& state, bool cancel, bool applyCompleted) {
    const auto async = state.async;
    if (!async) return;
    if (cancel) {
        async->thumbnailCheckCancel.store(true, std::memory_order_release);
        async->thumbnailCheckGeneration.fetch_add(1u, std::memory_order_acq_rel);
    }
    if (applyCompleted && !cancel) ConsumePendingThumbnailCheck(state);
    else if (cancel) {
        std::lock_guard<std::mutex> lock(async->thumbnailCheckMutex);
        async->pendingThumbnailStatus.reset();
        async->pendingThumbnailCheckTimedOut = false;
    }
    state.thumbnailCheckBusy = false;
}

void StartThumbnailProviderCheck(SettingsWindowState& state) {
    if (!state.hwnd || !state.async) return;
    const auto async = state.async;
    if (state.thumbnailCheckBusy) StopThumbnailProviderCheck(state, true, false);
    const std::uint64_t generation =
        async->thumbnailCheckGeneration.fetch_add(1u, std::memory_order_acq_rel) + 1u;
    async->thumbnailCheckCancel.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(async->thumbnailCheckMutex);
        async->pendingThumbnailStatus.reset();
        async->pendingThumbnailCheckTimedOut = false;
    }
    state.thumbnailCheckBusy = true;
    SetControlText(state.thumbnailStatus, L"缩略图：正在检查…");
    SetControlText(state.thumbnailDetail, L"正在检查 Provider 与 14 种格式的接管状态…");
    RefreshSettingsDynamicTextLayout(state);
    const HWND targetWindow = state.hwnd;
    const std::uint64_t token = state.windowToken;
    try {
        GlobalThreadPool().Submit([async, targetWindow, token, generation]() {
            PrepareCurrentThreadCrashDiagnostics();
            const auto cancelled = [async, generation]() {
                return async->thumbnailCheckCancel.load(std::memory_order_acquire) ||
                    async->thumbnailCheckGeneration.load(std::memory_order_acquire) != generation;
            };
            ThumbnailProviderStatus status = QueryThumbnailProviderStatus(false);
            bool timedOut = false;
            if (status.dllPresent && status.classRegistered && status.versionMatches && !cancelled()) {
                status.providerChecked = true;
                status.providerHealthy = RunIsolatedThumbnailSelfCheck(
                    async->thumbnailCheckCancel, timedOut);
            }
            if (cancelled()) return;
            {
                std::lock_guard<std::mutex> lock(async->thumbnailCheckMutex);
                if (cancelled()) return;
                async->pendingThumbnailStatus = status;
                async->pendingThumbnailCheckTimedOut = timedOut;
            }
            if (!cancelled() && IsWindow(targetWindow)) {
                PostMessageW(targetWindow, kSettingsThumbnailCheckCompleted,
                    static_cast<WPARAM>(token), 0);
            }
        }, TaskPriority::Background);
    } catch (...) {
        state.thumbnailCheckBusy = false;
        async->thumbnailCheckCancel.store(true, std::memory_order_release);
        ApplyThumbnailProviderStatus(state, QueryThumbnailProviderStatus(false), false);
        AppendDiagnosticLog(L"THUMBNAIL_SELF_CHECK", L"failed to start background thread");
    }
}

void PopulateSettingsControls(SettingsWindowState& state) {
    SetControlText(state.jpegQuality, std::to_wstring(state.edited.cropJpegQuality));
    SetControlText(state.quickJpegQuality, std::to_wstring(state.edited.quickJpegQuality));
    SetControlText(state.quickPngQuality, std::to_wstring(state.edited.quickPngQuality));
    if (state.ocrEngine) SendMessageW(state.ocrEngine, CB_SETCURSEL,
        static_cast<WPARAM>(std::clamp(state.edited.ocrEngine, 0, 1)), 0);
    state.suppressOcrSecretEditTracking = true;
    SetControlText(state.ocrSecretId, state.edited.ocrSecretId);
    SetControlText(state.ocrSecretKey, state.edited.ocrSecretKey);
    state.suppressOcrSecretEditTracking = false;
    SyncOcrCredentialLayout(state, false);
    RefreshEditorDisplayControls(state);
    PopulateShortcutControls(state);
    RefreshSettingsHelpText(state);

    const auto setCheck = [](HWND control, bool checked) {
        SetSettingsSwitchChecked(control, checked);
    };
    setCheck(state.autoLoop, state.edited.sequenceAutoLoop);
    setCheck(state.preferRaster, state.edited.preferRasterCompanion);
    setCheck(state.rawJpegGroupBrowse, state.edited.rawJpegGroupBrowse);
    setCheck(state.openPreferredRawJpegMember, state.edited.openPreferredRawJpegMember);
    setCheck(state.overwriteOriginal, state.edited.overwriteOriginal);
    setCheck(state.saveOpaqueAsJpeg, state.edited.saveOpaqueAsJpeg);
    if (state.editDefaultSaveFormat) {
        SendMessageW(state.editDefaultSaveFormat, CB_SETCURSEL,
            static_cast<WPARAM>(std::clamp(state.edited.editDefaultSaveFormat, 0, kEditDefaultSaveFormatMax)), 0);
    }
    setCheck(state.autoFit, state.edited.autoFit);
    setCheck(state.startMaximized, state.edited.startMaximized);
    setCheck(state.openLastSessionOnStartup, state.edited.openLastSessionOnStartup);
    setCheck(state.toolbarShowOnStartup, state.edited.toolbarShowOnStartup);
    setCheck(state.toolbarAutoHideEnabled, state.edited.toolbarAutoHideEnabled);
    SetControlText(state.toolbarAutoHideSeconds, FormatAutoHideSeconds(state.edited.toolbarAutoHideSeconds));
    setCheck(state.rightMouseGestures, state.edited.rightMouseGestures);
    setCheck(state.showGestureResultHint, state.edited.showGestureResultHint);
    setCheck(state.preserveTemporaryGroup, state.edited.preserveTemporaryGroup);
    setCheck(state.compareDefaultSync, state.edited.compareDefaultSync);
    setCheck(state.rememberZoomMode, state.edited.rememberZoomMode);
    setCheck(state.confirmDelete, state.edited.confirmDelete);
    setCheck(state.autoRefreshExternalChanges, state.edited.autoRefreshExternalChanges);
    setCheck(state.uiAnimations, state.edited.uiAnimations);
    if (state.wheelBehavior) {
        SendMessageW(state.wheelBehavior, CB_SETCURSEL,
            static_cast<WPARAM>(std::clamp(state.edited.wheelBehavior, 0, 2)), 0);
    }
    EnableWindow(state.toolbarShowOnStartup, state.edited.toolbarAutoHideEnabled ? TRUE : FALSE);
    EnableWindow(state.toolbarAutoHideSecondsLabel,
        state.edited.toolbarAutoHideEnabled ? TRUE : FALSE);
    EnableWindow(state.toolbarAutoHideSeconds, state.edited.toolbarAutoHideEnabled ? TRUE : FALSE);
    EnableWindow(state.toolbarAutoHideSecondsUnit,
        state.edited.toolbarAutoHideEnabled ? TRUE : FALSE);
    EnableWindow(state.showGestureResultHint, state.edited.rightMouseGestures ? TRUE : FALSE);
    if (state.toolbarShowOnStartup) InvalidateRect(state.toolbarShowOnStartup, nullptr, TRUE);
    if (state.showGestureResultHint) InvalidateRect(state.showGestureResultHint, nullptr, TRUE);
    setCheck(state.showModeHelpButton, state.edited.showModeHelpButton);
    setCheck(state.autoSaveEdits, state.edited.autoSaveEdits);
    setCheck(state.replaceSourceAfterFormatChange, state.edited.replaceSourceAfterFormatChange);
    // Keep the persisted preference visible, but do not let the user enable a
    // post-conversion action that the current native recycle capability cannot
    // execute. The label and tooltip explain why this historical value is retained.
    const bool nativeRecycleAvailable = fasticc::OperationGate::NativeRecycleAvailable();
    SetWindowTextW(state.replaceSourceAfterFormatChange,
        nativeRecycleAvailable
            ? L"格式转换后回收原文件"
            : L"格式转换后回收原文件（当前不可用，原文件保留）");
    EnableWindow(state.replaceSourceAfterFormatChange,
        nativeRecycleAvailable ? TRUE : FALSE);
    for (std::size_t index = 0; index < state.associationGroupChecks.size(); ++index) {
        // 4.5.5 exposed every extension separately. When migrating an old
        // partially-selected group, keep the group enabled if any of its formats
        // were enabled; the simplified UI now deliberately manages the group as
        // one unit.
        setCheck(state.associationGroupChecks[index],
            (state.edited.associationExtensionMask &
                AssociationGroupMask(static_cast<AssociationGroup>(index))) != 0);
    }
    // The provider query is intentionally owned by StartThumbnailProviderCheck.
    // Running the same registry walk here blocks the settings owner thread just
    // before the first paint; the controls already carry the checking state and
    // the background result will update both fields when it completes.
}

void ReadSettingsControls(SettingsWindowState& state) {
    state.edited.cropJpegQuality = static_cast<int>(ParseLong(state.jpegQuality, 95, 60, 100));
    state.edited.quickJpegQuality = static_cast<int>(ParseLong(state.quickJpegQuality, 90, 1, 100));
    state.edited.quickPngQuality = static_cast<int>(ParseLong(state.quickPngQuality, 90, 1, 100));
    if (state.ocrEngine) {
        const LRESULT selected = SendMessageW(state.ocrEngine, CB_GETCURSEL, 0, 0);
        state.edited.ocrEngine = selected == CB_ERR ? 0 : std::clamp(static_cast<int>(selected), 0, 1);
    }
    state.edited.ocrSecretId = ControlText(state.ocrSecretId);
    state.edited.ocrSecretKey = ControlText(state.ocrSecretKey);
    ReadShortcutControls(state);
    // Editor controls display friendly application names. The authoritative
    // executable paths live in state.edited and are updated only by the picker or
    // asynchronous detector.
    const auto isChecked = [](HWND control, bool fallback) {
        return SettingsSwitchChecked(control, fallback);
    };
    state.edited.sequenceAutoLoop = isChecked(state.autoLoop, true);
    state.edited.preferRasterCompanion = isChecked(state.preferRaster, true);
    state.edited.rawJpegGroupBrowse = isChecked(state.rawJpegGroupBrowse, false);
    state.edited.openPreferredRawJpegMember = isChecked(state.openPreferredRawJpegMember, true);
    state.edited.overwriteOriginal = isChecked(state.overwriteOriginal, true);
    state.edited.saveOpaqueAsJpeg = isChecked(state.saveOpaqueAsJpeg, true);
    if (state.editDefaultSaveFormat) {
        const LRESULT selected = SendMessageW(state.editDefaultSaveFormat, CB_GETCURSEL, 0, 0);
        state.edited.editDefaultSaveFormat = selected == CB_ERR
            ? 0 : std::clamp(static_cast<int>(selected), 0, kEditDefaultSaveFormatMax);
    }
    state.edited.showModeHelpButton = isChecked(state.showModeHelpButton, true);
    state.edited.autoFit = isChecked(state.autoFit, true);
    state.edited.startMaximized = isChecked(state.startMaximized, true);
    state.edited.openLastSessionOnStartup = isChecked(state.openLastSessionOnStartup, false);
    state.edited.toolbarShowOnStartup = isChecked(state.toolbarShowOnStartup, state.edited.toolbarShowOnStartup);
    state.edited.toolbarAutoHideEnabled = isChecked(state.toolbarAutoHideEnabled, true);
    state.edited.toolbarAutoHideSeconds = ParseAutoHideSeconds(
        state.toolbarAutoHideSeconds, state.edited.toolbarAutoHideSeconds, 0.1, 10.0);
    // Persist/display hundredths so saved delays such as 0.25 stay exact.
    state.edited.toolbarAutoHideSeconds = std::round(state.edited.toolbarAutoHideSeconds * 100.0) / 100.0;
    state.edited.rightMouseGestures = isChecked(state.rightMouseGestures, true);
    state.edited.showGestureResultHint = isChecked(state.showGestureResultHint, true);
    state.edited.preserveTemporaryGroup = isChecked(state.preserveTemporaryGroup, true);
    state.edited.compareDefaultSync = isChecked(state.compareDefaultSync, true);
    state.edited.rememberZoomMode = isChecked(state.rememberZoomMode, false);
    state.edited.confirmDelete = isChecked(state.confirmDelete, state.edited.confirmDelete);
    state.edited.autoRefreshExternalChanges = isChecked(state.autoRefreshExternalChanges, true);
    state.edited.uiAnimations = isChecked(state.uiAnimations, true);
    if (state.wheelBehavior) {
        const LRESULT selected = SendMessageW(state.wheelBehavior, CB_GETCURSEL, 0, 0);
        state.edited.wheelBehavior = selected == CB_ERR ? 0 : std::clamp(static_cast<int>(selected), 0, 2);
    }
    state.edited.autoSaveEdits = isChecked(state.autoSaveEdits, false);
    // A disabled control must not normalize or discard the user's historical
    // value. It becomes writable again only when the shared capability source
    // reports that native recycle is available.
    if (fasticc::OperationGate::NativeRecycleAvailable()) {
        state.edited.replaceSourceAfterFormatChange = isChecked(
            state.replaceSourceAfterFormatChange, false);
    }
    state.edited.associationExtensionMask = AssociationMaskFromGroupChecks(
        state.associationGroupChecks, state.edited.associationExtensionMask);

    // Stable advanced defaults. These are deliberately not exposed in the UI.
    // Toolbar rotation has its own immediate-persistence policy in ViewerApp;
    // the legacy RotateAutoSave setting remains load/save compatible only.
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<SettingsWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<SettingsWindowState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        state->hwnd = hwnd;
    }
    if (!state) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    switch (message) {
        case WM_CREATE: {
            state->dpi = GetDpiForWindow(hwnd);
            if (state->dpi == 0) state->dpi = 96;
            state->windowToken = gSettingsWindowToken.fetch_add(1u);
            RecreateSettingsFont(*state);
            state->background = CreateSolidBrush(SettingsColor(UiPalette::kSurfacePanel));
            state->cardBackground = CreateSolidBrush(SettingsColor(UiPalette::kSurfaceCard));
            state->fieldBackground = CreateSolidBrush(SettingsColor(UiPalette::kQuietControlFill));

            state->creationTab = -2;
            const wchar_t* tabLabels[] = {
                L"常用", L"浏览", L"编辑与 OCR", L"文件与系统", L"快捷键", L"帮助"
            };
            for (std::size_t index = 0; index < state->tabs.size(); ++index) {
                state->tabs[index] = AddControl(*state, L"BUTTON", tabLabels[index],
                    WS_TABSTOP | BS_OWNERDRAW, 0, 16, 16 + static_cast<int>(index) * 44, 136, 38,
                    kSettingsTabIds[index]);
            }
            state->tabSeparator = AddControl(*state, L"STATIC", L"", SS_OWNERDRAW,
                0, 164, 16, 1, 500, 0);

            state->tooltipWindow = CreateWindowExW(
                WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                hwnd, nullptr, state->instance, nullptr);
            if (state->tooltipWindow) {
                ApplySettingsTooltipStyle(*state);
                SendMessageW(state->tooltipWindow, TTM_SETDELAYTIME, TTDT_INITIAL, fasticc::UiTooltipStyle::hoverDelayMs);
                SendMessageW(state->tooltipWindow, TTM_SETDELAYTIME, TTDT_RESHOW, fasticc::UiTooltipStyle::hoverDelayMs);
            }

            // Section 0: 常用 (General)
            state->creationTab = kSettingsGeneralTab;
            AddSectionCard(*state, L"启动与窗口", 184, 12, 696, 106, kSettingsGeneralTab);
            state->startMaximized = AddSwitchControl(*state, L"启动时最大化", 200, 40, 300, kIdStartMaximized);
            state->openLastSessionOnStartup = AddSwitchControl(
                *state, L"空启动时打开上次图片", 536, 40, 300, kIdOpenLastSessionOnStartup);
            state->uiAnimations = AddSwitchControl(
                *state, L"界面动画", 200, 74, 300, kIdUiAnimations);

            AddSectionCard(*state, L"保存与删除习惯", 184, 130, 696, 174, kSettingsGeneralTab);
            state->overwriteOriginal = AddSwitchControl(
                *state, L"保存时默认覆盖，不再询问", 200, 158, 300, kIdOverwriteOriginal);
            state->autoSaveEdits = AddSwitchControl(
                *state, L"切换图片时自动保存未保存编辑", 536, 158, 300, kIdAutoSaveEdits);
            state->confirmDelete = AddSwitchControl(
                *state, L"删除前确认", 200, 192, 300, kIdConfirmDelete);
            state->replaceSourceAfterFormatChange = AddSwitchControl(
                *state, L"格式转换后回收原文件", 536, 192, 300, kIdReplaceSourceAfterFormatChange);
            state->saveOpaqueAsJpeg = AddSwitchControl(
                *state, L"无透明信息时默认保存为 JPG", 200, 226, 300, kIdSaveOpaqueAsJpeg);
            state->editDefaultSaveFormatLabel = AddControl(
                *state, L"STATIC", L"编辑副本默认格式", SS_LEFT | SS_CENTERIMAGE,
                0, 200, 260, 124, 28, 0);
            state->editDefaultSaveFormat = AddControl(
                *state, WC_COMBOBOXW, L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                WS_EX_STATICEDGE, 332, 260, 260, 180, kIdEditDefaultSaveFormat);
            SendMessageW(state->editDefaultSaveFormat, CB_ADDSTRING, 0,
                reinterpret_cast<LPARAM>(L"自动（跟随透明/原格式规则）"));
            for (const auto& info : kSaveCopyFormats) {
                SendMessageW(state->editDefaultSaveFormat, CB_ADDSTRING, 0,
                    reinterpret_cast<LPARAM>(info.label));
            }

            // Section 1: 浏览 (Viewing)
            state->creationTab = kSettingsViewingTab;
            AddSectionCard(*state, L"浏览与显示", 184, 12, 696, 66, kSettingsViewingTab);
            state->autoFit = AddSwitchControl(*state, L"自动适应画布", 200, 40, 300, kIdAutoFit);
            state->rememberZoomMode = AddSwitchControl(
                *state, L"切图时记住缩放模式", 536, 40, 300, kIdRememberZoomMode);

            AddSectionCard(*state, L"工具栏", 184, 90, 696, 102, kSettingsViewingTab);
            state->showModeHelpButton = AddSwitchControl(
                *state, L"显示操作帮助按钮", 200, 118, 300, kIdShowModeHelpButton);
            state->toolbarShowOnStartup = AddSwitchControl(
                *state, L"启动时显示工具栏", 200, 152, 300, kIdToolbarShowOnStartup);
            state->toolbarAutoHideEnabled = AddSwitchControl(
                *state, L"自动收回工具栏", 536, 118, 300, kIdToolbarAutoHideEnabled);
            state->toolbarAutoHideSecondsLabel = AddControl(
                *state, L"STATIC", L"收回延时", SS_LEFT | SS_CENTERIMAGE, 0,
                536, 152, 88, 28, 0);
            state->toolbarAutoHideSeconds = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_RIGHT | ES_AUTOHSCROLL, 0,
                630, 152, 54, 28, kIdToolbarAutoHideSeconds);
            if (state->toolbarAutoHideSeconds) {
                auto* st = state;
                numeric_scrub::NumericScrubCallbacks cb;
                cb.unfocusTarget = st->hwnd;
                cb.forwardWheelToParent = true;
                cb.canInteract = [st] {
                    return st->toolbarAutoHideSeconds && IsWindowEnabled(st->toolbarAutoHideSeconds) != FALSE;
                };
                cb.getSpec = [] {
                    numeric_scrub::NumericScrubStepSpec spec{};
                    spec.minValue = 0.1;
                    spec.maxValue = 10.0;
                    spec.defaultValue = 1.5;
                    spec.normalStep = 0.1;
                    spec.normalPixelsPerStepDip = 4.0;
                    spec.shiftStep = 0.5;
                    spec.shiftPixelsPerStepDip = 12.0;
                    spec.ctrlStep = 0.05;
                    spec.ctrlPixelsPerStepDip = 10.0;
                    return spec;
                };
                cb.getValue = [st] {
                    return ParseAutoHideSeconds(st->toolbarAutoHideSeconds, st->edited.toolbarAutoHideSeconds, 0.1, 10.0);
                };
                const auto applySeconds = [st](double val) {
                    const double clamped = std::clamp(std::round(val * 100.0) / 100.0, 0.1, 10.0);
                    SetControlText(st->toolbarAutoHideSeconds, FormatAutoHideSeconds(clamped));
                    RedrawWindow(st->toolbarAutoHideSeconds, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
                };
                cb.onScrubValue = [applySeconds](double val, numeric_scrub::ScrubModifier) { applySeconds(val); };
                cb.onEndScrub = [applySeconds](bool commit, bool changed, double startValue) {
                    if (!commit && changed) applySeconds(startValue);
                };
                cb.onReset = [applySeconds] { applySeconds(1.5); };
                numeric_scrub::AttachNumericScrubEdit(state->toolbarAutoHideSeconds, std::move(cb));
            }
            state->toolbarAutoHideSecondsUnit = AddControl(
                *state, L"STATIC", L"秒", SS_CENTER | SS_CENTERIMAGE, 0,
                690, 152, 30, 28, 0);

            AddSectionCard(*state, L"交互与对比", 184, 204, 696, 142, kSettingsViewingTab);
            state->rightMouseGestures = AddSwitchControl(
                *state, L"启用右键手势", 200, 232, 300, kIdRightMouseGestures);
            state->showGestureResultHint = AddSwitchControl(
                *state, L"显示手势结果提示", 536, 232, 300, kIdShowGestureResultHint);
            state->compareDefaultSync = AddSwitchControl(
                *state, L"对比默认同步缩放与移动", 200, 266, 300, kIdCompareDefaultSync);
            state->wheelLabel = AddControl(*state, L"STATIC", L"鼠标滚轮", SS_LEFT | SS_CENTERIMAGE,
                0, 200, 302, 96, 28, 0);
            state->wheelBehavior = AddControl(*state, WC_COMBOBOXW, L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, WS_EX_STATICEDGE,
                300, 302, 258, 160, kIdWheelBehavior);
            SendMessageW(state->wheelBehavior, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"缩放（默认）"));
            SendMessageW(state->wheelBehavior, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"上一张 / 下一张"));
            SendMessageW(state->wheelBehavior, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"长图滚动"));

            AddSectionCard(*state, L"播放与序列", 184, 358, 696, 66, kSettingsViewingTab);
            state->autoLoop = AddSwitchControl(
                *state, L"序列结束后自动循环", 200, 386, 300, kIdAutoLoop);

            AddSectionCard(*state, L"选片篮", 184, 436, 696, 66, kSettingsViewingTab);
            state->preserveTemporaryGroup = AddSwitchControl(
                *state, L"退出后保留选片篮", 200, 462, 300, kIdPreserveTemporaryGroup);
            state->clearTemporaryGroup = AddControl(*state, L"BUTTON", L"清空选片篮",
                WS_TABSTOP | BS_PUSHBUTTON, 0, 536, 462, 154, 28, kIdClearTemporaryGroup);

            // Section 2: 编辑与 OCR (EditingOcr)
            state->creationTab = kSettingsEditingOcrTab;
            AddSectionCard(*state, L"保存与压缩质量", 184, 12, 696, 94, kSettingsEditingOcrTab);
            HWND jpegLabel = AddControl(*state, L"STATIC", L"JPEG 保存质量", SS_LEFT | SS_CENTERIMAGE,
                0, 200, 40, 100, 28, 0);
            state->jpegQuality = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_NUMBER | ES_RIGHT, 0,
                310, 40, 60, 28, kIdJpegQuality);
            HWND quickJpegLabel = AddControl(*state, L"STATIC", L"JPG 快速压缩", SS_LEFT | SS_CENTERIMAGE,
                0, 394, 40, 104, 28, 0);
            state->quickJpegQuality = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_NUMBER | ES_RIGHT, 0,
                506, 40, 60, 28, kIdQuickJpegQuality);
            HWND quickPngLabel = AddControl(*state, L"STATIC", L"PNG 快速压缩", SS_LEFT | SS_CENTERIMAGE,
                0, 594, 40, 104, 28, 0);
            state->quickPngQuality = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_NUMBER | ES_RIGHT, 0,
                706, 40, 60, 28, kIdQuickPngQuality);
            {
                auto* st = state;
                const auto attachQualityScrub = [st](HWND edit, int minVal, int maxVal, int defVal) {
                    if (!edit) return;
                    numeric_scrub::NumericScrubCallbacks cb;
                    cb.unfocusTarget = st->hwnd;
                    cb.forwardWheelToParent = true;
                    cb.canInteract = [edit] { return IsWindowEnabled(edit) != FALSE; };
                    cb.getSpec = [minVal, maxVal, defVal] {
                        numeric_scrub::NumericScrubStepSpec spec{};
                        spec.minValue = static_cast<double>(minVal);
                        spec.maxValue = static_cast<double>(maxVal);
                        spec.defaultValue = static_cast<double>(defVal);
                        spec.normalStep = 1.0;
                        spec.normalPixelsPerStepDip = 4.0;
                        spec.shiftStep = 5.0;
                        spec.shiftPixelsPerStepDip = 12.0;
                        spec.ctrlStep = 1.0;
                        spec.ctrlPixelsPerStepDip = 12.0;
                        return spec;
                    };
                    cb.getValue = [edit, minVal, maxVal, defVal] {
                        return static_cast<double>(ParseLong(edit, defVal, minVal, maxVal));
                    };
                    const auto applyQ = [edit, minVal, maxVal](int q) {
                        const int clamped = std::clamp(q, minVal, maxVal);
                        SetControlText(edit, std::to_wstring(clamped));
                        RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
                    };
                    cb.onScrubValue = [applyQ](double val, numeric_scrub::ScrubModifier) {
                        applyQ(static_cast<int>(std::lround(val)));
                    };
                    cb.onEndScrub = [applyQ](bool commit, bool changed, double startValue) {
                        if (!commit && changed) applyQ(static_cast<int>(std::lround(startValue)));
                    };
                    cb.onReset = [applyQ, defVal] { applyQ(defVal); };
                    numeric_scrub::AttachNumericScrubEdit(edit, std::move(cb));
                };
                attachQualityScrub(state->jpegQuality, 60, 100, 95);
                attachQualityScrub(state->quickJpegQuality, 1, 100, 90);
                attachQualityScrub(state->quickPngQuality, 1, 100, 90);
            }
            state->qualityPairs = {{
                {jpegLabel, state->jpegQuality},
                {quickJpegLabel, state->quickJpegQuality},
                {quickPngLabel, state->quickPngQuality},
            }};
            state->qualityRangeHint = AddControl(*state, L"STATIC",
                L"有效范围：JPEG 保存 60–100，JPG / PNG 快速压缩 1–100。",
                SS_LEFT | SS_CENTERIMAGE, 0, 200, 74, 650, 22, 0);

            AddSectionCard(*state, L"外部编辑", 184, 118, 696, 218, kSettingsEditingOcrTab);
            state->autoRefreshExternalChanges = AddSwitchControl(
                *state, L"外部修改后自动刷新", 200, 146, 300, kIdAutoRefreshExternalChanges);
            HWND staticLabel = AddControl(*state, L"STATIC", L"静态图片", SS_LEFT | SS_CENTERIMAGE, 0, 200, 182, 86, 27, 0);
            state->staticEditorPath = AddControl(*state, L"STATIC", L"未设置",
                SS_LEFT | SS_CENTERIMAGE, WS_EX_STATICEDGE,
                290, 180, 486, 27, kIdStaticEditorPath);
            HWND staticBrowse = AddControl(*state, L"BUTTON", L"更换…", WS_TABSTOP | BS_PUSHBUTTON,
                0, 782, 180, 86, 27, kIdBrowseStaticEditor);
            HWND rawLabel = AddControl(*state, L"STATIC", L"RAW", SS_LEFT | SS_CENTERIMAGE, 0, 200, 214, 86, 27, 0);
            state->rawEditorPath = AddControl(*state, L"STATIC", L"未设置",
                SS_LEFT | SS_CENTERIMAGE, WS_EX_STATICEDGE,
                290, 212, 486, 27, kIdRawEditorPath);
            HWND rawBrowse = AddControl(*state, L"BUTTON", L"更换…", WS_TABSTOP | BS_PUSHBUTTON,
                0, 782, 212, 86, 27, kIdBrowseRawEditor);
            HWND psdLabel = AddControl(*state, L"STATIC", L"PSD / PSB", SS_LEFT | SS_CENTERIMAGE, 0, 200, 246, 86, 27, 0);
            state->psdEditorPath = AddControl(*state, L"STATIC", L"未设置",
                SS_LEFT | SS_CENTERIMAGE, WS_EX_STATICEDGE,
                290, 244, 486, 27, kIdPsdEditorPath);
            HWND psdBrowse = AddControl(*state, L"BUTTON", L"更换…", WS_TABSTOP | BS_PUSHBUTTON,
                0, 782, 244, 86, 27, kIdBrowsePsdEditor);
            HWND aiLabel = AddControl(*state, L"STATIC", L"AI", SS_LEFT | SS_CENTERIMAGE, 0, 200, 278, 86, 27, 0);
            state->aiEditorPath = AddControl(*state, L"STATIC", L"未设置",
                SS_LEFT | SS_CENTERIMAGE, WS_EX_STATICEDGE,
                290, 276, 486, 27, kIdAiEditorPath);
            HWND aiBrowse = AddControl(*state, L"BUTTON", L"更换…", WS_TABSTOP | BS_PUSHBUTTON,
                0, 782, 276, 86, 27, kIdBrowseAiEditor);
            state->editorRows = {{
                {staticLabel, state->staticEditorPath, staticBrowse},
                {rawLabel, state->rawEditorPath, rawBrowse},
                {psdLabel, state->psdEditorPath, psdBrowse},
                {aiLabel, state->aiEditorPath, aiBrowse},
            }};
            HWND detectEditors = AddControl(*state, L"BUTTON", L"重新检测 Adobe 编辑器",
                WS_TABSTOP | BS_PUSHBUTTON, 0, 652, 308, 216, 25, kIdDetectEditors);
            state->detectEditorsButton = detectEditors;

            AddSectionCard(*state, L"OCR", 184, 348, 696, 178, kSettingsEditingOcrTab);
            state->ocrEngineLabel = AddControl(*state, L"STATIC", L"识别引擎", SS_LEFT | SS_CENTERIMAGE,
                0, 204, 376, 90, 28, 0);
            state->ocrEngine = AddControl(*state, WC_COMBOBOXW, L"",
                WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, WS_EX_STATICEDGE,
                304, 376, 260, 100, kIdOcrEngine);
            SendMessageW(state->ocrEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Windows 本地（默认）"));
            SendMessageW(state->ocrEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"腾讯云"));
            state->ocrSecretIdLabel = AddControl(*state, L"STATIC", L"SecretId", SS_LEFT | SS_CENTERIMAGE,
                0, 204, 418, 90, 28, 0);
            state->ocrSecretId = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_STATICEDGE,
                304, 416, 564, 29, kIdOcrSecretId);
            state->ocrSecretKeyLabel = AddControl(*state, L"STATIC", L"SecretKey", SS_LEFT | SS_CENTERIMAGE,
                0, 204, 460, 90, 28, 0);
            state->ocrSecretKey = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, WS_EX_STATICEDGE,
                304, 458, 564, 29, kIdOcrSecretKey);
            state->ocrLocalHint = AddControl(*state, L"STATIC",
                L"Windows 本地模式的识别计算在本机完成，不需要把图像发送到腾讯云；切换为“腾讯云”后可配置密钥。",
                SS_LEFT, 0, 204, 492, 650, 22, 0);

            // Section 3: 文件与系统 (FilesSystem)
            state->creationTab = kSettingsFilesSystemTab;
            AddSectionCard(*state, L"打开与 RAW", 184, 12, 696, 106, kSettingsFilesSystemTab);
            state->openPreferredRawJpegMember = AddSwitchControl(
                *state, L"打开 RAW / JPG 时自动选用成组预览", 200, 76, 320, kIdOpenPreferredRawJpegMember);
            state->preferRaster = AddSwitchControl(
                *state, L"RAW 有同名成片时优先显示成片", 200, 40, 300, kIdPreferRaster);
            state->rawJpegGroupBrowse = AddSwitchControl(
                *state, L"RAW + JPG 成组浏览", 536, 40, 300, kIdRawJpegGroupBrowse);

            AddSectionCard(*state, L"文件关联格式 — PSD / AI 默认不关联", 184, 130, 696, 134, kSettingsFilesSystemTab);
            constexpr std::array<int, 3> kAssociationColX{200, 444, 688};
            for (std::size_t index = 0; index < state->associationGroupChecks.size(); ++index) {
                const int col = static_cast<int>(index % 3u);
                const int row = static_cast<int>(index / 3u);
                state->associationGroupChecks[index] = AddSwitchControl(
                    *state, AssociationGroupLabel(static_cast<AssociationGroup>(index)).data(),
                    kAssociationColX[col], 158 + row * 36, 180,
                    kIdAssociationGroupBase + static_cast<UINT>(index));
            }
            HWND registerButton = AddControl(*state, L"BUTTON", L"注册到“打开方式”",
                WS_TABSTOP | BS_PUSHBUTTON, 0, 688, 194, 180, 30, kIdRegister);
            state->registerButton = registerButton;

            AddSectionCard(*state, L"资源管理器缩略图 — 与文件关联完全独立", 184, 276, 696, 150, kSettingsFilesSystemTab);
            AddLabel(*state, L"接管范围：PSD / PSB / AI / PDF / GIF / EXR / HDR/PIC / TGA / PXR / IFF / EPS / SVG / JPG / TIFF",
                200, 300, 668);
            state->thumbnailStatus = AddControl(*state, L"STATIC", L"缩略图：正在检查…",
                SS_LEFT | SS_CENTERIMAGE, 0, 200, 325, 668, 24, kIdThumbnailStatus);
            state->thumbnailDetail = AddControl(*state, L"STATIC", L"",
                SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0, 200, 350, 668, 24, 0);
            AddControl(*state, L"BUTTON", L"重新接管全部缩略图", WS_TABSTOP | BS_PUSHBUTTON,
                0, 200, 383, 184, 28, kIdThumbnailRepair);
            AddControl(*state, L"BUTTON", L"刷新资源管理器", WS_TABSTOP | BS_PUSHBUTTON,
                0, 396, 383, 126, 28, kIdThumbnailRefresh);

            AddSectionCard(*state, L"系统", 184, 438, 696, 84, kSettingsFilesSystemTab);
            AddControl(*state, L"BUTTON", L"移除打开方式", WS_TABSTOP | BS_PUSHBUTTON,
                0, 200, 466, 126, 28, kIdUnregister);
            AddControl(*state, L"BUTTON", L"设置默认应用…", WS_TABSTOP | BS_PUSHBUTTON,
                0, 338, 466, 142, 28, kIdDefaultApps);
            HWND clearCache = AddControl(*state, L"BUTTON", L"清空浏览缓存",
                WS_TABSTOP | BS_PUSHBUTTON, 0, 492, 466, 138, 28, kIdClearCache);

            // Section 4: 快捷键 (Shortcuts) — 分组卡片 + 双列「左功能、右快捷键框」
            state->creationTab = kSettingsShortcutTab;
            struct ShortcutCardSpec {
                ShortcutGroup group;
                const wchar_t* title;
                bool hasHeaderBar;
            };
            constexpr std::array<ShortcutCardSpec, 4> kShortcutCards = {{
                {ShortcutGroup::FileAndEdit, L"快捷键 · 文件与编辑", true},
                {ShortcutGroup::ViewAndNav, L"快捷键 · 浏览与缩放", false},
                {ShortcutGroup::PanelsAndTools, L"快捷键 · 面板、工具与播放", false},
                {ShortcutGroup::ModeSpecific, L"快捷键 · 模式专属", false},
            }};
            int nextShortcutCardY = 12;
            for (const auto& cardSpec : kShortcutCards) {
                std::vector<std::size_t> groupIndices;
                for (std::size_t index = 0; index < kShortcutDefinitions.size(); ++index) {
                    if (kShortcutDefinitions[index].group == cardSpec.group) {
                        groupIndices.push_back(index);
                    }
                }
                const int rows = static_cast<int>((groupIndices.size() + 1u) / 2u);
                const int headerExtra = cardSpec.hasHeaderBar ? 38 : 0;
                const int cardHeight = 42 + headerExtra + rows * 36 + 6;
                AddSectionCard(*state, cardSpec.title, 184, nextShortcutCardY, 696, cardHeight, kSettingsShortcutTab);
                if (cardSpec.hasHeaderBar) {
                    state->shortcutStatusLabel = AddControl(*state, L"STATIC",
                        L"点击右侧框并按下新组合即可修改；Backspace 清空可选项，Esc 取消录入。",
                        SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0,
                        200, nextShortcutCardY + 38, 506, 28, kIdShortcutStatus);
                    state->shortcutResetButton = AddControl(*state, L"BUTTON", L"恢复默认快捷键",
                        WS_TABSTOP | BS_PUSHBUTTON, 0,
                        720, nextShortcutCardY + 38, 148, 28, kIdShortcutReset);
                }
                const int gridTop = nextShortcutCardY + 38 + headerExtra;
                for (std::size_t pos = 0; pos < groupIndices.size(); ++pos) {
                    const std::size_t idx = groupIndices[pos];
                    const int col = static_cast<int>(pos % 2u);
                    const int row = static_cast<int>(pos / 2u);
                    const int cellX = (col == 0) ? 200 : 544;
                    const int rowY = gridTop + row * 36;
                    state->shortcutRowLabels[idx] = AddControl(*state, L"STATIC", kShortcutLabels[idx],
                        SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0, cellX, rowY, 174, 28, 0);
                    state->shortcutControls[idx] = AddControl(*state, HOTKEY_CLASSW, L"",
                        WS_TABSTOP, 0, cellX + 178, rowY, 146, 28,
                        kIdShortcutBase + static_cast<UINT>(idx));
                }
                nextShortcutCardY += cardHeight + 12;
            }

            AddSectionCard(*state, L"固定安全键与手势说明", 184, nextShortcutCardY, 696, 118, kSettingsShortcutTab);
            state->shortcutSafetyText = AddControl(*state, L"STATIC",
                L"• 保留键：Esc（取消/退出）、Enter（确认）、Tab（切换焦点）、Alt+F4（关闭窗口）始终保留，不可覆盖。\n"
                L"• 辅助键：裁剪旋转按住 Shift 吸附 15°；裁剪框外 Ctrl+滚轮 切换比例；自动优化按住 Space 临时查看原图。\n"
                L"• 鼠标：右键手势支持水平拖进入对比、画圈快速打码与竖直拖调对比度；3D 视口左键旋转、中键平移、Ctrl+滚轮调焦。",
                SS_LEFT, 0, 200, nextShortcutCardY + 34, 668, 74, 0);

            // Section 5: 帮助 (Help)
            state->creationTab = kSettingsHelpTab;
            AddSectionCard(*state, L"使用帮助 · Qiewer " QIEWER_VERSION_WIDE, 184, 12, 696, 520, kSettingsHelpTab);
            for (std::size_t index = 0; index < kHelpSectionHeadings.size(); ++index) {
                HWND button = AddControl(*state, L"BUTTON", kHelpSectionHeadings[index],
                    WS_TABSTOP | BS_PUSHBUTTON, 0,
                    196, 40 + static_cast<int>(index) * 43, 140, 35,
                    kIdHelpNavBase + static_cast<UINT>(index));
                state->helpNavButtons[index] = button;
            }
            static HMODULE richEditModule = LoadLibraryW(L"Msftedit.dll");
            const wchar_t* helpClass = richEditModule ? L"RICHEDIT50W" : L"EDIT";
            const std::wstring initialHelpText = BuildSettingsHelpText(state->edited);
            state->helpText = AddControl(*state, helpClass, initialHelpText.c_str(),
                ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL | WS_VSCROLL,
                WS_EX_STATICEDGE, 348, 40, 520, 474, 0);
            CacheHelpSectionOffsets(*state);
            if (state->helpText && richEditModule) {
                ApplyHelpTextFormatting(*state);
                const LRESULT eventMask = SendMessageW(state->helpText, EM_GETEVENTMASK, 0, 0);
                SendMessageW(state->helpText, EM_SETEVENTMASK, 0,
                    static_cast<LPARAM>(eventMask | ENM_SCROLL));
            }

            // Opaque fixed chrome masks scrolling content on short displays.
            state->creationTab = -4;
            state->headerBackdrop = AddControl(*state, L"STATIC", L"",
                SS_LEFT, 0, 0, 0, 164, 500, 0);
            state->contentHeaderBackdrop = AddControl(*state, L"STATIC", L"",
                SS_LEFT, 0, 0, 0, 912, 12, 0);
            state->footerBackdrop = AddControl(*state, L"STATIC", L"",
                SS_LEFT, 0, 0, 642, 912, 58, 0);
            for (HWND backdrop : {state->headerBackdrop, state->contentHeaderBackdrop,
                                  state->footerBackdrop}) {
                if (!backdrop) continue;
                const LONG_PTR style = GetWindowLongPtrW(backdrop, GWL_STYLE);
                SetWindowLongPtrW(backdrop, GWL_STYLE, style | WS_CLIPSIBLINGS);
            }

            // Settings search lives in the fixed navigation rail.  The result
            // list is an independent projection; it never hides or filters
            // the existing setting controls.
            state->creationTab = -2;
            state->searchEdit = AddControl(*state, L"EDIT", L"",
                WS_TABSTOP | ES_AUTOHSCROLL, 0, 16, 0, 136, 26, kIdSettingsSearch);
            state->searchCount = AddControl(*state, L"STATIC", L"输入关键词搜索设置",
                SS_LEFT | SS_CENTERIMAGE, 0, 16, 0, 136, 22, kIdSettingsSearchCount);
            state->searchClear = AddControl(*state, L"BUTTON", L"清空",
                WS_TABSTOP | BS_PUSHBUTTON, 0, 16, 0, 136, 24, kIdSettingsSearchClear);
            state->searchResults = AddControl(*state, L"LISTBOX", L"",
                WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                WS_EX_CLIENTEDGE, 16, 0, 136, 180, kIdSettingsSearchResults);
            if (state->searchEdit) {
                SendMessageW(state->searchEdit, 0x1501u /* EM_SETCUEBANNER */, TRUE,
                    reinterpret_cast<LPARAM>(L"搜索设置"));
            }

            state->creationTab = -1;
            state->cancelButton = AddControl(*state, L"BUTTON", L"取消", WS_TABSTOP | BS_PUSHBUTTON,
                0, 700, 650, 72, 34, kIdCancel);
            state->saveButton = AddControl(*state, L"BUTTON", L"保存", WS_TABSTOP | BS_DEFPUSHBUTTON,
                0, 792, 650, 72, 34, kIdSave);

            SetSettingsTooltip(*state, state->preferRaster,
                TooltipText(TooltipId::SettingsPreferRaster));
            SetSettingsTooltip(*state, state->overwriteOriginal,
                TooltipText(TooltipId::SettingsOverwriteOriginal));
            SetSettingsTooltip(*state, state->saveOpaqueAsJpeg,
                TooltipText(TooltipId::SettingsSaveOpaqueAsJpeg));
            SetSettingsTooltip(*state, state->editDefaultSaveFormat,
                TooltipText(TooltipId::SettingsEditDefaultSaveFormat));
            SetSettingsTooltip(*state, state->autoSaveEdits,
                TooltipText(TooltipId::SettingsAutoSave));
            SetSettingsTooltip(*state, state->jpegQuality,
                TooltipText(TooltipId::SettingsJpegQuality));
            SetSettingsTooltip(*state, state->replaceSourceAfterFormatChange,
                TooltipText(TooltipId::SettingsRecycleAfterConvert));
            SetSettingsTooltip(*state, detectEditors,
                TooltipText(TooltipId::SettingsDetectEditors));
            SetSettingsTooltip(*state, registerButton,
                TooltipText(TooltipId::SettingsAssociations));
            SetSettingsTooltip(*state,
                state->associationGroupChecks[static_cast<std::size_t>(AssociationGroup::Photoshop)],
                TooltipText(TooltipId::SettingsPsdAssociation));
            SetSettingsTooltip(*state,
                state->associationGroupChecks[static_cast<std::size_t>(AssociationGroup::Illustrator)],
                TooltipText(TooltipId::SettingsAiAssociation));
            SetSettingsTooltip(*state, clearCache,
                TooltipText(TooltipId::SettingsClearCache));
            SetSettingsTooltip(*state, state->startMaximized,
                L"开启时以最大化窗口启动；关闭后使用上次保存的普通窗口位置和大小。");
            SetSettingsTooltip(*state, state->openLastSessionOnStartup,
                L"仅在没有通过资源管理器或命令行指定图片时，自动打开上次查看的图片。");
            SetSettingsTooltip(*state, state->toolbarShowOnStartup,
                L"打开第一张图片时先显示工具栏；若启用自动收回，随后按设定等待时间收起。");
            SetSettingsTooltip(*state, state->toolbarAutoHideEnabled,
                L"普通浏览和对比模式下自动收回工具栏；编辑类工作区的操作栏始终常驻。");
            SetSettingsTooltip(*state, state->showModeHelpButton,
                L"在工具栏左侧显示“?”帮助按钮，可查看当前模式的关键操作和快捷键。");

            PopulateSettingsControls(*state);
            BuildSettingsSearchIndex(*state);
            UpdateSettingsSearchResults(*state);
            const int startTab = state->ocrFocus != OcrConfigFocus::None
                ? kSettingsEditingOcrTab
                : state->activeTab;
            SetSettingsTab(*state, startTab);
            if (state->ocrFocus != OcrConfigFocus::None) {
                FocusOcrControl(*state);
            }
            StartThumbnailProviderCheck(*state);
            UpdateSettingsScrollInfo(*state, false);
            if (!state->edited.editorAutoDetectionCompleted) {
                StartSettingsEditorDetection(*state, false);
            }
            return 0;
        }

        case kSettingsFocusRawJpegOpen:
            ScrollToSettingsControl(*state, state->openPreferredRawJpegMember);
            return 0;

        case kSettingsEditorsDetected: {
            if (static_cast<std::uint64_t>(wParam) != state->windowToken) return 0;
            state->editorDetectionBusy = false;
            HWND button = GetDlgItem(hwnd, kIdDetectEditors);
            if (button) {
                EnableWindow(button, TRUE);
                SetWindowTextW(button, L"重新检测 Adobe 编辑器");
            }
            const bool showResult = state->editorDetectionShowResult;
            state->editorDetectionShowResult = false;
            ConsumePendingEditorDetection(*state, showResult);
            return 0;
        }

        case kSettingsThumbnailCheckCompleted: {
            if (static_cast<std::uint64_t>(wParam) != state->windowToken) return 0;
            state->thumbnailCheckBusy = false;
            ConsumePendingThumbnailCheck(*state);
            return 0;
        }

        case kSettingsCacheClearCompleted:
            if (state) {
                HWND button = GetDlgItem(hwnd, kIdClearCache);
                if (button) {
                    EnableWindow(button, TRUE);
                    SetWindowTextW(button, wParam ? L"已清空" : L"部分未清理");
                }
            }
            return 0;

        case WM_DRAWITEM: {
            const auto* draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (!draw || !draw->hDC) break;

            const auto tabIt = std::find(state->tabs.begin(), state->tabs.end(), draw->hwndItem);
            if (tabIt != state->tabs.end()) {
                const int index = static_cast<int>(std::distance(state->tabs.begin(), tabIt));
                RECT item = draw->rcItem;
                InflateRect(&item, -ScaleForSettings(*state, 1), -ScaleForSettings(*state, 1));
                const bool selected = index == state->activeTab;
                const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
                const bool hovered = state->hoveredControl == draw->hwndItem;
                PaintSettingsNavItem(*state, *draw, item, selected, pressed, hovered,
                    SettingsColor(UiPalette::kSurfacePanel));

                wchar_t label[64]{};
                GetWindowTextW(draw->hwndItem, label, static_cast<int>(std::size(label)));
                SetBkMode(draw->hDC, TRANSPARENT);
                SetTextColor(draw->hDC, selected ? SettingsColor(UiPalette::kToolSelectedText) : SettingsColor(UiPalette::kTextSecondary));
                HGDIOBJ oldFont = SelectObject(draw->hDC,
                    state->tabFont ? state->tabFont : state->font);
                RECT textRect = item;
                textRect.left += ScaleForSettings(*state, 16);
                DrawTextW(draw->hDC, label, -1, &textRect,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(draw->hDC, oldFont);
                PaintSettingsKeyboardFocus(*draw, item, ScaleForSettings(*state, 2));
                return TRUE;
            }

            if (draw->hwndItem == state->tabSeparator) {
                HBRUSH line = CreateSolidBrush(SettingsColor(UiPalette::kDivider));
                FillRect(draw->hDC, &draw->rcItem, line);
                DeleteObject(line);
                return TRUE;
            }

            if (draw->CtlID >= kIdHelpNavBase && draw->CtlID < kIdHelpNavBase + kHelpNavCount) {
                RECT button = draw->rcItem;
                InflateRect(&button, -ScaleForSettings(*state, 1), -ScaleForSettings(*state, 1));
                const int index = static_cast<int>(draw->CtlID - kIdHelpNavBase);
                const bool selected = state->activeTab == kSettingsHelpTab && index == state->activeHelpSection;
                const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
                const bool hovered = state->hoveredControl == draw->hwndItem;
                PaintSettingsNavItem(*state, *draw, button, selected, pressed, hovered,
                    SettingsColor(UiPalette::kSurfaceCard));

                wchar_t label[64]{};
                GetWindowTextW(draw->hwndItem, label, static_cast<int>(std::size(label)));
                SetBkMode(draw->hDC, TRANSPARENT);
                SetTextColor(draw->hDC, selected ? SettingsColor(UiPalette::kToolSelectedText) : SettingsColor(UiPalette::kTextSecondary));
                HGDIOBJ oldFont = SelectObject(draw->hDC,
                    state->tabFont ? state->tabFont : state->font);
                RECT textRect = button;
                textRect.left += ScaleForSettings(*state, 16);
                DrawTextW(draw->hDC, label, -1, &textRect,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(draw->hDC, oldFont);
                PaintSettingsKeyboardFocus(*draw, button, ScaleForSettings(*state, 2));
                return TRUE;
            }

            if (IsSettingsSwitch(*state, draw->hwndItem)) {
                RECT item = draw->rcItem;
                const int savedDc = SaveDC(draw->hDC);
                if (savedDc) IntersectClipRect(draw->hDC, item.left, item.top, item.right, item.bottom);
                const bool checked = SettingsSwitchChecked(draw->hwndItem, false);
                const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
                const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
                const bool hovered = state->hoveredControl == draw->hwndItem;
                wchar_t label[160]{};
                GetWindowTextW(draw->hwndItem, label, static_cast<int>(std::size(label)));

                // Owner-draw controls must clear their complete item rectangle.
                // Otherwise switching tabs/enabled states can leave stale pixels behind.
                // Keep the row backing identical to its card in every state.
                // Hover/press belong to the track, not a rectangular row wash.
                const COLORREF itemBackground = SettingsColor(UiPalette::kSurfaceCard);
                SetDCBrushColor(draw->hDC, itemBackground);
                FillRect(draw->hDC, &item, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                SetBkMode(draw->hDC, TRANSPARENT);
                SetTextColor(draw->hDC, disabled ? SettingsColor(UiPalette::kTextDisabled) : SettingsColor(UiPalette::kTextPrimary));
                HGDIOBJ oldFont = SelectObject(draw->hDC, state->font);
                RECT textRect = item;
                textRect.right -= ScaleForSettings(*state, 58);
                DrawTextW(draw->hDC, label, -1, &textRect,
                    state->narrowLayout && (item.bottom - item.top) > ScaleForSettings(*state, 34)
                        ? (DT_LEFT | DT_WORDBREAK | DT_NOPREFIX)
                        : (DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS));
                SelectObject(draw->hDC, oldFont);

                const int switchWidth = ScaleForSettings(*state, 42);
                const int switchHeight = ScaleForSettings(*state, 22);
                const int inset = std::max(1, ScaleForSettings(*state, 2));
                const int knob = std::max(1, std::min(ScaleForSettings(*state, 18),
                    switchHeight - 2 * inset));
                const int switchRightInset = ScaleForSettings(*state, 4);
                const int switchRight = item.right - switchRightInset;
                RECT track{
                    switchRight - switchWidth,
                    item.top + (item.bottom - item.top - switchHeight) / 2,
                    switchRight,
                    item.top + (item.bottom - item.top - switchHeight) / 2 + switchHeight};
                const COLORREF trackColor = SettingsColor(disabled ? UiPalette::kGroupBg :
                    checked ? (pressed ? UiPalette::kPrimarySubmitPress :
                        hovered ? UiPalette::kPrimarySubmitHover : UiPalette::kPrimarySubmit) :
                    (pressed ? UiPalette::kTextMuted : hovered ? UiPalette::kTextDisabled : UiPalette::kControlBorder));
                state->controlSurfaceCache.Paint(draw->hDC, track, switchHeight * 0.5f,
                    itemBackground, true, trackColor, false, trackColor);
                const int knobLeft = checked ? track.right - inset - knob : track.left + inset;
                const int knobTop = track.top + (switchHeight - knob) / 2;
                RECT knobRect{knobLeft, knobTop, knobLeft + knob, knobTop + knob};
                const COLORREF knobColor = SettingsColor(UiPalette::kSurfaceCard);
                // The knob's bounding rectangle overlaps the curved end of
                // the track. Painting it with a flat trackColor backing would
                // overwrite the already anti-aliased pixels around that end.
                // Composite the circle over the actual painted destination.
                const float knobCx = (knobRect.left + knobRect.right) * 0.5f;
                const float knobCy = (knobRect.top + knobRect.bottom) * 0.5f;
                qiewer::editorshell::PaintSmoothCircle(draw->hDC, knobCx, knobCy,
                    knob * 0.5f, knobColor);

                if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT)) {
                    RECT focus = track;
                    const int focusInset = ScaleForSettings(*state, 3);
                    InflateRect(&focus, focusInset, focusInset);
                    HPEN focusPen = CreatePen(PS_SOLID,
                        std::max(1, ScaleForSettings(*state, 1)), SettingsColor(UiPalette::kPrimarySubmit));
                    if (focusPen) {
                        HGDIOBJ oldFocusPen = SelectObject(draw->hDC, focusPen);
                        HGDIOBJ oldFocusBrush = SelectObject(draw->hDC, GetStockObject(NULL_BRUSH));
                        const int focusDiameter = std::max(2, static_cast<int>(focus.bottom - focus.top));
                        RoundRect(draw->hDC, focus.left, focus.top, focus.right, focus.bottom,
                            focusDiameter, focusDiameter);
                        SelectObject(draw->hDC, oldFocusBrush);
                        SelectObject(draw->hDC, oldFocusPen);
                        DeleteObject(focusPen);
                    }
                }
                if (savedDc) RestoreDC(draw->hDC, savedDc);
                return TRUE;
            }

            if (draw->CtlType == ODT_BUTTON) {
                RECT button = draw->rcItem;
                InflateRect(&button, -ScaleForSettings(*state, 1), -ScaleForSettings(*state, 1));
                const bool primary = draw->CtlID == kIdSave;
                const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
                const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
                const bool hovered = state->hoveredControl == draw->hwndItem;
                const bool panelButton = draw->hwndItem == state->saveButton ||
                    draw->hwndItem == state->cancelButton || draw->hwndItem == state->searchClear;
                const COLORREF base = SettingsColor(panelButton ? UiPalette::kSurfacePanel : UiPalette::kSurfaceCard);
                const COLORREF fillColor = SettingsColor(disabled ? UiPalette::kQuietControlFill :
                    primary ? (pressed ? UiPalette::kPrimarySubmitPress :
                        hovered ? UiPalette::kPrimarySubmitHover : UiPalette::kPrimarySubmit) :
                    (pressed ? UiPalette::kQuietControlPress : hovered ? UiPalette::kQuietControlHover : UiPalette::kSurfaceCard));
                const COLORREF borderColor = SettingsColor(disabled ? UiPalette::kDivider :
                    (draw->itemState & ODS_FOCUS) ? UiPalette::kToolAccent : UiPalette::kControlBorder);
                SetDCBrushColor(draw->hDC, base);
                FillRect(draw->hDC, &draw->rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                PaintSettingsControlSurface(*state, draw->hDC, button,
                    static_cast<float>(ScaleForSettings(*state, 5)), base, fillColor,
                    !primary || disabled, borderColor);

                wchar_t label[128]{};
                GetWindowTextW(draw->hwndItem, label, static_cast<int>(std::size(label)));
                SetBkMode(draw->hDC, TRANSPARENT);
                SetTextColor(draw->hDC, disabled ? SettingsColor(UiPalette::kTextDisabled) :
                    (primary ? SettingsColor(UiPalette::kSurfaceCard) : SettingsColor(UiPalette::kTextPrimary)));
                HGDIOBJ oldFont = SelectObject(draw->hDC, state->font);
                DrawTextW(draw->hDC, label, -1, &button,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(draw->hDC, oldFont);
                PaintSettingsKeyboardFocus(*draw, button, ScaleForSettings(*state, 2));
                return TRUE;
            }

            break;
        }

        case WM_NOTIFY: {
            const auto* notification = reinterpret_cast<const NMHDR*>(lParam);
            if (notification && notification->hwndFrom == state->tooltipWindow &&
                notification->code == TTN_SHOW &&
                qiewer::editorshell::PositionNativeControlTooltip(hwnd, state->tooltipWindow,
                    ScaleForSettings(*state, 8), 0, 0, true)) return TRUE;
            break;
        }

        case WM_COMMAND: {
            const UINT id = LOWORD(wParam);
            HWND sourceControl = reinterpret_cast<HWND>(lParam);
            if (sourceControl && IsSettingsComboFieldId(id) &&
                (HIWORD(wParam) == CBN_DROPDOWN || HIWORD(wParam) == CBN_CLOSEUP ||
                 HIWORD(wParam) == CBN_SELCHANGE)) {
                InvalidateRect(sourceControl, nullptr, FALSE);
            }
            if (HIWORD(wParam) == EN_CHANGE &&
                id == kIdOcrSecretKey &&
                !state->suppressOcrSecretEditTracking) {
                state->ocrSecretExplicitlyEdited = true;
            }
            if (HIWORD(wParam) == BN_CLICKED && IsSettingsSwitch(*state, sourceControl)) {
                const bool checked = SettingsSwitchChecked(sourceControl, false);
                SetSettingsSwitchChecked(sourceControl, !checked);
            }
            if (reinterpret_cast<HWND>(lParam) == state->helpText &&
                HIWORD(wParam) == EN_VSCROLL) {
                UpdateHelpNavigationFromScroll(*state);
                return 0;
            }
            if (id == kIdSettingsSearch && HIWORD(wParam) == EN_CHANGE) {
                // Native EDIT processing remains responsible for IME
                // composition and Esc/Enter/F1.  EN_CHANGE only refreshes a
                // read-only result projection and never reads or saves draft
                // AppSettings values.
                UpdateSettingsSearchResults(*state);
                return 0;
            }
            if (id == kIdSettingsSearchClear && HIWORD(wParam) == BN_CLICKED) {
                SetControlText(state->searchEdit, L"");
                SetFocus(state->searchEdit);
                return 0;
            }
            if (id == kIdSettingsSearchResults &&
                (HIWORD(wParam) == LBN_SELCHANGE || HIWORD(wParam) == LBN_DBLCLK)) {
                const LRESULT selected = SendMessageW(state->searchResults, LB_GETCURSEL, 0, 0);
                if (selected != LB_ERR) {
                    FocusSettingsSearchResult(*state, static_cast<std::size_t>(selected));
                }
                return 0;
            }
            if (HIWORD(wParam) == BN_CLICKED) {
                const auto tab = std::find(kSettingsTabIds.begin(), kSettingsTabIds.end(), id);
                if (tab != kSettingsTabIds.end()) {
                    SetSettingsTab(*state, static_cast<int>(std::distance(kSettingsTabIds.begin(), tab)));
                    if (state->activeTab == kSettingsHelpTab) {
                        JumpHelpSection(*state, state->activeHelpSection);
                    }
                    return 0;
                }
            }
            if (id >= kIdHelpNavBase && id < kIdHelpNavBase + kHelpNavCount &&
                HIWORD(wParam) == BN_CLICKED) {
                JumpHelpSection(*state, static_cast<int>(id - kIdHelpNavBase));
                return 0;
            }
            if (id == kIdBrowseStaticEditor || id == kIdBrowseRawEditor ||
                id == kIdBrowsePsdEditor || id == kIdBrowseAiEditor) {
                std::wstring* slot = id == kIdBrowseStaticEditor ? &state->edited.staticImageEditorExecutable :
                    id == kIdBrowseRawEditor ? &state->edited.rawEditorExecutable :
                    id == kIdBrowsePsdEditor ? &state->edited.psdEditorExecutable :
                    &state->edited.aiEditorExecutable;
                std::wstring selected = slot ? *slot : std::wstring{};
                if (BrowseForExecutable(hwnd, selected) && slot) {
                    *slot = selected;
                    RefreshEditorDisplayControls(*state);
                }
                return 0;
            }
            if (id == kIdDetectEditors) {
                StartSettingsEditorDetection(*state, true);
                return 0;
            }
            if (id == kIdThumbnailRepair) {
                if (!RetakeAllThumbnailFormats(hwnd)) {
                    ShowCenteredMessageBox(hwnd,
                        L"无法重新接管全部缩略图。请确认两个 Qiewer 缩略图组件均存在。",
                        L"资源管理器缩略图", MB_ICONERROR | MB_OK);
                }
                PopulateSettingsControls(*state);
                StartThumbnailProviderCheck(*state);
                return 0;
            }
            if (id == kIdThumbnailRefresh) {
                RefreshThumbnailCache();
                SetWindowTextW(GetDlgItem(hwnd, kIdThumbnailRefresh), L"已刷新");
                return 0;
            }
            if (id == kIdRegister) {
                // Apply the grid immediately; the user does not have to close
                // Settings before updating Windows “Open with”.
                const std::uint64_t mask = AssociationMaskFromGroupChecks(
                    state->associationGroupChecks, state->edited.associationExtensionMask);
                if (RegisterOpenWithCurrentExecutable(hwnd, mask)) {
                    state->edited.associationExtensionMask = mask;
                    if (state->liveSettings) {
                        state->liveSettings->associationExtensionMask = mask;
                        SaveSettings(*state->liveSettings);
                    }
                    SetWindowTextW(GetDlgItem(hwnd, kIdRegister), L"已注册");
                }
                return 0;
            }
            if (id == kIdUnregister) {
                if (UnregisterOpenWithCurrentExecutable(hwnd)) {
                    SetWindowTextW(GetDlgItem(hwnd, kIdUnregister), L"已移除");
                }
                return 0;
            }
            if (id == kIdDefaultApps) {
                OpenWindowsDefaultAppsSettings(hwnd);
                return 0;
            }
            if (id == kIdClearCache) {
                // Disk RAW caches can contain thousands of files. Never delete
                // them synchronously from this dialog's UI thread.
                PostMessageW(state->owner, kSettingsRequestClearCaches, 0,
                    reinterpret_cast<LPARAM>(hwnd));
                EnableWindow(GetDlgItem(hwnd, kIdClearCache), FALSE);
                SetWindowTextW(GetDlgItem(hwnd, kIdClearCache), L"清理中…");
                return 0;
            }
            if (id == kIdOcrEngine && HIWORD(wParam) == CBN_SELCHANGE) {
                const LRESULT selected = SendMessageW(sourceControl, CB_GETCURSEL, 0, 0);
                state->edited.ocrEngine = selected == CB_ERR
                    ? 0
                    : std::clamp(static_cast<int>(selected), 0, 1);
                SyncOcrCredentialLayout(*state, true);
                return 0;
            }
            if (id == kIdToolbarAutoHideEnabled && HIWORD(wParam) == BN_CLICKED) {
                const bool enabled = SettingsSwitchChecked(state->toolbarAutoHideEnabled, true);
                EnableWindow(state->toolbarShowOnStartup, enabled ? TRUE : FALSE);
                EnableWindow(state->toolbarAutoHideSecondsLabel, enabled ? TRUE : FALSE);
                EnableWindow(state->toolbarAutoHideSeconds, enabled ? TRUE : FALSE);
                EnableWindow(state->toolbarAutoHideSecondsUnit, enabled ? TRUE : FALSE);
                if (state->toolbarShowOnStartup) InvalidateRect(state->toolbarShowOnStartup, nullptr, TRUE);
                return 0;
            }
            if (id == kIdRightMouseGestures && HIWORD(wParam) == BN_CLICKED) {
                const bool enabled = SettingsSwitchChecked(state->rightMouseGestures, true);
                EnableWindow(state->showGestureResultHint, enabled ? TRUE : FALSE);
                if (state->showGestureResultHint) InvalidateRect(state->showGestureResultHint, nullptr, TRUE);
                return 0;
            }
            if (id == kIdClearTemporaryGroup && HIWORD(wParam) == BN_CLICKED) {
                fasticc::TemporaryGroupState updated;
                const bool ok = fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& group) {
                    group.paths.clear();
                    group.open = false;
                    group.collapsed = false;
                }, updated);
                SetWindowTextW(state->clearTemporaryGroup, ok ? L"已清空" : L"清空失败");
                if (ok) {
                    const UINT changedMessage = RegisterWindowMessageW(L"Qiewer.TemporaryGroupChanged.v1");
                    if (changedMessage != 0u) PostMessageW(HWND_BROADCAST, changedMessage, 0, 0);
                }
                return 0;
            }
            if (id == kIdShortcutReset && HIWORD(wParam) == BN_CLICKED) {
                const AppSettings defaults{};
                for (std::size_t index = 0; index < kShortcutMembers.size(); ++index) {
                    state->edited.*kShortcutMembers[index] = defaults.*kShortcutMembers[index];
                }
                PopulateShortcutControls(*state);
                SetShortcutStatusMessage(*state, L"已恢复全部默认快捷键（保存后生效）。");
                RefreshSettingsHelpText(*state);
                return 0;
            }
            if (id == kIdSave) {
                // Saving the currently visible controls must not block on a
                // background Adobe installation scan. Cancel it and persist the
                // choices the user can actually see.
                StopSettingsEditorDetection(*state, true, false);
                ReadSettingsControls(*state);
                if (!ValidateShortcutControls(*state)) return 0;
                state->result.accepted = true;
                state->result.settingsChanged = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdCancel) {
                StopSettingsEditorDetection(*state, true, false);
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }

        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) return 0;
            UpdateSettingsScrollInfo(*state, true);
            // Resize relocates the fixed chrome as well as the page. Repaint
            // the final sibling geometry without erasing background pixels
            // directly onto the screen; double-buffered WM_PAINT fills the rect.
            RedrawWindow(hwnd, nullptr, nullptr,
                RDW_INVALIDATE | RDW_NOERASE | RDW_FRAME | RDW_ALLCHILDREN);
            return 0;

        case WM_HSCROLL: {
            if (lParam != 0) break; // native child owns its own scrolling
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = SIF_ALL;
            GetScrollInfo(hwnd, SB_HORZ, &info);
            int next = state->scrollX;
            switch (LOWORD(wParam)) {
                case SB_LINELEFT: next -= ScaleForSettings(*state, 32); break;
                case SB_LINERIGHT: next += ScaleForSettings(*state, 32); break;
                case SB_PAGELEFT: next -= static_cast<int>(info.nPage); break;
                case SB_PAGERIGHT: next += static_cast<int>(info.nPage); break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION: next = info.nTrackPos; break;
                default: return 0;
            }
            ScrollSettingsHorizontalTo(*state, next);
            return 0;
        }

        case WM_VSCROLL: {
            // Match WM_HSCROLL: notifications from a native child must not
            // move the settings page underneath that control.
            if (lParam != 0) break;
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = SIF_ALL;
            if (!GetScrollInfo(hwnd, SB_VERT, &info)) return 0;
            int next = state->scrollY;
            switch (LOWORD(wParam)) {
                case SB_LINEUP: next -= ScaleForSettings(*state, 32); break;
                case SB_LINEDOWN: next += ScaleForSettings(*state, 32); break;
                case SB_PAGEUP: next -= static_cast<int>(info.nPage); break;
                case SB_PAGEDOWN: next += static_cast<int>(info.nPage); break;
                case SB_THUMBPOSITION:
                case SB_THUMBTRACK: next = info.nTrackPos; break;
                case SB_TOP: next = 0; break;
                case SB_BOTTOM: next = info.nMax; break;
                default: return 0;
            }
            ScrollSettingsTo(*state, next);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            const int delta = static_cast<short>(HIWORD(wParam));
            const int step = ScaleForSettings(*state, 76);
            state->wheelRemainder += delta * step;
            const int pixels = state->wheelRemainder / WHEEL_DELTA;
            state->wheelRemainder %= WHEEL_DELTA;
            if (pixels != 0) {
                ScrollSettingsTo(*state, state->scrollY - pixels);
            }
            return 0;
        }

        case WM_NCMOUSEMOVE: {
            const LRESULT result = DefWindowProcW(hwnd, message, wParam, lParam);
            const bool hovered = wParam == HTVSCROLL;
            if (hovered) {
                TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE | TME_NONCLIENT, hwnd, 0};
                TrackMouseEvent(&tracking);
            }
            if (state->verticalScrollbarHovered != hovered) {
                state->verticalScrollbarHovered = hovered;
                SendMessageW(hwnd, WM_NCPAINT, 1, 0);
            }
            return result;
        }
        case WM_NCMOUSELEAVE:
            if (state->verticalScrollbarHovered) {
                state->verticalScrollbarHovered = false;
                SendMessageW(hwnd, WM_NCPAINT, 1, 0);
            }
            return DefWindowProcW(hwnd, message, wParam, lParam);

        case WM_NCPAINT: {
            const LRESULT result = DefWindowProcW(hwnd, message, wParam, lParam);
            HDC dc = GetWindowDC(hwnd);
            if (dc) {
                PaintSettingsVerticalScrollbar(*state, dc);
                ReleaseDC(hwnd, dc);
            }
            return result;
        }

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
            if (state->background) {
                FillRect(targetDc, &rc, state->background);
            }
            PaintSettingsCards(*state, targetDc);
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

        case WM_ERASEBKGND: {
            if (state->background) {
                return 1;
            }
            break;
        }

        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            const HWND control = reinterpret_cast<HWND>(lParam);
            const bool field = IsSettingsFieldEdit(control);
            const bool enabled = !control || IsWindowEnabled(control) != FALSE;
            const COLORREF background = field && !enabled ? SettingsColor(UiPalette::kQuietControlFill) : SettingsColor(UiPalette::kSurfaceCard);
            SetBkMode(dc, OPAQUE);
            SetBkColor(dc, background);
            SetTextColor(dc, enabled ? SettingsColor(UiPalette::kTextPrimary) : SettingsColor(UiPalette::kTextDisabled));
            if (field && !enabled && state->fieldBackground) {
                return reinterpret_cast<LRESULT>(state->fieldBackground);
            }
            return reinterpret_cast<LRESULT>(
                state->cardBackground ? state->cardBackground : state->background);
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, SettingsColor(UiPalette::kTextPrimary));
            const HWND control = reinterpret_cast<HWND>(lParam);
            if (control == state->headerBackdrop || control == state->contentHeaderBackdrop ||
                control == state->footerBackdrop) {
                return reinterpret_cast<LRESULT>(state->background);
            }
            if (IsSettingsFieldEdit(control) && !IsWindowEnabled(control) && state->fieldBackground) {
                SetBkMode(dc, OPAQUE);
                SetBkColor(dc, SettingsColor(UiPalette::kQuietControlFill));
                SetTextColor(dc, SettingsColor(UiPalette::kTextDisabled));
                return reinterpret_cast<LRESULT>(state->fieldBackground);
            }
            if (control == state->shortcutStatusLabel) {
                SetTextColor(dc, state->conflictHighlightFirst < kShortcutDefinitions.size()
                    ? SettingsColor(UiPalette::kFeedbackError) : SettingsColor(UiPalette::kTextMuted));
            } else if (control && !IsWindowEnabled(control)) {
                SetTextColor(dc, SettingsColor(UiPalette::kTextDisabled));
            }
            return reinterpret_cast<LRESULT>(
                state->cardBackground ? state->cardBackground : state->background);
        }

        case WM_DPICHANGED: {
            const UINT previousDpi = state->dpi == 0 ? 96u : state->dpi;
            state->dpi = HIWORD(wParam);
            if (state->dpi == 0) state->dpi = 96;
            if (state->dpi != previousDpi) {
                // Keep the same logical content position across monitors.
                // Rescale before the synchronous WM_SIZE from SetWindowPos.
                state->scrollX = std::max(0, MulDiv(state->scrollX,
                    static_cast<int>(state->dpi), static_cast<int>(previousDpi)));
                state->scrollY = std::max(0, MulDiv(state->scrollY,
                    static_cast<int>(state->dpi), static_cast<int>(previousDpi)));
                state->wheelRemainder = 0;
            }
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                RECT target = *suggested;
                MONITORINFO monitor{};
                monitor.cbSize = sizeof(monitor);
                const HMONITOR nearest = MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
                if (GetMonitorInfoW(nearest, &monitor)) {
                    const int margin = ScaleForSettings(*state, 12);
                    const LONG maximumWidth = std::max<LONG>(240L,
                        (monitor.rcWork.right - monitor.rcWork.left) - static_cast<LONG>(margin * 2));
                    const LONG maximumHeight = std::max<LONG>(240L,
                        (monitor.rcWork.bottom - monitor.rcWork.top) - static_cast<LONG>(margin * 2));
                    const LONG width = std::min<LONG>(target.right - target.left, maximumWidth);
                    const LONG height = std::min<LONG>(target.bottom - target.top, maximumHeight);
                    target.left = std::clamp<LONG>(target.left, monitor.rcWork.left,
                        std::max<LONG>(monitor.rcWork.left, monitor.rcWork.right - width));
                    target.top = std::clamp<LONG>(target.top, monitor.rcWork.top,
                        std::max<LONG>(monitor.rcWork.top, monitor.rcWork.bottom - height));
                    target.right = target.left + width;
                    target.bottom = target.top + height;
                }
                SetWindowPos(
                    hwnd,
                    nullptr,
                    target.left,
                    target.top,
                    target.right - target.left,
                    target.bottom - target.top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            RecreateSettingsFont(*state);
            ApplyHelpTextFormatting(*state);
            UpdateSettingsScrollInfo(*state, true);
            InvalidateRect(hwnd, nullptr, TRUE);
            return 0;
        }

        case WM_CLOSE:
            StopThumbnailProviderCheck(*state, true, false);
            StopSettingsEditorDetection(*state, true, false);
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            StopThumbnailProviderCheck(*state, true, false);
            StopSettingsEditorDetection(*state, true, false);
            if (state->tooltipWindow) {
                DestroyWindow(state->tooltipWindow);
                state->tooltipWindow = nullptr;
            }
            if (state->font) {
                DeleteObject(state->font);
                state->font = nullptr;
            }
            if (state->emphasisFont) {
                DeleteObject(state->emphasisFont);
                state->emphasisFont = nullptr;
            }
            if (state->tabFont) {
                DeleteObject(state->tabFont);
                state->tabFont = nullptr;
            }
            if (state->numericFont) {
                DeleteObject(state->numericFont);
                state->numericFont = nullptr;
            }
            if (state->background) {
                DeleteObject(state->background);
                state->background = nullptr;
            }
            if (state->cardBackground) {
                DeleteObject(state->cardBackground);
                state->cardBackground = nullptr;
            }
            if (state->fieldBackground) {
                DeleteObject(state->fieldBackground);
                state->fieldBackground = nullptr;
            }
            if (state->owner && IsWindow(state->owner)) {
                EnableWindow(state->owner, TRUE);
                SetForegroundWindow(state->owner);
            }
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

}  // namespace

namespace {

SettingsPersistenceStore& ApplicationSettingsStore() {
    static SettingsPersistenceStore store;
    return store;
}

}  // namespace

std::wstring SettingsFilePath() {
    return ApplicationSettingsStore().options().settingsPath;
}

AppSettings LoadSettings() {
    auto& store = ApplicationSettingsStore();
    AppSettings settings = store.Load();
    if (store.shortcutGroupFallbackOnLastLoad()) {
        AppendDiagnosticLog(L"SETTINGS",
            L"invalid or duplicate shortcut group; using validated defaults; original INI preserved");
    }
    return settings;
}

bool SaveSettings(AppSettings& settings, bool ocrSecretExplicitlyEdited) {
    return ApplicationSettingsStore().Save(settings, ocrSecretExplicitlyEdited);
}

bool SaveSettings(const AppSettings& settings, bool ocrSecretExplicitlyEdited) {
    AppSettings mutableSettings = settings;
    return SaveSettings(mutableSettings, ocrSecretExplicitlyEdited);
}

bool ClaimRawJpegPreviewNotice(AppSettings& settings) {
    return ApplicationSettingsStore().ClaimRawJpegPreviewNotice(settings);
}

bool SettingsSaveCanRetry() noexcept {
    return ApplicationSettingsStore().saveCanRetry();
}

std::wstring SettingsSaveInspectionPath() {
    return ApplicationSettingsStore().inspectionPath();
}

bool SaveWindowPlacementState(const AppSettings& settings) {
    return ApplicationSettingsStore().SaveWindowPlacement(settings);
}

SettingsDialogResult ShowSettingsDialog(
    HWND owner, HINSTANCE instance, AppSettings& settings,
    OcrConfigFocus focus, SettingsSection initialSection, bool focusRawJpegOpen) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SettingsWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kSettingsClassName;
    RegisterClassExW(&wc);

    SettingsWindowState state;
    state.owner = owner;
    state.instance = instance;
    state.edited = settings;
    state.liveSettings = &settings;
    state.ocrFocus = focus;
    state.activeTab = focus != OcrConfigFocus::None
        ? kSettingsEditingOcrTab
        : SettingsSectionTabIndex(initialSection);

    const UINT ownerDpi = owner ? std::max<UINT>(96u, GetDpiForWindow(owner)) : 96u;
    const DWORD windowStyle = WS_CAPTION | WS_SYSMENU | WS_POPUP | WS_VSCROLL | WS_HSCROLL | WS_CLIPCHILDREN;
    const DWORD windowExStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT | WS_EX_COMPOSITED;
    const int desiredWidth = Scale(owner, 912);
    const int desiredHeight = Scale(owner, 700);
    const int scrollReserve = GetSystemMetricsForDpi(SM_CXVSCROLL, ownerDpi);
    RECT desiredRect{0, 0, desiredWidth + scrollReserve, desiredHeight};
    if (!AdjustWindowRectExForDpi(&desiredRect, windowStyle, FALSE, windowExStyle, ownerDpi)) {
        AdjustWindowRectEx(&desiredRect, windowStyle, FALSE, windowExStyle);
    }
    const int outerDesiredWidth = desiredRect.right - desiredRect.left;
    const int outerDesiredHeight = desiredRect.bottom - desiredRect.top;
    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    const HMONITOR nearest = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(nearest, &monitor)) monitor.rcWork = ownerRect;
    const int margin = Scale(owner, 12);
    const int workLeft = static_cast<int>(monitor.rcWork.left);
    const int workTop = static_cast<int>(monitor.rcWork.top);
    const int workRight = static_cast<int>(monitor.rcWork.right);
    const int workBottom = static_cast<int>(monitor.rcWork.bottom);
    const int workWidth = std::max(320, (workRight - workLeft) - margin * 2);
    const int workHeight = std::max(320, (workBottom - workTop) - margin * 2);
    const int width = std::min(outerDesiredWidth, workWidth);
    const int height = std::min(outerDesiredHeight, workHeight);
    const int ownerLeft = static_cast<int>(ownerRect.left);
    const int ownerTop = static_cast<int>(ownerRect.top);
    const int ownerWidth = static_cast<int>(ownerRect.right - ownerRect.left);
    const int ownerHeight = static_cast<int>(ownerRect.bottom - ownerRect.top);
    const int preferredX = ownerLeft + (ownerWidth - width) / 2;
    const int preferredY = ownerTop + (ownerHeight - height) / 2;
    const int x = std::clamp(preferredX, workLeft, std::max(workLeft, workRight - width));
    const int y = std::clamp(preferredY, workTop, std::max(workTop, workBottom - height));

    EnableWindow(owner, FALSE);
    HWND hwnd = CreateWindowExW(
        // Present the native parent/child hierarchy as one buffered frame;
        // otherwise DWM can observe erased tabs/cards between child paints.
        windowExStyle,
        kSettingsClassName,
        L"Qiewer 设置",
        windowStyle,
        x,
        y,
        width,
        height,
        owner,
        nullptr,
        instance,
        &state);
    if (!hwnd) {
        EnableWindow(owner, TRUE);
        return {};
    }

    // Keep the partially-created native children hidden until WM_CREATE has
    // finished creating, measuring, and positioning the complete shell.
    // WS_VISIBLE used to expose the white native child surfaces while the UI
    // thread was still in synchronous initialization, which looked like a
    // blank/slow first load until the first parent paint completed.
    ShowWindow(hwnd, SW_SHOWNORMAL);
    if (focusRawJpegOpen) SendMessageW(hwnd, kSettingsFocusRawJpegOpen, 0, 0);
    // ShowWindow can expose the card background before the owner-drawn row
    // HWNDs receive their low-priority paints. Complete this one initial frame
    // together, including every visible child, before entering the modal loop.
    RedrawWindow(hwnd, nullptr, nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);

    MSG message{};
    BOOL messageResult = 1;
    while (IsWindow(hwnd) && (messageResult = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE &&
            numeric_scrub::CancelActiveNumericScrub(GetCapture())) {
            continue;
        }
        if (!IsDialogMessageW(hwnd, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (messageResult == 0) {
        // Do not leave a modeless HWND pointing at this stack state, and do not
        // consume the application's WM_QUIT inside the modal settings loop.
        if (IsWindow(hwnd)) {
            StopThumbnailProviderCheck(state, true, false);
            StopSettingsEditorDetection(state, true, false);
            DestroyWindow(hwnd);
        }
        PostQuitMessage(static_cast<int>(message.wParam));
    }

    if (state.result.accepted) {
        if (SaveSettings(state.edited, state.ocrSecretExplicitlyEdited)) {
            settings = state.edited;
        } else {
            state.result.accepted = false;
            state.result.settingsChanged = false;
            ShowCenteredMessageBox(
                owner,
                L"OCR 配置和其他设置保存失败，请检查设置目录权限后重试。",
                L"配置保存失败",
                MB_OK | MB_ICONWARNING);
        }
    }
    return state.result;
}

bool RegisterOpenWithCurrentExecutable(HWND owner, std::uint64_t associationExtensionMask) {
    const std::wstring executable = ExecutablePath();
    if (executable.empty()) {
        ShowCenteredMessageBox(owner, L"无法确定程序路径。", L"Qiewer", MB_OK | MB_ICONERROR);
        return false;
    }
    const AssociationApplyResult result =
        ApplyCurrentUserRegistration(executable, associationExtensionMask);
    // Shell refresh remains limited to explicit user actions in Settings.
    if (result.requestsShellAssociationRefresh) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    if (!result.success) {
        ShowCenteredMessageBox(owner, L"部分文件关联注册失败。", L"Qiewer", MB_OK | MB_ICONWARNING);
    }
    return result.success;
}

void RepairDevelopmentAssociationBinding() {
    // This startup repair stays silent and never broadcasts an association change.
    RepairCurrentUserDevelopmentAssociationBinding(ExecutablePath());
}

bool UnregisterOpenWithCurrentExecutable(HWND owner) {
    const AssociationApplyResult result = ApplyCurrentUserUnregistration();
    if (result.requestsShellAssociationRefresh) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    if (!result.success) {
        ShowCenteredMessageBox(owner, L"部分文件关联移除失败，请检查当前用户注册表权限。",
            L"Qiewer", MB_OK | MB_ICONWARNING);
    }
    return result.success;
}

void OpenWindowsDefaultAppsSettings(HWND owner) {
    HINSTANCE result = ShellExecuteW(owner, L"open",
        L"ms-settings:defaultapps?registeredAppMachine=Qiewer", nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        result = ShellExecuteW(owner, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        ShowCenteredMessageBox(owner, L"无法打开 Windows 默认应用设置。", L"Qiewer", MB_OK | MB_ICONWARNING);
    }
}

}  // namespace fasticc
