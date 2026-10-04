#pragma once

#include <qiewer_preview/preview_probe.h>
#include <chrono>
#include <string>
#include <string_view>

namespace qiewer::integration {

enum class BrowseRoute : std::uint8_t {
    Reject,
    QiewerRaster,
    DeferredPreview2D,
    ModelPlaceholder,
};

struct BrowseDecision {
    BrowseRoute route = BrowseRoute::Reject;
    bool includeInNavigation = false;
    bool runHeavyLoadNow = false;
    std::chrono::milliseconds settleDelay{0};
    qiewer::preview::ExtensionProbeResult extension;
};

// Fast navigation contract: directory enumeration does extension-only work.
// Heavy EXR/HDR/TGA/DDS decode is deferred until the selected item settles;
// models stay on a static host thumbnail while CPU model preparation runs;
// the first realtime interaction promotes the current model to Model3D. The
// 340 ms value mirrors Qiewer 4.5.97 kBrowseSettleDelayMs; the host owns the timer.
constexpr std::chrono::milliseconds kHeavyPreviewSettleDelay{340};

bool ShouldIncludeInBrowse(const std::wstring& path);
// Directory enumeration can cheaply identify whether an unknown filename may
// need the authoritative full-path browse predicate before allocating a path.
bool MayIncludeInBrowseByExtension(std::wstring_view fileName);
BrowseDecision DecideBrowseRoute(const std::wstring& path, bool fastNavigation);
bool ShouldRunSequenceDetection(const std::wstring& path);

} // namespace qiewer::integration
