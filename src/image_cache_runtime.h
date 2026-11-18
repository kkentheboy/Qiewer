#pragma once

#include "file_identity.h"
#include "image_rendition.h"
#include "image_types.h"
#include "runtime_tuning.h"
#include "ui_async_gate.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <memory>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct ID2D1Bitmap;

namespace fasticc {

struct PrefetchRequest {
    std::wstring path;
    std::uint32_t maximumEdge = 0;
    bool sequenceProxy = false;
    std::uint64_t epoch = 0;
    bool parallelThumbnail = false;
    UiAsyncTicket ticket;
    LogicalPathKey key;
    // Performance evidence only; not scheduling/currentness authority.
    std::uint64_t queuedTick = 0u;
    std::uint32_t fitViewportWidth = 0u;
    std::uint32_t fitViewportHeight = 0u;
    // Optional alternate physical source for a logical viewport target. This is
    // scheduler provenance only: path/key above remain the file the user is
    // navigating to. RAW may point here at its indexed same-stem camera JPEG.
    std::wstring viewportSourcePath;
    LogicalPathKey viewportSourceKey;
    // Requested quality, not commit authority. Fit dimensions also bound the
    // smaller first frame; this request must never count as ViewportReady work.
    bool firstFrameRequest = false;
    // Diagnostic-only monotonic enqueue timestamp (0 when browse diag is off).
    std::int64_t diagQueuedQpc = 0;
    bool heavyRaster = false;
    // Per-path invalidation tokens captured under cacheMutex_ when queued so
    // local delete/undo invalidates only target paths without discarding
    // unrelated in-flight prefetch decodes across the folder.
    std::uint64_t pathInvalidationRevision = 0u;
    std::uint64_t viewportSourcePathInvalidationRevision = 0u;
};

struct PrefetchInFlightState {
    std::uint64_t epoch = 0;
    std::uint32_t maximumEdge = 0;
    bool sequenceProxy = false;
    bool parallelThumbnail = false;
    bool viewportReadyRequest = false;
    bool firstFrameRequest = false;
    LogicalPathKey viewportSourceKey;
    std::uint64_t pathInvalidationRevision = 0u;
    std::uint64_t viewportSourcePathInvalidationRevision = 0u;
    bool invalidated = false;
};

struct GpuFrameEntry {
    ID2D1Bitmap* bitmap = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t bytes = 0;
    std::uint64_t lastUse = 0;
    FileIdentityRecord identity{};
    bool sequence = false;
    bool nativeDetail = false;

    std::weak_ptr<const DecodedImage> payloadBinding{};
    const void* payloadAddress = nullptr;
    bool displayProxy = false;
    std::uint32_t sourceWidth = 0;
    std::uint32_t sourceHeight = 0;
    std::uint32_t maximumDecodedEdge = 0;
    bool fromPsdPreview = false;
    bool fromRawPreview = false;
    RawPreviewAuthority rawPreviewAuthority = RawPreviewAuthority::Unknown;
    bool usedEmbeddedIcc = false;
    bool ignoredBrokenIcc = false;
    bool displayPrepared = false;
};

// A cache entry is usable for a quality request only when its decoded edge
// reaches that request, unless it is a complete/native result.  The latter is
// terminal even when the source itself is smaller than the requested viewport;
// repeatedly asking a small native frame for a larger proxy would otherwise
// create an endless prefetch loop.  Keep this policy next to the two cache
// entry shapes so CPU, GPU and scheduler callers cannot drift apart.
inline bool RasterQualityIsFull(
    std::uint32_t maximumDecodedEdge,
    bool displayProxy,
    bool sequenceProxy = false) noexcept {
    // `sequenceProxy` records the request route. A fallback decoder may carry
    // that bit even when it returned the complete/native source dimensions;
    // the decoded-quality fields, rather than the route bit, decide whether a
    // small native image is terminal.
    (void)sequenceProxy;
    return maximumDecodedEdge == 0u && !displayProxy;
}

inline std::uint32_t RasterQualityDecodedEdge(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t maximumDecodedEdge) noexcept {
    (void)maximumDecodedEdge;
    // The pixels actually present are the evidence. Some bounded adapters
    // retain the requested cap in maximumDecodedEdge even when aspect-ratio
    // rounding produces a smaller longest dimension, so that field must not
    // manufacture quality that the bitmap does not contain.
    return (std::max)(width, height);
}

inline bool RasterQualitySatisfies(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t maximumDecodedEdge,
    bool displayProxy,
    bool sequenceProxy,
    std::uint32_t requestedEdge) noexcept {
    if (RasterQualityIsFull(maximumDecodedEdge, displayProxy, sequenceProxy)) return true;
    if (requestedEdge == 0u) return false;
    return RasterQualityDecodedEdge(width, height, maximumDecodedEdge) >= requestedEdge;
}

inline bool RasterQualitySatisfies(
    const DecodedImage& image,
    std::uint32_t requestedEdge) noexcept {
    return RasterQualitySatisfies(
        image.width, image.height, image.maximumDecodedEdge,
        image.displayProxy, image.sequenceProxy, requestedEdge);
}

inline bool RasterQualitySatisfies(
    const GpuFrameEntry& entry,
    std::uint32_t requestedEdge) noexcept {
    return RasterQualitySatisfies(
        entry.width, entry.height, entry.maximumDecodedEdge,
        entry.displayProxy, false, requestedEdge);
}

inline bool RasterQualityStrictlyDominates(
    const GpuFrameEntry& existing,
    const GpuFrameEntry& incoming) noexcept {
    const bool existingFull = RasterQualityIsFull(
        existing.maximumDecodedEdge, existing.displayProxy);
    const bool incomingFull = RasterQualityIsFull(
        incoming.maximumDecodedEdge, incoming.displayProxy);
    if (existingFull != incomingFull) return existingFull;
    if (existingFull) return false;
    return RasterQualityDecodedEdge(
               existing.width, existing.height, existing.maximumDecodedEdge) >
        RasterQualityDecodedEdge(
            incoming.width, incoming.height, incoming.maximumDecodedEdge);
}

inline bool MatchesGpuFrameVariant(
    const GpuFrameEntry& entry,
    const DecodedImage& image) noexcept {
    if (entry.width != image.width || entry.height != image.height) return false;
    if (entry.displayProxy != image.displayProxy) return false;
    if (entry.sourceWidth != image.sourceWidth || entry.sourceHeight != image.sourceHeight) return false;
    if (entry.maximumDecodedEdge != image.maximumDecodedEdge) return false;
    if (entry.fromPsdPreview != image.fromPsdPreview) return false;
    if (entry.fromRawPreview != image.fromRawPreview) return false;
    if (entry.usedEmbeddedIcc != image.usedEmbeddedIcc) return false;
    if (entry.ignoredBrokenIcc != image.ignoredBrokenIcc) return false;
    const bool imageDisplayPrepared = !image.displayPixels.empty() ||
        image.displayColor.state == ColorState::DisplayPrepared;
    if (entry.displayPrepared != imageDisplayPrepared) return false;
    return true;
}

inline bool CanReuseRawPreview(
    RawPreviewAuthority authority,
    const FileIdentityRecord& storedIdentity,
    const FileIdentityRecord& currentIdentity,
    std::uint32_t requestedQuality = 0u,
    const DecodedImage* preview = nullptr) noexcept {
    if (authority != RawPreviewAuthority::ValidatedEmbedded &&
        authority != RawPreviewAuthority::ValidatedLibRaw) {
        return false;
    }
    if (!storedIdentity.valid || !currentIdentity.valid) return false;
    if (!SameFileIdentity(storedIdentity, currentIdentity)) return false;
    if (!preview || !preview->fromRawPreview || !preview->displayProxy) return false;
    if (preview->width == 0u || preview->height == 0u) return false;

    const std::uint64_t pixelCount = static_cast<std::uint64_t>(preview->width) *
        static_cast<std::uint64_t>(preview->height);
    if (pixelCount > (std::numeric_limits<std::uint64_t>::max)() / 4u) return false;
    const std::uint64_t required64 = pixelCount * 4u;
    if (required64 > static_cast<std::uint64_t>((std::numeric_limits<std::size_t>::max)())) return false;
    const std::size_t required = static_cast<std::size_t>(required64);
    // Explicit identity display reuses complete sRGB bytes. Empty pixels alone
    // never prove preparation; a failed/unknown transform still fails closed.
    const bool identityDisplay = preview->displayPixels.empty() &&
        preview->displayColor.state == ColorState::DisplayPrepared &&
        preview->displayColor.encoding == ColorEncoding::SRGB &&
        preview->displayColor.profile.kind == ColorProfileKind::StandardSRGB;
    if (preview->srgbPixels.size() < required ||
        (preview->displayPixels.size() < required && !identityDisplay)) return false;

    const std::uint32_t decodedEdge = (std::max)(preview->width, preview->height);
    if (requestedQuality != 0u && decodedEdge < requestedQuality) return false;
    if (preview->sourceWidth != 0u && preview->width > preview->sourceWidth) return false;
    if (preview->sourceHeight != 0u && preview->height > preview->sourceHeight) return false;
    return true;
}

struct RawPreviewAuthoritySlot {
    std::weak_ptr<const DecodedImage> payload;
    RawPreviewAuthority authority = RawPreviewAuthority::Unknown;
};

// Terminal best-effort RAW preview for only one file identity / epoch / quality.
struct RawViewportSaturation {
    FileIdentityRecord identity{};
    LogicalPathKey viewportSourceKey;
    std::uint64_t epoch = 0u;
    std::uint32_t requestedEdge = 0u;
};

inline bool MatchesGpuFramePayload(
    const GpuFrameEntry& entry,
    const std::shared_ptr<DecodedImage>& image) noexcept {
    if (!image) return false;
    if (!MatchesGpuFrameVariant(entry, *image)) return false;
    auto locked = entry.payloadBinding.lock();
    if (locked) {
        if (locked.get() != image.get()) return false;
        if (entry.fromRawPreview &&
            entry.rawPreviewAuthority != RawPreviewAuthority::ValidatedEmbedded &&
            entry.rawPreviewAuthority != RawPreviewAuthority::ValidatedLibRaw) {
            return false;
        }
        return true;
    }
    if (entry.payloadAddress != nullptr && entry.payloadAddress != static_cast<const void*>(image.get())) {
        return false;
    }
    if (image->fromPsdPreview || entry.fromPsdPreview || image->fromRawPreview || entry.fromRawPreview) {
        return false;
    }
    return true;
}

struct GpuStoreResult {
    bool replaced = false;
    bool previousReady = false;
    bool storedReady = false;
};

struct GpuEvictionResult {
    std::size_t removedEntries = 0u;
    std::size_t removedReadySequenceFrames = 0u;

    bool Any() const noexcept { return removedEntries != 0u; }
};

struct CpuCacheLookupResult {
    std::shared_ptr<DecodedImage> image;
    bool staleIdentity = false;
};

struct CpuProxyLookupResult {
    std::shared_ptr<DecodedImage> image;
    FileIdentityRecord identity{};
};

struct CpuNativeLookupResult {
    std::shared_ptr<DecodedImage> image;
    FileIdentityRecord identity{};
};

struct TrimOutcome {
    std::size_t beforeBytes = 0u;
    std::size_t afterBytes = 0u;
    std::size_t stillOverBytes = 0u;

