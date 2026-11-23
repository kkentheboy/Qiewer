#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <string>

namespace fasticc {

enum class ThumbnailFormat {
    Psd,
    Psb,
    Ai,
    Pdf,
};

enum class ThumbnailTakeoverState {
    Missing,
    Owned,
    Other,
};

constexpr std::size_t kManagedThumbnailFormatCount = 14u;
constexpr std::size_t kManagedThumbnailBindingCount = 19u;

struct ThumbnailProviderStatus {
    bool dllPresent = false;
    bool classRegistered = false;
    bool versionMatches = false;
    bool providerChecked = false;
    bool providerHealthy = false;
    bool rasterDllPresent = false;
    bool rasterClassRegistered = false;
    bool rasterVersionMatches = false;
    bool psdEnabled = false;
    bool psbEnabled = false;
    bool aiEnabled = false;
    bool pdfEnabled = false;
    bool exrEnabled = false;
    bool hdrEnabled = false;
    bool tgaEnabled = false;
    bool pxrEnabled = false;
    bool iffEnabled = false;
    bool epsEnabled = false;
    bool svgEnabled = false;
    bool jpgEnabled = false;
    bool tiffEnabled = false;
    bool gifEnabled = false;
    bool genericImageProgIdThumbnailOwned = false;
    bool genericImageProgIdThumbnailConflict = false;
    std::size_t allSupportedOwnedCount = 0u;
    std::size_t allSupportedBindingCount = 0u;
    std::size_t allSupportedConflictCount = 0u;
    std::array<ThumbnailTakeoverState, kManagedThumbnailBindingCount> takeoverStates{};
    std::array<std::wstring, kManagedThumbnailBindingCount> observedHandlers{};
};

ThumbnailProviderStatus QueryThumbnailProviderStatus(bool runProviderSelfCheck = true);
bool RunThumbnailProviderSelfCheck();
bool SetThumbnailFormatEnabled(HWND owner, ThumbnailFormat format, bool enabled, bool refreshShell = true);
bool SetThumbnailFormatEnabled(const std::wstring& extension, bool enabled, bool refreshShell = true);
bool RestoreThumbnailFormat(ThumbnailFormat format, bool refreshShell = true);
bool RestoreThumbnailFormat(const std::wstring& extension, bool refreshShell = true);
bool RestoreAllThumbnailFormats(bool refreshShell = true);
bool RetakeAllThumbnailFormats(HWND owner, bool refreshShell = true);
std::wstring GetEffectiveThumbnailHandler(ThumbnailFormat format);
std::wstring GetEffectiveThumbnailHandler(const std::wstring& extension);
bool RegisterThumbnailProviderClass(HWND owner);
bool UnregisterThumbnailProvider(HWND owner);
void RefreshThumbnailCache();
bool RefreshOpenExplorerManagedThumbnails();
bool RefreshOpenExplorerBadgeThumbnails();
bool RefreshExplorerAssociationOverlays();
bool SynchronizeThumbnailProgramOverlaysWithWindowsDefaults(
    bool refreshShell = true,
    const std::atomic<bool>* shouldCancel = nullptr);
bool RepairPsbPhotoshopProgramOverlay(bool restoreOnly, bool refreshShell = true);
std::wstring ThumbnailProviderStatusText(const ThumbnailProviderStatus& status);
std::wstring ThumbnailProviderDetailText(const ThumbnailProviderStatus& status);

}  // namespace fasticc
