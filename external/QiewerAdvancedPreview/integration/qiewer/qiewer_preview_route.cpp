#include "qiewer_preview_route.h"

namespace qiewer::integration {

bool ShouldIncludeInBrowse(const std::wstring& path) {
    return qiewer::preview::ProbeExtensionOnly(path).browseable;
}

bool MayIncludeInBrowseByExtension(std::wstring_view fileName) {
    // ProbeExtensionOnly is the existing extension authority and performs no
    // file I/O. This is only a cheap prefilter; the host still calls the
    // authoritative full-path ShouldIncludeInBrowse() before accepting a
    // special/plugin-routed file.
    return qiewer::preview::ProbeExtensionOnly(std::wstring(fileName)).browseable;
}

BrowseDecision DecideBrowseRoute(const std::wstring& path, bool fastNavigation) {
    BrowseDecision out{};
    out.extension = qiewer::preview::ProbeExtensionOnly(path);
    out.includeInNavigation = out.extension.browseable;
    if (!out.extension.browseable) return out;

    using qiewer::preview::BrowseLoadPolicy;
    switch (out.extension.browsePolicy) {
        case BrowseLoadPolicy::HostRaster:
            out.route = BrowseRoute::QiewerRaster;
            out.runHeavyLoadNow = true;
            break;
        case BrowseLoadPolicy::DeferredPreview2D:
            out.route = BrowseRoute::DeferredPreview2D;
            out.runHeavyLoadNow = !fastNavigation;
            out.settleDelay = fastNavigation ? kHeavyPreviewSettleDelay : std::chrono::milliseconds{0};
            break;
        case BrowseLoadPolicy::PlaceholderOnly:
            out.route = BrowseRoute::ModelPlaceholder;
            out.runHeavyLoadNow = false;
            break;
        default:
            out.route = BrowseRoute::Reject;
            out.includeInNavigation = false;
            break;
    }
    return out;
}

bool ShouldRunSequenceDetection(const std::wstring& path) {
    const auto ext = qiewer::preview::ProbeExtensionOnly(path);
    // Only host-raster 2D images participate in Qiewer sequence detection. Model3D
    // is a standalone single-file viewer, while PreviewCore-only 2D formats keep
    // ordinary folder navigation but are not sequence candidates.
    return ext.browsePolicy == qiewer::preview::BrowseLoadPolicy::HostRaster;
}

} // namespace qiewer::integration