    bool OverLimit() const noexcept { return stillOverBytes != 0u; }
};

enum class TrimPressureMode {
    Soft,
    Hard
};

// Owns the normal decoded-image cache, speculative prefetch scheduler state and
// rendered-frame cache. The window coordinates policy, but the cache's mutable
// storage, worker resources and cancellation epoch no longer belong to ViewerApp.
class ImageCacheRuntime {
public:
    // A deliberately narrow cross-owner synchronization capability for the
    // ViewerApp thumbnail sidecar. It keeps the runtime's existing cache
    // mutex locked but exposes only the two predicates needed by that owner;
    // the API exposes neither the mutex nor a generic callback operation.
    class ThumbnailSyncLease {
    public:
        ThumbnailSyncLease(const ThumbnailSyncLease&) = delete;
        ThumbnailSyncLease& operator=(const ThumbnailSyncLease&) = delete;
        ThumbnailSyncLease(ThumbnailSyncLease&&) = delete;
        ThumbnailSyncLease& operator=(ThumbnailSyncLease&&) = delete;

        bool IsPresentationProtected(const LogicalPathKey& path) const noexcept;
        bool IsPrefetchEpochCurrent(std::uint64_t epoch) const noexcept;
        bool IsPathRevisionCurrent(
            const LogicalPathKey& path,
            std::uint64_t expectedRevision) const noexcept;

    private:
        friend class ImageCacheRuntime;
        explicit ThumbnailSyncLease(ImageCacheRuntime& owner);

        ImageCacheRuntime* owner_;
        std::unique_lock<std::mutex> lock_;
    };

    static std::size_t ImageByteSize(const std::shared_ptr<DecodedImage>& image) noexcept {
        if (!image) return 0u;
        std::size_t total = image->srgbPixels.size() + image->displayPixels.size();
        for (const auto& frame : image->animationSrgbFrames) total += frame.size();
        for (const auto& frame : image->animationDisplayFrames) total += frame.size();
        total += image->animationDelaysMs.size() * sizeof(std::uint32_t);
        return total;
    }

    CpuCacheLookupResult LookupCpuImage(
        const LogicalPathKey& path,
        const FileIdentityRecord& currentIdentity,
        bool allowSequenceProxy = true) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = cpuCache_.find(path);
        if (found == cpuCache_.end() || !found->second) return {};
        const auto storedIdentity = cacheIdentity_.find(path);
        if (!currentIdentity.valid) return {};
        if (storedIdentity == cacheIdentity_.end() ||
            !SameFileIdentity(currentIdentity, storedIdentity->second)) {
            EraseCpuPathLocked(path);
            return {nullptr, true};
        }
        if (!allowSequenceProxy && found->second->sequenceProxy) return {};
        cacheLastUse_[path] = ++cacheUseCounter_;
        return {found->second, false};
    }

    // Animation callers need a lookup that understands the two CPU quality
    // slots.  A FirstFrameOnly decode is intentionally stored as an animation
    // source proxy, while a complete playable decode may be retained in the
    // other slot when it is smaller than that proxy.  Do not let the generic
    // slot order turn the partial source back into the foreground choice.
    // Geometry/readiness remains the viewer's policy; this method only picks an
    // animation payload and prefers a playable payload over a partial one.
    CpuProxyLookupResult LookupAnimationCpuImage(
        const LogicalPathKey& path,
        const FileIdentityRecord& currentIdentity) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (!currentIdentity.valid) return {};
        const auto identityFound = cacheIdentity_.find(path);
        if (identityFound == cacheIdentity_.end() ||
            !SameFileIdentity(currentIdentity, identityFound->second)) {
            EraseCpuPathLocked(path);
            return {};
        }

        std::shared_ptr<DecodedImage> playable;
        std::shared_ptr<DecodedImage> partial;
        const auto consider = [&](const auto& entries) {
            const auto found = entries.find(path);
            if (found == entries.end() || !found->second) return;
            const auto& image = found->second;
            if (image->sequenceProxy || image->editPreview || image->progressiveDraft) return;
            if (!image->animationSource && !image->IsAnimated()) return;
            if (image->IsAnimated()) {
                if (!playable) playable = image;
            } else if (!partial) {
                partial = image;
            }
        };
        // Search both slots before choosing.  The proxy slot is not a quality
        // authority for animated sources: a smaller complete animation wins.
        consider(cpuProxyCache_);
        consider(cpuCache_);
        const auto selected = playable ? playable : partial;
        if (!selected) return {};
        cacheLastUse_[path] = ++cacheUseCounter_;
        return {selected, identityFound->second};
    }

    bool StoreCpuImage(
        const LogicalPathKey& path,
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord& identity,
        bool makeCurrent = true,
        RawPreviewAuthority rawAuthority = RawPreviewAuthority::Unknown) {
        if (!image || path.empty() || !identity.valid) return false;
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return StoreCpuImageLocked(path, image, identity, makeCurrent, rawAuthority);
    }

    // Prefetch workers do not own cache invalidation. The UI owner advances the
    // existing prefetch epoch while holding the same cache mutex used here;
    // checking the epoch and admitting the payload under one lock prevents an
    // invalidated RAW/JPG producer from re-inserting its old logical alias.
    bool StoreCpuImageIfPrefetchCurrent(
        const LogicalPathKey& path,
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord& identity,
        std::uint64_t epoch,
        bool makeCurrent = false,
        RawPreviewAuthority rawAuthority = RawPreviewAuthority::Unknown,
        std::uint64_t expectedPathRevision = (std::numeric_limits<std::uint64_t>::max)(),
        const LogicalPathKey& viewportSourceKey = {},
        std::uint64_t expectedViewportSourceRevision = (std::numeric_limits<std::uint64_t>::max)()) {
        if (!image || path.empty() || !identity.valid) return false;
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (stopPrefetch_ || epoch != prefetchEpoch_.load(std::memory_order_acquire)) return false;
        if (expectedPathRevision != (std::numeric_limits<std::uint64_t>::max)() &&
            PathInvalidationRevisionLocked(path) != expectedPathRevision) {
            return false;
        }
        if (!viewportSourceKey.empty() &&
            expectedViewportSourceRevision != (std::numeric_limits<std::uint64_t>::max)() &&
            PathInvalidationRevisionLocked(viewportSourceKey) != expectedViewportSourceRevision) {
            return false;
        }
        const auto inFlight = prefetchInFlight_.find(path);
        if (inFlight != prefetchInFlight_.end() && inFlight->second.invalidated) {
            return false;
        }
        return StoreCpuImageLocked(path, image, identity, makeCurrent, rawAuthority);
    }

private:
    bool StoreCpuImageLocked(
        const LogicalPathKey& path,
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord& identity,
        bool makeCurrent,
        RawPreviewAuthority rawAuthority) {
        const bool proxyQuality = image->displayProxy || image->sequenceProxy;
        const bool isCurrentTarget = makeCurrent || path == currentCachePath_ ||
            (!activePresentationPath_.empty() && path == activePresentationPath_);

        if (!proxyQuality && !isCurrentTarget) {
            // Admission uses the effective CPU-owner quota when the ViewerApp
            // has supplied one.  The total configured cache remains the
            // fallback for standalone/runtime tests that do not register the
            // owner.
            const std::size_t configuredLimit = maximumCacheBytes_.load();
            const std::size_t effectiveLimit = cpuAdmissionBytes_.load();
            const std::size_t limit = effectiveLimit != 0u ? effectiveLimit : configuredLimit;
            if (cacheBytes_ > limit) {
                return false;
            }
            const std::size_t imageBytes = ImageByteSize(image);
            if (imageBytes > limit / 2u && cacheBytes_ + imageBytes > limit * 120u / 100u) {
                return false;
            }
        }

        const auto storedIdentity = cacheIdentity_.find(path);
        if (storedIdentity != cacheIdentity_.end() && storedIdentity->second.valid && identity.valid &&
            !SameFileIdentity(storedIdentity->second, identity)) {
            EraseCpuPathLocked(path);
        }

        auto existing = cpuCache_.find(path);
        if (proxyQuality) {
            const auto resident = cpuProxyCache_.find(path);
            const bool residentAnimation = resident != cpuProxyCache_.end() && resident->second &&
                (resident->second->animationSource || resident->second->IsAnimated());
            const bool incomingAnimation = image->animationSource || image->IsAnimated();
            const bool residentPlayableAnimation = residentAnimation && resident->second->IsAnimated();
            const bool incomingPlayableAnimation = incomingAnimation && image->IsAnimated();
            const bool incomingPlayableReplacesPartial = incomingPlayableAnimation &&
                residentAnimation && !residentPlayableAnimation;
            if (residentPlayableAnimation && incomingAnimation && !incomingPlayableAnimation) {
                // A late FirstFrameOnly result may be larger, but it is still
                // incomplete and must not downgrade a playable animation.
                cacheLastUse_[path] = ++cacheUseCounter_;
                if (makeCurrent) currentCachePath_ = path;
                return true;
            }
            if (resident != cpuProxyCache_.end() && resident->second &&
                resident->second->sequenceProxy && image->sequenceProxy &&
                !resident->second->editPreview && !resident->second->fromRawPreview &&
                !resident->second->progressiveDraft && !image->editPreview &&
                !image->fromRawPreview && !image->progressiveDraft &&
                !incomingPlayableReplacesPartial &&
                resident->second->sourceWidth == image->sourceWidth &&
                resident->second->sourceHeight == image->sourceHeight &&
                resident->second->displayProxy == image->displayProxy &&
                RasterQualityDecodedEdge(
                    resident->second->width, resident->second->height,
                    resident->second->maximumDecodedEdge) >=
                    RasterQualityDecodedEdge(
                        image->width, image->height, image->maximumDecodedEdge)) {
                // A late lower/equal proxy from an older queue demand must not
                // overwrite the upgrade retained in the proxy slot.
                cacheLastUse_[path] = ++cacheUseCounter_;
                if (makeCurrent) currentCachePath_ = path;
                return true;
            }
            if (resident != cpuProxyCache_.end() && resident->second &&
                !image->editPreview && !image->fromRawPreview && !image->sequenceProxy &&
                !resident->second->editPreview &&
                !resident->second->fromRawPreview && !resident->second->sequenceProxy &&
                !resident->second->progressiveDraft &&
                !incomingPlayableReplacesPartial &&
                resident->second->sourceWidth == image->sourceWidth &&
                resident->second->sourceHeight == image->sourceHeight &&
                resident->second->width >= image->width && resident->second->height >= image->height &&
                (resident->second->width > image->width || resident->second->height > image->height ||
                 (resident->second->maximumDecodedEdge > image->maximumDecodedEdge && image->maximumDecodedEdge != 0u))) {
                // A late FastView or smaller proxy must not downgrade a resident Viewport Ready slot.
                cacheLastUse_[path] = ++cacheUseCounter_;
                if (makeCurrent) currentCachePath_ = path;
                return true;
            }
            if (resident != cpuProxyCache_.end() && resident->second &&
                image->fromRawPreview && resident->second->fromRawPreview &&
                !image->editPreview && !image->sequenceProxy &&
                resident->second->sourceWidth == image->sourceWidth &&
                resident->second->sourceHeight == image->sourceHeight &&
                resident->second->width >= image->width &&
                resident->second->height >= image->height &&
                (resident->second->width > image->width ||
                 resident->second->height > image->height ||
                 (resident->second->maximumDecodedEdge > image->maximumDecodedEdge &&
                  image->maximumDecodedEdge != 0u))) {
                // A late smaller RAW preview must not replace a larger
                // same-source payload whose authority is still bound to it.
                cacheLastUse_[path] = ++cacheUseCounter_;
                if (makeCurrent) currentCachePath_ = path;
                return true;
            }
            // Retain the proxy even if a full-size version was cached: it's a
            // fast-browse/pressure fallback and must not be overwritten by Full.
            cpuProxyCache_[path] = image;
            if (existing == cpuCache_.end() || !existing->second ||
                (incomingPlayableReplacesPartial && existing->second->animationSource &&
                 !existing->second->IsAnimated()) ||
                ((existing->second->displayProxy || existing->second->sequenceProxy) &&
                 (existing->second->width <= image->width && existing->second->height <= image->height))) {
                cpuCache_[path] = image;
            }
        } else {
            // Preserve an already-decoded proxy alongside Native instead of making
            // the two quality levels compete for the same slot.
            if (existing != cpuCache_.end() && existing->second &&
                (existing->second->displayProxy || existing->second->sequenceProxy)) {
                cpuProxyCache_[path] = existing->second;
            }
            cpuCache_[path] = image;
        }

        // A payload may be retained by both quality maps or by more than one
        // logical alias.  Recompute the owner total by payload address so the
        // same shared allocation is counted once within this cache owner.
        cacheBytes_ = CalculateCpuBytesLocked();
        if (identity.valid) cacheIdentity_[path] = identity;
        else cacheIdentity_.erase(path);
        // Authority belongs to the actual RAW preview payload, not to the path
        // as a whole. A native/full image may coexist with a retained preview;
        // storing that native slot with the default Unknown authority must not
        // erase the retained preview's trust. Conversely, every new RAW
        // preview, including an Unknown/Shell result, replaces the slot so a
        // stale validated payload can never authorize a different object.
        if (image->fromRawPreview) {
            rawPreviewAuthority_[path] = RawPreviewAuthoritySlot{
                std::weak_ptr<const DecodedImage>(image), rawAuthority};
        } else if (proxyQuality) {
            // A non-RAW proxy now occupies the proxy quality slot. Do not leave
            // a RAW authority attached to that path for a later lookup.
            rawPreviewAuthority_.erase(path);
        }
        cacheLastUse_[path] = ++cacheUseCounter_;
        if (makeCurrent) currentCachePath_ = path;
        return true;
    }

public:

    TrimOutcome TrimCpuCache(
        std::size_t itemLimit,
        std::size_t byteLimit,
        TrimPressureMode pressureMode = TrimPressureMode::Soft,
        std::vector<std::wstring>* diagEvicted = nullptr) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const std::size_t beforeBytes = cacheBytes_;

        auto isCurrentOrActive = [&](const LogicalPathKey& path) noexcept {
            if (path == currentCachePath_) return true;
            if (!activePresentationPath_.empty() && path == activePresentationPath_) return true;
            return false;
        };

        // 1. Native eviction/downgrade: First drop Native while retaining the bounded proxy
        // whenever one exists. This is the central two-level cache invariant.
        while (cacheBytes_ > byteLimit) {
            auto chooseNative = [&](bool allowProtected, bool oversizeOnly) {
                auto selected = cpuCache_.end();
                std::uint64_t selectedUse = (std::numeric_limits<std::uint64_t>::max)();
                std::size_t selectedBytes = 0u;
                const std::size_t oversizeThreshold = byteLimit == 0u
                    ? 0u : std::max<std::size_t>(1u, byteLimit / 4u);
                for (auto iterator = cpuCache_.begin(); iterator != cpuCache_.end(); ++iterator) {
                    if (!iterator->second || iterator->second->displayProxy || iterator->second->sequenceProxy) continue;
                    if (isCurrentOrActive(iterator->first)) continue;
                    const bool isNeighbour = neighbourCachePaths_.find(iterator->first) != neighbourCachePaths_.end();
                    const bool isProtected = protectedCachePaths_.find(iterator->first) != protectedCachePaths_.end();
                    if ((isNeighbour || isProtected) && !allowProtected) continue;
                    const std::size_t bytes = ImageByteSize(iterator->second);
                    if (oversizeOnly && bytes <= oversizeThreshold) continue;
                    const auto use = cacheLastUse_.find(iterator->first);
                    const std::uint64_t useValue = use == cacheLastUse_.end() ? 0u : use->second;
                    if (selected == cpuCache_.end() || useValue < selectedUse ||
                        (useValue == selectedUse && bytes > selectedBytes)) {
                        selected = iterator;
                        selectedUse = useValue;
                        selectedBytes = bytes;
                    }
                }
                return selected;
            };

            auto native = chooseNative(false, true);
            if (native == cpuCache_.end()) native = chooseNative(false, false);
            if (native == cpuCache_.end()) native = chooseNative(true, true);
            if (native == cpuCache_.end()) native = chooseNative(true, false);
            if (native == cpuCache_.end()) break;

            const LogicalPathKey path = native->first;
            if (diagEvicted) diagEvicted->push_back(L"native:" + path.DisplayPath());
            const auto proxy = cpuProxyCache_.find(path);
            if (proxy != cpuProxyCache_.end() && proxy->second) {
                native->second = proxy->second;
            } else {
                cpuCache_.erase(native);
                cacheIdentity_.erase(path);
                cacheLastUse_.erase(path);
                rawPreviewAuthority_.erase(path);
            }
            cacheBytes_ = CalculateCpuBytesLocked();
        }

        // 2. Whole-path/proxy eviction when bytes still exceed limit (fixes the all-proxy break gap).
        // Eviction order:
        //   Tier 1: Unprotected, non-neighbour entries (ordinary LRU).
        //   Tier 2: Protected distant/warm-window prefetch outside the current hot ring.
        //   Tier 3: Non-current hot-ring neighbour (current policy: N+/-1 and N+/-2) Viewport Ready entries after
        //           lower-value entries are exhausted.  Soft pressure may
        //           release them under residual overage; Hard uses the same
        //           ordering without treating neighbours as a floor.
        // Current presentation and current proxy floor are strictly immune.
        // Both pressure modes use the same safe tier ordering here.  The
        // caller still communicates whether reclaim was requested as Soft or
        // Hard, while neither mode may bypass current/active floors.
        (void)pressureMode;
        while (cacheBytes_ > byteLimit) {
            auto chooseEntryToEvict = [&]() {
                // Tier 1: Unprotected, non-neighbour
                auto bestCandidate = cpuCache_.end();
                std::uint64_t bestUse = (std::numeric_limits<std::uint64_t>::max)();
                for (auto iterator = cpuCache_.begin(); iterator != cpuCache_.end(); ++iterator) {
                    if (isCurrentOrActive(iterator->first)) continue;
                    const bool isNeighbour = neighbourCachePaths_.find(iterator->first) != neighbourCachePaths_.end();
                    const bool isProtected = protectedCachePaths_.find(iterator->first) != protectedCachePaths_.end();
                    if (isNeighbour || isProtected) continue;
                    const auto use = cacheLastUse_.find(iterator->first);
                    const std::uint64_t useValue = use == cacheLastUse_.end() ? 0u : use->second;
                    if (bestCandidate == cpuCache_.end() || useValue < bestUse) {
                        bestCandidate = iterator;
                        bestUse = useValue;
                    }
                }
                if (bestCandidate != cpuCache_.end()) return bestCandidate;

                // Tier 2: Protected distant/warm-window prefetch outside the hot ring
                for (auto iterator = cpuCache_.begin(); iterator != cpuCache_.end(); ++iterator) {
                    if (isCurrentOrActive(iterator->first)) continue;
                    const bool isNeighbour = neighbourCachePaths_.find(iterator->first) != neighbourCachePaths_.end();
                    if (isNeighbour) continue;
                    const auto use = cacheLastUse_.find(iterator->first);
                    const std::uint64_t useValue = use == cacheLastUse_.end() ? 0u : use->second;
                    if (bestCandidate == cpuCache_.end() || useValue < bestUse) {
                        bestCandidate = iterator;
                        bestUse = useValue;
                    }
                }
                if (bestCandidate != cpuCache_.end()) return bestCandidate;

                // Tier 3: Hot-ring neighbour Viewport Ready after lower-value
                // entries.  Neighbours are a priority, not a permanent pin.
                for (auto iterator = cpuCache_.begin(); iterator != cpuCache_.end(); ++iterator) {
                    if (isCurrentOrActive(iterator->first)) continue;
                    const auto use = cacheLastUse_.find(iterator->first);
                    const std::uint64_t useValue = use == cacheLastUse_.end() ? 0u : use->second;
                    if (bestCandidate == cpuCache_.end() || useValue < bestUse) {
                        bestCandidate = iterator;
                        bestUse = useValue;
                    }
                }
                return bestCandidate;
            };

            auto candidate = chooseEntryToEvict();
            if (candidate == cpuCache_.end()) {
                // Only current presentation or immutable floor remains; stop and report residual overage.
                break;
            }
            if (diagEvicted) diagEvicted->push_back(L"bytes:" + candidate->first.DisplayPath());
            EraseCpuPathLocked(candidate->first);
        }

        // 3. Item count pressure (path-count limit)
        while (cpuCache_.size() > itemLimit) {
            auto choosePath = [&](bool allowProtected, bool allowNeighbours) {
                auto selected = cpuCache_.end();
                std::uint64_t selectedUse = (std::numeric_limits<std::uint64_t>::max)();
                for (auto iterator = cpuCache_.begin(); iterator != cpuCache_.end(); ++iterator) {
                    if (isCurrentOrActive(iterator->first)) continue;
                    const bool isNeighbour = neighbourCachePaths_.find(iterator->first) != neighbourCachePaths_.end();
                    const bool isProtected = protectedCachePaths_.find(iterator->first) != protectedCachePaths_.end();
                    if (isNeighbour && !allowNeighbours) continue;
                    if (isProtected && !allowProtected) continue;
                    const auto use = cacheLastUse_.find(iterator->first);
                    const std::uint64_t useValue = use == cacheLastUse_.end() ? 0u : use->second;
                    if (selected == cpuCache_.end() || useValue < selectedUse) {
                        selected = iterator;
                        selectedUse = useValue;
                    }
                }
                return selected;
            };
            auto selected = choosePath(false, false);
            if (selected == cpuCache_.end()) selected = choosePath(true, false);
            if (selected == cpuCache_.end()) selected = choosePath(true, true);
            if (selected == cpuCache_.end()) break;
            if (diagEvicted) diagEvicted->push_back(L"item:" + selected->first.DisplayPath());
            EraseCpuPathLocked(selected->first);
        }

        TrimOutcome outcome;
        outcome.beforeBytes = beforeBytes;
        outcome.afterBytes = cacheBytes_;
        outcome.stillOverBytes = cacheBytes_ > byteLimit ? (cacheBytes_ - byteLimit) : 0u;
        return outcome;
    }

    RawPreviewAuthority LookupRawPreviewAuthority(
        const LogicalPathKey& path,
        const DecodedImage* payload = nullptr) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = rawPreviewAuthority_.find(path);
        if (found == rawPreviewAuthority_.end()) return RawPreviewAuthority::Unknown;
        const auto retained = found->second.payload.lock();
        if (!retained || (payload != nullptr && retained.get() != payload)) {
            return RawPreviewAuthority::Unknown;
        }
        return found->second.authority;
    }

    bool CanReuseRawPreview(
        const LogicalPathKey& path,
        const FileIdentityRecord& currentIdentity,
        std::uint32_t requestedQuality = 0u) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto authIt = rawPreviewAuthority_.find(path);
        if (authIt == rawPreviewAuthority_.end()) return false;
        const auto idIt = cacheIdentity_.find(path);
        if (idIt == cacheIdentity_.end()) return false;
        const auto retained = authIt->second.payload.lock();
        if (!retained) return false;

        // Native and ViewportReady RAW payloads may coexist. Authority is bound
        // to the exact preview object, so prefer the retained proxy slot when it
        // owns that object instead of assuming cpuCache_ is still the preview.
        const DecodedImage* preview = nullptr;
        const auto proxyIt = cpuProxyCache_.find(path);
        if (proxyIt != cpuProxyCache_.end() && proxyIt->second &&
            proxyIt->second.get() == retained.get()) {
            preview = proxyIt->second.get();
        } else {
            const auto imageIt = cpuCache_.find(path);
            if (imageIt != cpuCache_.end() && imageIt->second &&
                imageIt->second.get() == retained.get()) {
                preview = imageIt->second.get();
            }
        }
        if (!preview) return false;
        return fasticc::CanReuseRawPreview(
            authIt->second.authority, idIt->second, currentIdentity, requestedQuality, preview);
    }

    // Untrusted or smaller-than-viewport RAW previews must never restart
    // speculative decoding indefinitely. This marker only stops background
    // scheduling; it does NOT grant any RAW display/cache reuse authority.
    void RecordRawViewportSaturation(
        const LogicalPathKey& path, const FileIdentityRecord& identity,
        std::uint64_t epoch, std::uint32_t requestedEdge,
        const LogicalPathKey& viewportSourceKey = {}) {
        if (path.empty() || !identity.valid || requestedEdge == 0u) return;
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (epoch != prefetchEpoch_.load(std::memory_order_acquire)) return;
        const auto found = rawViewportSaturations_.find(path);
        if (found != rawViewportSaturations_.end() &&
            found->second.epoch == epoch &&
            SameFileIdentity(found->second.identity, identity) &&
            found->second.viewportSourceKey == viewportSourceKey &&
            found->second.requestedEdge >= requestedEdge) {
            return;
        }
        rawViewportSaturations_[path] = {identity, viewportSourceKey, epoch, requestedEdge};
    }

    bool RawViewportSaturated(
        const LogicalPathKey& path, const FileIdentityRecord& identity,
        std::uint64_t epoch, std::uint32_t requestedEdge,
        const LogicalPathKey& viewportSourceKey = {}) const {
        if (!identity.valid || requestedEdge == 0u) return false;
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return RawViewportSaturatedLocked(
            path, identity, epoch, requestedEdge, viewportSourceKey);
    }

    FileIdentityRecord CachedIdentitySnapshot(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = cacheIdentity_.find(path);
        return found == cacheIdentity_.end() ? FileIdentityRecord{} : found->second;
    }

    std::vector<std::pair<std::wstring, FileIdentityRecord>> CacheIdentitySnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        std::vector<std::pair<std::wstring, FileIdentityRecord>> snapshot;
        snapshot.reserve(cacheIdentity_.size());
        for (const auto& item : cacheIdentity_) snapshot.emplace_back(item.first.DisplayPath(), item.second);
        return snapshot;
    }

    void AdvancePathInvalidationRevisions(const std::unordered_set<LogicalPathKey>& keys) {
        if (keys.empty()) return;
        std::lock_guard<std::mutex> lock(cacheMutex_);
        for (const auto& key : keys) {
            if (!key.empty()) ++pathInvalidationRevisions_[key];
        }
        for (auto& item : prefetchInFlight_) {
            if (keys.find(item.first) != keys.end() ||
                (!item.second.viewportSourceKey.empty() &&
                 keys.find(item.second.viewportSourceKey) != keys.end())) {
                item.second.invalidated = true;
            }
        }
        prefetchQueue_.erase(std::remove_if(prefetchQueue_.begin(), prefetchQueue_.end(),
            [&](const PrefetchRequest& request) {
                return keys.find(request.key) != keys.end() ||
                    (!request.viewportSourceKey.empty() &&
                     keys.find(request.viewportSourceKey) != keys.end());
            }), prefetchQueue_.end());
    }

    bool IsPrefetchPathCurrent(
        const LogicalPathKey& path,
        std::uint64_t expectedPathRevision,
        const LogicalPathKey& viewportSourceKey = {},
        std::uint64_t expectedViewportSourceRevision = 0u) const noexcept {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (PathInvalidationRevisionLocked(path) != expectedPathRevision) return false;
        if (!viewportSourceKey.empty() &&
            PathInvalidationRevisionLocked(viewportSourceKey) != expectedViewportSourceRevision) {
            return false;
        }
        const auto inFlight = prefetchInFlight_.find(path);
        if (inFlight != prefetchInFlight_.end() && inFlight->second.invalidated) return false;
        return true;
    }

    template <typename Predicate>
    void InvalidateCpuPaths(Predicate&& predicate) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        std::vector<LogicalPathKey> paths;
        paths.reserve(cpuCache_.size());
        for (const auto& item : cpuCache_) {
            if (predicate(item.first)) {
                paths.push_back(item.first);
                ++pathInvalidationRevisions_[item.first];
            }
        }
        for (const auto& item : cpuProxyCache_) {
            if (predicate(item.first)) ++pathInvalidationRevisions_[item.first];
        }
        for (auto& item : prefetchInFlight_) {
            if (predicate(item.first) ||
                (!item.second.viewportSourceKey.empty() &&
                 predicate(item.second.viewportSourceKey))) {
                item.second.invalidated = true;
                ++pathInvalidationRevisions_[item.first];
            }
        }
        for (const auto& path : paths) EraseCpuPathLocked(path);
        prefetchQueue_.erase(std::remove_if(prefetchQueue_.begin(), prefetchQueue_.end(),
            [&](const PrefetchRequest& request) {
                const bool match = predicate(request.key) ||
                    (!request.viewportSourceKey.empty() && predicate(request.viewportSourceKey));
                if (match) ++pathInvalidationRevisions_[request.key];
                return match;
            }), prefetchQueue_.end());
        const auto eraseMatching = [&](auto& entries) {
            for (auto it = entries.begin(); it != entries.end();)
                it = predicate(it->first) ? entries.erase(it) : std::next(it);
        };
        eraseMatching(prefetchFailedEpoch_);
        eraseMatching(prefetchFailureAttempts_);
        eraseMatching(prefetchRetryAfterTick_);
        eraseMatching(rawViewportSaturations_);
        for (auto it = rawPreviewAuthority_.begin(); it != rawPreviewAuthority_.end();)
            it = predicate(it->first) ? rawPreviewAuthority_.erase(it) : std::next(it);
        for (auto it = sequenceFailedPaths_.begin(); it != sequenceFailedPaths_.end();) {
            if (predicate(*it)) {
                it = sequenceFailedPaths_.erase(it);
                sequenceFailedCount_.fetch_sub(1u, std::memory_order_relaxed);
            } else ++it;
        }
        // Keep active ownership until the original worker completes/unwinds.
        for (auto iterator = protectedCachePaths_.begin(); iterator != protectedCachePaths_.end();) {
            iterator = predicate(*iterator) ? protectedCachePaths_.erase(iterator) : std::next(iterator);
        }
        for (auto iterator = neighbourCachePaths_.begin(); iterator != neighbourCachePaths_.end();) {
            iterator = predicate(*iterator) ? neighbourCachePaths_.erase(iterator) : std::next(iterator);
        }
        if (!currentCachePath_.empty() && predicate(currentCachePath_)) currentCachePath_.clear();
    }

    bool EraseSequenceProxyCpuImage(
        const LogicalPathKey& path) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (!currentCachePath_.empty() && path == currentCachePath_) return false;
        const auto found = cpuCache_.find(path);
        if (found == cpuCache_.end() || !found->second || !found->second->sequenceProxy) return false;
        EraseCpuPathLocked(path);
        return true;
    }

    CpuProxyLookupResult LookupInteractiveDisplayProxy(
        const LogicalPathKey& path, const FileIdentityRecord& currentIdentity) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto identityFound = cacheIdentity_.find(path);
        if (!currentIdentity.valid) return {};
        if (identityFound == cacheIdentity_.end() || !SameFileIdentity(currentIdentity, identityFound->second)) {
            EraseCpuPathLocked(path);
            return {};
        }
        auto proxy = cpuProxyCache_.find(path);
        if (proxy != cpuProxyCache_.end() && proxy->second && proxy->second->displayProxy) {
            cacheLastUse_[path] = ++cacheUseCounter_;
            return {proxy->second, identityFound->second};
        }
        const auto found = cpuCache_.find(path);
        if (found == cpuCache_.end() || !found->second || !found->second->displayProxy) return {};
        cacheLastUse_[path] = ++cacheUseCounter_;
        return {found->second, identityFound->second};
    }

    CpuNativeLookupResult LookupNativeCpuImage(
        const LogicalPathKey& path,
        const FileIdentityRecord& currentIdentity) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = cpuCache_.find(path);
        if (found == cpuCache_.end() || !found->second ||
            found->second->displayProxy || found->second->sequenceProxy) return {};
        const auto identityFound = cacheIdentity_.find(path);
        if (!currentIdentity.valid) return {};
        if (identityFound == cacheIdentity_.end() ||
            !SameFileIdentity(currentIdentity, identityFound->second)) {
            EraseCpuPathLocked(path);
            return {};
        }
        cacheLastUse_[path] = ++cacheUseCounter_;
        return {found->second, identityFound->second};
    }

    void RecalculateCpuBytes() {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        cacheBytes_ = CalculateCpuBytesLocked();
    }
    std::size_t CpuNativeCountSnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return static_cast<std::size_t>(std::count_if(cpuCache_.begin(), cpuCache_.end(), [](const auto& item) {
            return item.second && !item.second->displayProxy && !item.second->sequenceProxy;
        }));
    }
    std::size_t CpuProxyCountSnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return cpuProxyCache_.size();
    }
    void SetActivePresentationPath(LogicalPathKey path) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        activePresentationPath_ = std::move(path);
    }
    void ClearActivePresentationPath() {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        activePresentationPath_.clear();
    }
    LogicalPathKey ActivePresentationPathSnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return activePresentationPath_;
    }
    void SetCurrentCachePath(LogicalPathKey path) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        currentCachePath_ = std::move(path);
    }
    void ClearCurrentCachePath() {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        currentCachePath_.clear();
    }
    LogicalPathKey CurrentCachePathSnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return currentCachePath_;
    }
    std::size_t CpuCacheBytesSnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return cacheBytes_;
    }
    std::size_t CpuCacheCountSnapshot() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return cpuCache_.size();
    }
    bool IsViewportPrefetchPaused() const noexcept {
        return viewportPrefetchPaused_.load(std::memory_order_acquire);
    }
    void SetViewportPrefetchPaused(bool paused) noexcept {
        viewportPrefetchPaused_.store(paused, std::memory_order_release);
    }
    std::uint64_t CurrentPrefetchEpoch() const noexcept {
        return prefetchEpoch_.load(std::memory_order_acquire);
    }
    [[nodiscard]] ThumbnailSyncLease AcquireThumbnailSyncLease() {
        return ThumbnailSyncLease(*this);
    }
    std::uint64_t AdvancePrefetchEpoch() noexcept {
        // Epoch retirement is serialized with StoreCpuImageIfPrefetchCurrent.
        // A worker can still unwind after this point, but it cannot commit an
        // old payload after the owner has retired the epoch.
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const std::uint64_t next =
            prefetchEpoch_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        rawViewportSaturations_.clear();
        return next;
    }
    void NotifyPrefetchWorkers() noexcept { prefetchCondition_.notify_all(); }
    bool TakePrefetchUiServiceRetryNeeded() noexcept {
        return prefetchUiServiceRetryNeeded_.exchange(false, std::memory_order_acq_rel);
    }
    void MarkPrefetchUiServiceRetryNeeded() noexcept {
        prefetchUiServiceRetryNeeded_.store(true, std::memory_order_release);
    }
    void ClearPrefetchUiServiceRetryNeeded() noexcept {
        prefetchUiServiceRetryNeeded_.store(false, std::memory_order_release);
    }
    bool PrefetchUiServiceRetryNeeded() const noexcept {
        return prefetchUiServiceRetryNeeded_.load(std::memory_order_acquire);
    }

    static bool PrefetchQualitySatisfies(
        std::uint32_t availableEdge, bool availableSequenceProxy,
        std::uint32_t requestedEdge, bool requestedSequenceProxy) noexcept {
        if (!requestedSequenceProxy && availableSequenceProxy) return false;
        if (requestedEdge == 0u) return !availableSequenceProxy && availableEdge == 0u;
        // An unknown proxy edge is not evidence that it can satisfy a larger
        // request. A full/native result (edge 0, non-proxy) remains terminal,
        // including for small sources whose native size is below the demand.
        if (availableEdge == 0u) return !availableSequenceProxy;
        return availableEdge >= requestedEdge;
    }

    bool IsPrefetchFailedForEpoch(const LogicalPathKey& path, std::uint64_t epoch) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchFailedEpoch_.find(path);
        return found != prefetchFailedEpoch_.end() && found->second == epoch;
    }
    bool PrefetchInFlightSatisfies(
        const LogicalPathKey& path, std::uint64_t epoch,
        std::uint32_t maximumEdge, bool sequenceProxy) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchInFlight_.find(path);
        return found != prefetchInFlight_.end() && !found->second.invalidated &&
            found->second.epoch == epoch && !found->second.firstFrameRequest &&
            PrefetchQualitySatisfies(found->second.maximumEdge, found->second.sequenceProxy,
                maximumEdge, sequenceProxy);
    }
    bool IsPrefetchPathInFlight(const LogicalPathKey& path, std::uint64_t epoch) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchInFlight_.find(path);
        return found != prefetchInFlight_.end() && !found->second.invalidated &&
            found->second.epoch == epoch;
    }
    bool IsPrefetchPathAnyEpochInFlight(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return prefetchInFlight_.find(path) != prefetchInFlight_.end();
    }
    bool IsViewportPrefetchPathInFlight(
        const LogicalPathKey& path, std::uint64_t epoch) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchInFlight_.find(path);
        return found != prefetchInFlight_.end() && !found->second.invalidated &&
            found->second.epoch == epoch && found->second.viewportReadyRequest;
    }
    bool IsViewportPrefetchPathAnyEpochInFlight(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchInFlight_.find(path);
        return found != prefetchInFlight_.end() && !found->second.invalidated &&
            found->second.viewportReadyRequest;
    }
    bool IsBrowsePrefetchPathInFlight(
        const LogicalPathKey& path, std::uint64_t epoch) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchInFlight_.find(path);
        return found != prefetchInFlight_.end() && !found->second.invalidated &&
            found->second.epoch == epoch &&
            (found->second.viewportReadyRequest || found->second.firstFrameRequest);
    }
    bool IsSequencePrefetchFailed(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return sequenceFailedPaths_.find(path) != sequenceFailedPaths_.end();
    }
    std::size_t SequencePrefetchFailedCount() const noexcept {
        return sequenceFailedCount_.load(std::memory_order_relaxed);
    }
    bool RetryWindowOpen(const LogicalPathKey& path, std::uint64_t nowTick) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchRetryAfterTick_.find(path);
        return found == prefetchRetryAfterTick_.end() || nowTick >= found->second;
    }
    void ResetVisiblePrefetchFailures() {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        prefetchFailedEpoch_.clear();
        prefetchFailureAttempts_.clear();
        prefetchRetryAfterTick_.clear();
        rawViewportSaturations_.clear();
    }
    void ClearPrefetchFailureForPath(const LogicalPathKey& path) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        prefetchFailedEpoch_.erase(path);
        prefetchFailureAttempts_.erase(path);
        prefetchRetryAfterTick_.erase(path);
        rawViewportSaturations_.erase(path);
        if (sequenceFailedPaths_.erase(path) > 0u) {
            sequenceFailedCount_.fetch_sub(1u, std::memory_order_relaxed);
        }
    }

    void ResetPrefetchForNewEpoch(UiAsyncTicket ticket) {
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            prefetchBatchTicket_ = std::move(ticket);
            prefetchQueue_.clear();
            // Preserve in-flight ownership until the cancelled worker unwinds.
            // A new-epoch request for the same path must not decode concurrently.
            prefetchFailedEpoch_.clear();
            prefetchFailureAttempts_.clear();
            prefetchRetryAfterTick_.clear();
            rawViewportSaturations_.clear();
            sequenceFailedPaths_.clear();
            sequenceFailedCount_.store(0u, std::memory_order_relaxed);
        }
        prefetchCondition_.notify_all();
    }

    void ClearCpuAndPrefetchBookkeepingForContextChange() {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        cpuCache_.clear();
        cpuProxyCache_.clear();
        cacheIdentity_.clear();
        cacheLastUse_.clear();
        rawPreviewAuthority_.clear();
        cacheBytes_ = 0u;
        activePresentationPath_.clear();
        currentCachePath_.clear();
        protectedCachePaths_.clear();
        neighbourCachePaths_.clear();
        prefetchQueue_.clear();
        // Preserve prefetchInFlight_ until worker cancellation unwinds.
        prefetchFailedEpoch_.clear();
        prefetchFailureAttempts_.clear();
        prefetchRetryAfterTick_.clear();
        rawViewportSaturations_.clear();
        sequenceFailedPaths_.clear();
        sequenceFailedCount_.store(0u, std::memory_order_relaxed);
    }

    std::shared_ptr<DecodedImage> PeekCpuImage(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = cpuCache_.find(path);
        return found == cpuCache_.end() ? nullptr : found->second;
    }
    // GPU-frame storage is UI/render-thread owned. The runtime owns the cache
    // bookkeeping and mutation policy; callers still own D2D AddRef/Release and
    // bitmap creation because those operations are platform/render-target specific.
    bool HasGpuFrame(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        const auto found = gpuFrames_.find(path);
        return found != gpuFrames_.end() && found->second.bitmap != nullptr;
    }
    bool HasNativeGpuFrame(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        const auto found = nativeGpuFrames_.find(path);
        return found != nativeGpuFrames_.end() && found->second.bitmap != nullptr;
    }
    bool HasGpuFrameEntry(const LogicalPathKey& path) const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return gpuFrames_.find(path) != gpuFrames_.end();
    }
    bool HasAnyGpuFrames() const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return !gpuFrames_.empty() || !nativeGpuFrames_.empty();
    }
    std::size_t GpuFrameCount() const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return gpuFrames_.size() + nativeGpuFrames_.size();
    }
    std::size_t NativeGpuFrameCount() const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return nativeGpuFrames_.size();
    }
    std::size_t GpuCacheBytesSnapshot() const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return gpuCacheBytes_;
    }
    std::size_t GpuProxyBytesSnapshot() const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return gpuProxyBytes_;
    }
    std::size_t NativeGpuBytesSnapshot() const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        return nativeGpuBytes_;
    }
    bool PeekGpuFrame(const LogicalPathKey& path, GpuFrameEntry& entry) const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        const auto found = gpuFrames_.find(path);
        if (found == gpuFrames_.end()) return false;
        entry = found->second;
        return true;
    }
    bool PeekNativeGpuFrame(const LogicalPathKey& path, GpuFrameEntry& entry) const {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        const auto found = nativeGpuFrames_.find(path);
        if (found == nativeGpuFrames_.end()) return false;
        entry = found->second;
        return true;
    }
    bool TouchGpuFrame(const LogicalPathKey& path, GpuFrameEntry& entry) {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        const auto found = gpuFrames_.find(path);
        if (found == gpuFrames_.end()) return false;
        found->second.lastUse = ++gpuUseCounter_;
        entry = found->second;
        return true;
    }
    bool TouchNativeGpuFrame(const LogicalPathKey& path, GpuFrameEntry& entry) {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        const auto found = nativeGpuFrames_.find(path);
        if (found == nativeGpuFrames_.end()) return false;
        found->second.lastUse = ++gpuUseCounter_;
        entry = found->second;
        return true;
    }

    template <typename ReleaseBitmap>
    GpuStoreResult StoreGpuFrame(
        const LogicalPathKey& path,
        GpuFrameEntry entry,
        ReleaseBitmap&& releaseBitmap) {
        if (path.empty()) { if (entry.bitmap) releaseBitmap(entry.bitmap); return {}; }
        std::lock_guard<std::mutex> lock(gpuMutex_);
        auto& target = entry.nativeDetail ? nativeGpuFrames_ : gpuFrames_;
        std::size_t& qualityBytes = entry.nativeDetail ? nativeGpuBytes_ : gpuProxyBytes_;
        GpuStoreResult result;
        const auto existing = target.find(path);
        if (existing != target.end()) {
            // A late lower-quality decode may finish after the requested
            // upgrade. Keep the better resident bitmap as the fallback and
            // release only the newly-created upload; replacing it would make
            // the next display tick regress and enqueue the same upgrade again.
            if (existing->second.sequence && entry.sequence &&
                existing->second.bitmap && entry.bitmap &&
                existing->second.identity.valid && entry.identity.valid &&
                SameFileIdentity(existing->second.identity, entry.identity) &&
                RasterQualityStrictlyDominates(existing->second, entry)) {
                result.previousReady = true;
                result.storedReady = true;
                releaseBitmap(entry.bitmap);
                entry.bitmap = nullptr;
                return result;
            }
            result.replaced = true;
            result.previousReady = existing->second.bitmap != nullptr;
            gpuCacheBytes_ = gpuCacheBytes_ > existing->second.bytes
                ? gpuCacheBytes_ - existing->second.bytes : 0u;
            qualityBytes = qualityBytes > existing->second.bytes
                ? qualityBytes - existing->second.bytes : 0u;
            if (existing->second.bitmap) releaseBitmap(existing->second.bitmap);
            target.erase(existing);
        }
        entry.lastUse = ++gpuUseCounter_;
        result.storedReady = entry.bitmap != nullptr;
        gpuCacheBytes_ += entry.bytes;
        qualityBytes += entry.bytes;
        target[path] = entry;
        return result;
    }

    template <typename ReleaseBitmap>
    GpuEvictionResult EraseGpuFrame(
        const LogicalPathKey& path,
        ReleaseBitmap&& releaseBitmap) {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        GpuEvictionResult result;
        auto eraseOne = [&](auto& frames, std::size_t& qualityBytes) {
            const auto found = frames.find(path);
            if (found == frames.end()) return;
            ++result.removedEntries;
            if (found->second.sequence && found->second.bitmap) {
                ++result.removedReadySequenceFrames;
            }
            gpuCacheBytes_ = gpuCacheBytes_ > found->second.bytes
                ? gpuCacheBytes_ - found->second.bytes : 0u;
            qualityBytes = qualityBytes > found->second.bytes
                ? qualityBytes - found->second.bytes : 0u;
            if (found->second.bitmap) releaseBitmap(found->second.bitmap);
            frames.erase(found);
        };
        eraseOne(gpuFrames_, gpuProxyBytes_);
        eraseOne(nativeGpuFrames_, nativeGpuBytes_);
        return result;
    }

    template <typename Predicate, typename ReleaseBitmap>
    GpuEvictionResult EraseGpuFramesIf(
        Predicate&& predicate,
        ReleaseBitmap&& releaseBitmap) {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        GpuEvictionResult result;
        auto eraseMatching = [&](auto& frames, std::size_t& qualityBytes) {
            for (auto iterator = frames.begin(); iterator != frames.end();) {
                if (!predicate(iterator->first, iterator->second)) {
                    ++iterator;
                    continue;
                }
                ++result.removedEntries;
                if (iterator->second.sequence && iterator->second.bitmap) {
                    ++result.removedReadySequenceFrames;
                }
                gpuCacheBytes_ = gpuCacheBytes_ > iterator->second.bytes
                    ? gpuCacheBytes_ - iterator->second.bytes : 0u;
                qualityBytes = qualityBytes > iterator->second.bytes
                    ? qualityBytes - iterator->second.bytes : 0u;
                if (iterator->second.bitmap) releaseBitmap(iterator->second.bitmap);
                iterator = frames.erase(iterator);
            }
        };
        eraseMatching(gpuFrames_, gpuProxyBytes_);
        eraseMatching(nativeGpuFrames_, nativeGpuBytes_);
        return result;
    }

    template <typename ReleaseBitmap>
    GpuEvictionResult ClearGpuFrames(ReleaseBitmap&& releaseBitmap) {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        GpuEvictionResult result;
        auto clearOne = [&](auto& frames) {
            result.removedEntries += frames.size();
            for (auto& item : frames) {
                if (item.second.sequence && item.second.bitmap) {
                    ++result.removedReadySequenceFrames;
                }
                if (item.second.bitmap) releaseBitmap(item.second.bitmap);
            }
            frames.clear();
        };
        clearOne(gpuFrames_);
        clearOne(nativeGpuFrames_);
        gpuCacheBytes_ = 0u;
        gpuProxyBytes_ = 0u;
        nativeGpuBytes_ = 0u;
        return result;
    }

    template <typename ProtectedPredicate, typename ReleaseBitmap>
    GpuEvictionResult TrimGpuFrames(
        std::size_t budget,
        std::size_t normalItemLimit,
        bool sequenceMode,
        const LogicalPathKey& currentPath,
        ProtectedPredicate&& isProtected,
        ReleaseBitmap&& releaseBitmap,
        std::vector<std::wstring>* diagEvicted = nullptr) {
        std::lock_guard<std::mutex> lock(gpuMutex_);
        GpuEvictionResult result;
        constexpr std::size_t kNativeRecentItemLimit = 3u;
        // Normal browsing keeps the settled viewport hot ring (current + N+/-1/N+/-2)
        // resident for native frames too when byte budget permits; otherwise
        // uploading N+/-2 would evict N+/-1 and re-arm the 1 ms warm timer.
        const std::size_t nativeItemLimit = sequenceMode
            ? kNativeRecentItemLimit
            : std::max<std::size_t>(kNativeRecentItemLimit, normalItemLimit);
        // Normal browsing reserves half of the GPU cache budget for bounded
        // Proxy frames. Native recent frames have a smaller soft budget and may
        // exceed it only when the protected current presentation itself is large.
        const std::size_t proxyFloor = sequenceMode ? 0u : budget / 2u;
        const std::size_t nativeSoftBudget = sequenceMode ? 0u : budget * 35u / 100u;
        auto eraseNative = [&](std::unordered_map<LogicalPathKey, GpuFrameEntry>::iterator candidate) {
            ++result.removedEntries;
            if (diagEvicted) diagEvicted->push_back(L"gpu_native:" + candidate->first.DisplayPath());
            gpuCacheBytes_ = gpuCacheBytes_ >= candidate->second.bytes
                ? gpuCacheBytes_ - candidate->second.bytes : 0u;
            nativeGpuBytes_ = nativeGpuBytes_ >= candidate->second.bytes
                ? nativeGpuBytes_ - candidate->second.bytes : 0u;
            if (candidate->second.bitmap) releaseBitmap(candidate->second.bitmap);
            nativeGpuFrames_.erase(candidate);
        };
        auto chooseNative = [&]() {
            auto candidate = nativeGpuFrames_.end();
            for (auto iterator = nativeGpuFrames_.begin(); iterator != nativeGpuFrames_.end(); ++iterator) {
                if (iterator->first == currentPath) continue;
                if (candidate == nativeGpuFrames_.end() ||
                    iterator->second.lastUse < candidate->second.lastUse) candidate = iterator;
            }
            return candidate;
        };
        while (nativeGpuFrames_.size() > nativeItemLimit ||
               (!sequenceMode && nativeGpuBytes_ > nativeSoftBudget)) {
            auto candidate = chooseNative();
            if (candidate == nativeGpuFrames_.end()) break;
            eraseNative(candidate);
        }
        // If combined usage still exceeds budget, reclaim every non-current
        // Native before Proxy. The current Native may temporarily exceed its soft
        // budget, but that never authorizes eviction below the Proxy floor.
        while (gpuCacheBytes_ > budget) {
            auto candidate = chooseNative();
            if (candidate == nativeGpuFrames_.end()) break;
            eraseNative(candidate);
        }

        auto normalCount = [&]() {
            return static_cast<std::size_t>(std::count_if(
                gpuFrames_.begin(), gpuFrames_.end(),
                [](const auto& item) { return !item.second.sequence; }));
        };
        while (((sequenceMode && gpuCacheBytes_ > budget) ||
                (!sequenceMode && gpuCacheBytes_ > budget && gpuProxyBytes_ > proxyFloor) ||
                (!sequenceMode && normalCount() > normalItemLimit)) &&
               gpuFrames_.size() > 1u) {
            const bool itemPressure = !sequenceMode && normalCount() > normalItemLimit;
            auto choose = [&](bool allowProtected) {
                auto candidate = gpuFrames_.end();
                for (auto iterator = gpuFrames_.begin(); iterator != gpuFrames_.end(); ++iterator) {
                    if (iterator->first == currentPath) continue;
                    if (!sequenceMode && iterator->second.sequence) continue;
                    if (!allowProtected && isProtected(iterator->first)) continue;
                    // A candidate that would consume the reserved Proxy floor
                    // is not deletable for byte pressure. Filter it while
                    // scanning so a later, smaller candidate can be reclaimed.
                    if (!sequenceMode && !itemPressure && gpuCacheBytes_ > budget &&
                        (iterator->second.bytes > gpuProxyBytes_ ||
                         gpuProxyBytes_ - iterator->second.bytes < proxyFloor)) {
                        continue;
                    }
                    if (candidate == gpuFrames_.end() ||
                        iterator->second.lastUse < candidate->second.lastUse) {
                        candidate = iterator;
                    }
                }
                return candidate;
            };
            auto candidate = choose(false);
            if (candidate == gpuFrames_.end()) candidate = choose(true);
            if (candidate == gpuFrames_.end()) break;
            ++result.removedEntries;
            if (diagEvicted) diagEvicted->push_back(L"gpu_proxy:" + candidate->first.DisplayPath());
            if (candidate->second.sequence && candidate->second.bitmap) {
                ++result.removedReadySequenceFrames;
            }
            gpuCacheBytes_ = gpuCacheBytes_ >= candidate->second.bytes
                ? gpuCacheBytes_ - candidate->second.bytes : 0u;
            gpuProxyBytes_ = gpuProxyBytes_ >= candidate->second.bytes
                ? gpuProxyBytes_ - candidate->second.bytes : 0u;
            if (candidate->second.bitmap) releaseBitmap(candidate->second.bitmap);
            gpuFrames_.erase(candidate);
        }
        return result;
    }

    void SetPrefetchProtection(
        const LogicalPathKey& currentPath,
        const std::vector<LogicalPathKey>& protectedPaths) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        currentCachePath_ = currentPath;
        protectedCachePaths_.clear();
        neighbourCachePaths_.clear();
        for (const auto& path : protectedPaths) {
            if (path.empty()) continue;
            protectedCachePaths_.insert(path);
        }
    }

    void SetPrefetchProtection(
        const LogicalPathKey& currentPath,
        const std::vector<LogicalPathKey>& neighbourPaths,
        const std::vector<LogicalPathKey>& additionalProtectedPaths) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        currentCachePath_ = currentPath;
        neighbourCachePaths_.clear();
        for (const auto& path : neighbourPaths) {
            if (path.empty()) continue;
            neighbourCachePaths_.insert(path);
        }
        protectedCachePaths_.clear();
        for (const auto& path : additionalProtectedPaths) {
            if (path.empty()) continue;
            protectedCachePaths_.insert(path);
        }
    }

    bool QueuePrefetchCandidate(
        PrefetchRequest request,
        bool cachedSatisfies,
        std::uint64_t nowTick,
        std::size_t maximumPending,
        bool removeAnyEpoch = false,
        const FileIdentityRecord* rawViewportIdentity = nullptr,
        std::wstring* diagOutcome = nullptr) {
        auto setDiag = [&](const wchar_t* reason) {
            if (diagOutcome) *diagOutcome = reason;
        };
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (request.key.empty() || stopPrefetch_ || request.epoch != prefetchEpoch_.load(std::memory_order_acquire) || cachedSatisfies) {
            setDiag(cachedSatisfies ? L"cached_satisfies" : L"empty_or_stop_or_epoch");
            return false;
        }
        const bool rawViewportRequest = rawViewportIdentity &&
            rawViewportIdentity->valid && !request.sequenceProxy &&
            !request.parallelThumbnail && !request.firstFrameRequest &&
            request.fitViewportWidth != 0u && request.fitViewportHeight != 0u;
        if (rawViewportRequest && RawViewportSaturatedLocked(
                request.key, *rawViewportIdentity, request.epoch,
                request.maximumEdge, request.viewportSourceKey)) {
            setDiag(L"raw_saturated");
            return false;
        }
        if (request.sequenceProxy && sequenceFailedPaths_.find(request.key) != sequenceFailedPaths_.end()) {
            setDiag(L"seq_failed");
            return false;
        }
        const auto failed = prefetchFailedEpoch_.find(request.key);
        if (!request.sequenceProxy && failed != prefetchFailedEpoch_.end() && failed->second == request.epoch) {
            setDiag(L"failed_epoch");
            return false;
        }
        const auto retry = prefetchRetryAfterTick_.find(request.key);
        if (retry != prefetchRetryAfterTick_.end() && nowTick < retry->second) {
            setDiag(L"retry_after");
            return false;
        }
        const auto inFlight = prefetchInFlight_.find(request.key);
        if (inFlight != prefetchInFlight_.end() && !inFlight->second.invalidated &&
            inFlight->second.epoch == request.epoch &&
            (!inFlight->second.firstFrameRequest || request.firstFrameRequest) &&
            PrefetchQualitySatisfies(inFlight->second.maximumEdge, inFlight->second.sequenceProxy,
                request.maximumEdge, request.sequenceProxy)) {
            setDiag(L"already_inflight");
            return false;
        }
        const std::uint64_t currentPathRevision = PathInvalidationRevisionLocked(request.key);
        const std::uint64_t currentViewportSourceRevision = request.viewportSourceKey.empty()
            ? 0u : PathInvalidationRevisionLocked(request.viewportSourceKey);
        const auto queuedSatisfies = std::find_if(prefetchQueue_.begin(), prefetchQueue_.end(),
            [&](const PrefetchRequest& queued) {
                return queued.key == request.key && queued.epoch == request.epoch &&
                    queued.pathInvalidationRevision == currentPathRevision &&
                    queued.viewportSourcePathInvalidationRevision == currentViewportSourceRevision &&
                    // A queued Fit has not started and must yield to a newly
                    // urgent first frame. A queued first frame stays first;
                    // its ready continuation retries the deferred Fit demand.
                    ((queued.firstFrameRequest && !request.firstFrameRequest) ||
                     (queued.firstFrameRequest == request.firstFrameRequest &&
                      PrefetchQualitySatisfies(queued.maximumEdge, queued.sequenceProxy,
                          request.maximumEdge, request.sequenceProxy)));
            });
        if (queuedSatisfies != prefetchQueue_.end()) {
            setDiag(L"already_queued_satisfies");
            return false;
        }
        const std::size_t beforeSize = prefetchQueue_.size();
        prefetchQueue_.erase(std::remove_if(prefetchQueue_.begin(), prefetchQueue_.end(),
            [&](const PrefetchRequest& queued) {
                return queued.key == request.key &&
                    (removeAnyEpoch || queued.epoch == request.epoch);
            }), prefetchQueue_.end());
        const bool replacedQueued = prefetchQueue_.size() < beforeSize;
        if (request.queuedTick == 0u) request.queuedTick = nowTick;
        request.pathInvalidationRevision = currentPathRevision;
        request.viewportSourcePathInvalidationRevision = currentViewportSourceRevision;
        prefetchQueue_.push_front(std::move(request));
        std::size_t tailEvicted = 0u;
        while (prefetchQueue_.size() > maximumPending) {
            prefetchQueue_.pop_back();
            ++tailEvicted;
        }
        if (diagOutcome) {
            *diagOutcome = std::wstring(L"ok_qsize=") + std::to_wstring(prefetchQueue_.size());
            if (replacedQueued) *diagOutcome += L",replaced";
            if (tailEvicted > 0u) *diagOutcome += L",tail_evicted=" + std::to_wstring(tailEvicted);
        }
        prefetchCondition_.notify_all();
        return true;
    }
    void ClearQueuedPrefetch() {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        prefetchQueue_.clear();
    }

    std::size_t PruneQueuedViewportPrefetch(
        std::uint64_t epoch,
        const std::vector<LogicalPathKey>& keepPaths) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        std::unordered_set<LogicalPathKey> keep;
        keep.reserve(keepPaths.size());
        for (const auto& path : keepPaths) {
            if (!path.empty()) keep.insert(path);
        }
        const std::size_t before = prefetchQueue_.size();
        prefetchQueue_.erase(
            std::remove_if(
                prefetchQueue_.begin(), prefetchQueue_.end(),
                [&](const PrefetchRequest& request) {
                    const bool viewportReadyRequest =
                        !request.sequenceProxy && !request.parallelThumbnail &&
                        request.fitViewportWidth != 0u && request.fitViewportHeight != 0u;
                    return request.epoch == epoch && viewportReadyRequest &&
                        keep.find(request.key) == keep.end();
                }),
            prefetchQueue_.end());
        const std::size_t removed = before - prefetchQueue_.size();
        if (removed != 0u) prefetchCondition_.notify_all();
        return removed;
    }

    std::size_t PendingPrefetchCount() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return prefetchQueue_.size();
    }
    std::size_t InFlightPrefetchCount() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return prefetchInFlight_.size();
    }
    std::size_t PendingThumbnailPrefetchCount() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return static_cast<std::size_t>(std::count_if(
            prefetchQueue_.begin(), prefetchQueue_.end(),
            [](const PrefetchRequest& request) { return request.parallelThumbnail; }));
    }
    std::size_t InFlightThumbnailPrefetchCount() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return static_cast<std::size_t>(std::count_if(
            prefetchInFlight_.begin(), prefetchInFlight_.end(),
            [](const auto& item) { return item.second.parallelThumbnail; }));
    }

    void DiagPrefetchSnapshot(
        std::wstring& inFlightSummary,
        std::wstring& queuedSummary,
        std::size_t& queuedCount,
        std::size_t& inFlightCount) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        queuedCount = prefetchQueue_.size();
        inFlightCount = prefetchInFlight_.size();
        inFlightSummary.clear();
        for (const auto& item : prefetchInFlight_) {
            if (!inFlightSummary.empty()) inFlightSummary += L"|";
            inFlightSummary += item.first.DisplayPath() + L"@e" + std::to_wstring(item.second.epoch) +
                (item.second.firstFrameRequest ? L"(ff)" : L"");
        }
        queuedSummary.clear();
        std::size_t limit = 0u;
        for (const auto& item : prefetchQueue_) {
            if (limit++ >= 6u) break;
            if (!queuedSummary.empty()) queuedSummary += L"|";
            queuedSummary += item.path + L"@e" + std::to_wstring(item.epoch) +
                (item.firstFrameRequest ? L"(ff)" : L"");
        }
    }
    bool DiagIsPathQueued(const LogicalPathKey& path, std::uint64_t epoch) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return std::any_of(prefetchQueue_.begin(), prefetchQueue_.end(), [&](const PrefetchRequest& item) {
            return item.key == path && item.epoch == epoch;
        });
    }
    void DiagCpuCacheProbe(
        const LogicalPathKey& path,
        const FileIdentityRecord& currentIdentity,
        std::wstring& summary) const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto idIt = cacheIdentity_.find(path);
        const auto proxyIt = cpuProxyCache_.find(path);
        const auto cpuIt = cpuCache_.find(path);
        const bool hasId = idIt != cacheIdentity_.end();
        const bool idMatch = hasId && currentIdentity.valid && SameFileIdentity(currentIdentity, idIt->second);
        auto imgDesc = [](const std::shared_ptr<DecodedImage>& img) -> std::wstring {
            if (!img) return L"none";
            return std::to_wstring(img->width) + L"x" + std::to_wstring(img->height) +
                L"/src=" + std::to_wstring(img->sourceWidth) + L"x" + std::to_wstring(img->sourceHeight) +
                L"/p=" + std::to_wstring(img->displayProxy ? 1 : 0) +
                L"/ff=" + std::to_wstring(img->firstFrameOnly ? 1 : 0) +
                L"/raw=" + std::to_wstring(img->fromRawPreview ? 1 : 0) +
                L"/psd=" + std::to_wstring(img->fromPsdPreview ? 1 : 0);
        };
        summary = L"hasId=" + std::to_wstring(hasId ? 1 : 0) +
            L",idMatch=" + std::to_wstring(idMatch ? 1 : 0) +
            L",proxy=" + (proxyIt != cpuProxyCache_.end() ? imgDesc(proxyIt->second) : std::wstring(L"none")) +
            L",cpu=" + (cpuIt != cpuCache_.end() ? imgDesc(cpuIt->second) : std::wstring(L"none"));
    }

    template <typename ForegroundBlocksItem, typename LaneMatches>
    bool WaitTakePrefetch(
        PrefetchRequest& request,
        ForegroundBlocksItem&& foregroundBlocksItem,
        LaneMatches&& laneMatches,
        bool* diagSawForegroundBlock = nullptr) {
        std::unique_lock<std::mutex> lock(cacheMutex_);
        prefetchCondition_.wait(lock, [&]() {
            if (stopPrefetch_) return true;
            const bool ready = std::any_of(prefetchQueue_.begin(), prefetchQueue_.end(), [&](const PrefetchRequest& item) {
                return !foregroundBlocksItem(item) && laneMatches(item) &&
                    prefetchInFlight_.find(item.key) == prefetchInFlight_.end();
            });
            if (!ready && diagSawForegroundBlock) {
                if (std::any_of(prefetchQueue_.begin(), prefetchQueue_.end(), [&](const PrefetchRequest& item) {
                        return foregroundBlocksItem(item) && laneMatches(item) &&
                            prefetchInFlight_.find(item.key) == prefetchInFlight_.end();
                    })) {
                    *diagSawForegroundBlock = true;
                }
            }
            return ready;
        });
        if (stopPrefetch_) return false;
        auto iterator = std::find_if(prefetchQueue_.begin(), prefetchQueue_.end(), [&](const PrefetchRequest& item) {
            return !foregroundBlocksItem(item) && laneMatches(item) &&
                prefetchInFlight_.find(item.key) == prefetchInFlight_.end();
        });
        if (iterator == prefetchQueue_.end()) return false;
        request = std::move(*iterator);
        prefetchQueue_.erase(iterator);
        return true;
    }

    bool TryBeginPrefetch(
        const PrefetchRequest& request,
        const FileIdentityRecord* rawViewportIdentity = nullptr) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (request.key.empty() || stopPrefetch_ || request.epoch != prefetchEpoch_.load(std::memory_order_acquire) ||
            request.pathInvalidationRevision != PathInvalidationRevisionLocked(request.key) ||
            (!request.viewportSourceKey.empty() &&
             request.viewportSourcePathInvalidationRevision != PathInvalidationRevisionLocked(request.viewportSourceKey)) ||
            prefetchInFlight_.find(request.key) != prefetchInFlight_.end()) return false;
        const bool rawViewportRequest = rawViewportIdentity &&
            rawViewportIdentity->valid && !request.sequenceProxy &&
            !request.parallelThumbnail && !request.firstFrameRequest &&
            request.fitViewportWidth != 0u && request.fitViewportHeight != 0u;
        if (rawViewportRequest && RawViewportSaturatedLocked(
                request.key, *rawViewportIdentity, request.epoch,
                request.maximumEdge, request.viewportSourceKey)) {
            return false;
        }
        prefetchInFlight_[request.key] = PrefetchInFlightState{
            request.epoch,
            request.maximumEdge,
            request.sequenceProxy,
            request.parallelThumbnail,
            request.fitViewportWidth != 0u && request.fitViewportHeight != 0u &&
                !request.sequenceProxy && !request.firstFrameRequest,
            request.firstFrameRequest && !request.sequenceProxy && !request.parallelThumbnail,
            request.viewportSourceKey,
            request.pathInvalidationRevision,
            request.viewportSourcePathInvalidationRevision,
            false};
        return true;
    }
    void CompletePrefetchInFlight(const LogicalPathKey& path, std::uint64_t epoch) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = prefetchInFlight_.find(path);
        if (found != prefetchInFlight_.end() && found->second.epoch == epoch) {
            prefetchInFlight_.erase(found);
            prefetchCondition_.notify_all();
        }
    }

    bool RecordPrefetchFailure(
        const LogicalPathKey& path,
        std::uint64_t epoch,
        bool sequenceProxy,
        bool thumbnailRequest,
        std::uint64_t nowTick) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (stopPrefetch_ || epoch != prefetchEpoch_.load(std::memory_order_acquire)) return false;
        bool terminalFailure = true;
        if (thumbnailRequest) {
            auto& attempts = prefetchFailureAttempts_[path];
            if (attempts.first != epoch) attempts = {epoch, 0u};
            ++attempts.second;
            terminalFailure = attempts.second >= 6u;
            if (!terminalFailure) {
                static constexpr std::uint64_t delays[] = {120u, 280u, 600u, 1200u, 2200u};
                const std::size_t index = std::min<std::size_t>(attempts.second - 1u, 4u);
                prefetchRetryAfterTick_[path] = nowTick + delays[index];
            }
        }
        if (terminalFailure) {
            prefetchFailedEpoch_[path] = epoch;
            prefetchRetryAfterTick_.erase(path);
        }
        if (sequenceProxy && terminalFailure && sequenceFailedPaths_.insert(path).second) {
            sequenceFailedCount_.fetch_add(1u, std::memory_order_relaxed);
        }
        return true;
    }
    void RecordPrefetchSuccess(const LogicalPathKey& path, bool sequenceProxy) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        prefetchFailedEpoch_.erase(path);
        prefetchFailureAttempts_.erase(path);
        prefetchRetryAfterTick_.erase(path);
        if (sequenceProxy && sequenceFailedPaths_.erase(path) > 0u) {
            sequenceFailedCount_.fetch_sub(1u, std::memory_order_relaxed);
        }
    }

    bool TryMarkPrefetchNotificationPending(bool failure) noexcept {
        return failure
            ? !prefetchFailureNotificationPending_.exchange(true)
            : !prefetchNotificationPending_.exchange(true);
    }
    void ClearPrefetchNotificationPending(bool failure) noexcept {
        if (failure) prefetchFailureNotificationPending_.store(false);
        else prefetchNotificationPending_.store(false);
    }

    template <typename BeginTicket>
    UiAsyncTicket EnsurePrefetchBatchTicket(std::wstring identity, BeginTicket&& beginTicket) {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        if (prefetchBatchTicket_.generation == 0u || prefetchBatchTicket_.sourceIdentity != identity ||
            prefetchBatchTicket_.cancellation.IsCancelled()) {
            prefetchBatchTicket_ = beginTicket(std::move(identity));
        }
        return prefetchBatchTicket_;
    }

    void PreparePrefetchWorkers(std::size_t count) {
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            stopPrefetch_ = false;
        }
        if (prefetchThreads_.size() < count) prefetchThreads_.resize(count);
    }
    void RequestPrefetchWorkersStop() {
        {
            std::lock_guard<std::mutex> lock(cacheMutex_);
            stopPrefetch_ = true;
            prefetchQueue_.clear();
        }
        prefetchCondition_.notify_all();
    }
    bool IsPrefetchStopping() const {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        return stopPrefetch_;
    }
    std::vector<std::thread>& PrefetchWorkerThreads() noexcept { return prefetchThreads_; }
    const std::vector<std::thread>& PrefetchWorkerThreads() const noexcept { return prefetchThreads_; }
    void ResetPrefetchAfterStop() {
        prefetchNotificationPending_.store(false);
        prefetchFailureNotificationPending_.store(false);
        ClearPrefetchUiServiceRetryNeeded();
        std::lock_guard<std::mutex> lock(cacheMutex_);
        prefetchInFlight_.clear();
        prefetchFailedEpoch_.clear();
        prefetchFailureAttempts_.clear();
        prefetchRetryAfterTick_.clear();
        sequenceFailedPaths_.clear();
        sequenceFailedCount_.store(0u, std::memory_order_relaxed);
    }

    std::atomic<std::size_t>& MaximumCacheBytes() noexcept { return maximumCacheBytes_; }
    const std::atomic<std::size_t>& MaximumCacheBytes() const noexcept { return maximumCacheBytes_; }
    void SetCpuAdmissionBytes(std::size_t bytes) noexcept {
        cpuAdmissionBytes_.store(bytes, std::memory_order_release);
    }
    std::size_t CpuAdmissionBytesSnapshot() const noexcept {
        return cpuAdmissionBytes_.load(std::memory_order_acquire);
    }
    // Owner-local identity query used when another cache owner retains the
    // same shared DecodedImage.  This deliberately has no process-wide
    // registry; callers account their own domain and subtract only payloads
    // proven resident in this ImageCacheRuntime owner.
    bool OwnsCpuPayload(const DecodedImage* payload) const noexcept {
        if (!payload) return false;
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto owns = [payload](const auto& item) {
            return item.second && item.second.get() == payload;
        };
        return std::any_of(cpuCache_.begin(), cpuCache_.end(), owns) ||
            std::any_of(cpuProxyCache_.begin(), cpuProxyCache_.end(), owns);
    }
    std::atomic<bool>& SequenceBudgetMode() noexcept { return sequenceBudgetMode_; }
    const std::atomic<bool>& SequenceBudgetMode() const noexcept { return sequenceBudgetMode_; }


private:
    // The caller must hold cacheMutex_; queue admission and worker start both
    // recheck this predicate under the same authority as marker publication.
    bool RawViewportSaturatedLocked(
        const LogicalPathKey& path, const FileIdentityRecord& identity,
        std::uint64_t epoch, std::uint32_t requestedEdge,
        const LogicalPathKey& viewportSourceKey) const {
        if (path.empty() || !identity.valid || requestedEdge == 0u ||
            epoch != prefetchEpoch_.load(std::memory_order_acquire)) {
            return false;
        }
        const auto found = rawViewportSaturations_.find(path);
        return found != rawViewportSaturations_.end() &&
            found->second.epoch == epoch &&
            found->second.requestedEdge >= requestedEdge &&
            found->second.viewportSourceKey == viewportSourceKey &&
            SameFileIdentity(found->second.identity, identity);
    }

    // The caller must hold ThumbnailSyncLease. The synchronized presentation
    // projections remain owned here; the lease only permits the thumbnail
    // owner to consult them atomically with its own map operation.
    bool IsPresentationProtectedLocked(const LogicalPathKey& path) const noexcept {
        return !path.empty() && (path == currentCachePath_ || path == activePresentationPath_);
    }

    std::uint64_t PathInvalidationRevisionLocked(const LogicalPathKey& path) const noexcept {
        if (path.empty()) return 0u;
        const auto found = pathInvalidationRevisions_.find(path);
        return found == pathInvalidationRevisions_.end() ? 0u : found->second;
    }

    std::size_t CalculateCpuBytesLocked() const {
        std::unordered_set<const DecodedImage*> seen;
        std::size_t total = 0u;
        const auto add = [&](const std::shared_ptr<DecodedImage>& image) {
            if (image && seen.insert(image.get()).second) total += ImageByteSize(image);
        };
        for (const auto& item : cpuCache_) add(item.second);
        for (const auto& item : cpuProxyCache_) add(item.second);
        return total;
    }

    void EraseCpuPathLocked(const LogicalPathKey& path) {
        cpuProxyCache_.erase(path);
        cacheIdentity_.erase(path);
        cacheLastUse_.erase(path);
        rawPreviewAuthority_.erase(path);
        cpuCache_.erase(path);
        cacheBytes_ = CalculateCpuBytesLocked();
    }

    std::unordered_map<LogicalPathKey, std::shared_ptr<DecodedImage>> cpuCache_;
    std::unordered_map<LogicalPathKey, std::shared_ptr<DecodedImage>> cpuProxyCache_;
    std::unordered_map<LogicalPathKey, FileIdentityRecord> cacheIdentity_;
    std::unordered_map<LogicalPathKey, std::uint64_t> cacheLastUse_;
    std::unordered_map<LogicalPathKey, RawPreviewAuthoritySlot> rawPreviewAuthority_;
    std::uint64_t cacheUseCounter_ = 0u;
    std::size_t cacheBytes_ = 0u;

    std::unordered_map<LogicalPathKey, PrefetchInFlightState> prefetchInFlight_;
    std::unordered_map<LogicalPathKey, std::uint64_t> pathInvalidationRevisions_;
    std::unordered_map<LogicalPathKey, std::uint64_t> prefetchFailedEpoch_;
    std::unordered_map<LogicalPathKey, std::pair<std::uint64_t, unsigned>> prefetchFailureAttempts_;
    std::unordered_map<LogicalPathKey, std::uint64_t> prefetchRetryAfterTick_;
    std::unordered_map<LogicalPathKey, RawViewportSaturation> rawViewportSaturations_;
    std::unordered_set<LogicalPathKey> sequenceFailedPaths_;
    std::atomic<std::size_t> sequenceFailedCount_{0u};
    LogicalPathKey activePresentationPath_;
    std::unordered_set<LogicalPathKey> neighbourCachePaths_;
    std::unordered_set<LogicalPathKey> protectedCachePaths_;
    std::deque<PrefetchRequest> prefetchQueue_;
    std::atomic<std::uint64_t> prefetchEpoch_{1u};
    UiAsyncTicket prefetchBatchTicket_;
    std::atomic<bool> prefetchNotificationPending_{false};
    std::atomic<bool> prefetchFailureNotificationPending_{false};
    std::atomic<bool> prefetchUiServiceRetryNeeded_{false};
    LogicalPathKey currentCachePath_;
    mutable std::mutex cacheMutex_;
    std::condition_variable prefetchCondition_;
    std::vector<std::thread> prefetchThreads_;
    bool stopPrefetch_ = false;
    std::atomic<bool> viewportPrefetchPaused_{false};

    mutable std::mutex gpuMutex_;
    std::unordered_map<LogicalPathKey, GpuFrameEntry> gpuFrames_;
    std::unordered_map<LogicalPathKey, GpuFrameEntry> nativeGpuFrames_;
    std::size_t gpuCacheBytes_ = 0u;
    std::size_t gpuProxyBytes_ = 0u;
    std::size_t nativeGpuBytes_ = 0u;
    std::uint64_t gpuUseCounter_ = 0u;
    std::atomic<std::size_t> maximumCacheBytes_{runtime::kMaximumCacheMegabytes * 1024u * 1024u};
    // Zero means that no ViewerApp owner has supplied an effective CPU quota;
    // StoreCpuImage then falls back to maximumCacheBytes_ for standalone use.
    std::atomic<std::size_t> cpuAdmissionBytes_{0u};
    std::atomic<bool> sequenceBudgetMode_{false};
};

inline ImageCacheRuntime::ThumbnailSyncLease::ThumbnailSyncLease(
    ImageCacheRuntime& owner)
    : owner_(&owner), lock_(owner.cacheMutex_) {}

inline bool ImageCacheRuntime::ThumbnailSyncLease::IsPresentationProtected(
    const LogicalPathKey& path) const noexcept {
    return owner_->IsPresentationProtectedLocked(path);
}

inline bool ImageCacheRuntime::ThumbnailSyncLease::IsPrefetchEpochCurrent(
    std::uint64_t epoch) const noexcept {
    return !owner_->stopPrefetch_ &&
        owner_->prefetchEpoch_.load(std::memory_order_acquire) == epoch;
}

inline bool ImageCacheRuntime::ThumbnailSyncLease::IsPathRevisionCurrent(
    const LogicalPathKey& path,
    std::uint64_t expectedRevision) const noexcept {
    return owner_->PathInvalidationRevisionLocked(path) == expectedRevision;
}

}  // namespace fasticc
