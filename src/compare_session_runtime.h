#pragma once
#include "compare_async_runtime.h"
#include "compare_family.h"
#include "file_identity.h"
#include "image_load_source.h"
#include "image_types.h"
#include "preview_proxy.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <cwctype>
#include <utility>
#include <vector>
struct ID2D1Bitmap;
namespace fasticc {
enum class CompareRole : std::uint8_t { Compare1=0, Compare2=1, Compare3=2, Original=3 };
enum class CompareLayout { SingleFlip, TwoVertical, TwoHorizontal, ThreeColumns, FourGrid };
enum class CompareLoadReason : std::uint8_t { Drop, Paste, Thumbnail, ManualOpen, Navigation, Exclusion, FormatSwitch, CmykProof };
enum class CompareQualityIntent : std::uint8_t { ProxyAcceptable, NativePreferred, NativeRequired };
enum class CompareUpgradeState : std::uint8_t { Idle, Queued, Decoding, Ready, Failed };
struct CompareLoadRequest {
    std::uint64_t generation = 0u;
    std::size_t roleIndex = 0u;
    ImageLoadSource source;
    std::wstring monitorProfilePath;
    std::uint32_t maximumEdge = kMaximumInteractivePreviewEdge;
    bool dropFeedback = false;
    std::uint8_t loadReason = 0u;
    UiAsyncTicket ticket;
    std::uint32_t fitWidth = 0u;
    std::uint32_t fitHeight = 0u;
};
struct ComparePendingWheelEvent {
    std::int32_t wheelDelta = 0;
    float paneU = 0.5f;
    float paneV = 0.5f;
    bool targetHadImage = false;
};
struct CompareUpgradeThreadEntry { std::size_t roleIndex=0u; std::thread worker; };
struct CompareLoadStart { std::uint64_t generation=0u; UiAsyncTicket ticket; };
struct CompareUpgradeStart { std::uint64_t generation=0u; UiAsyncTicket ticket; };
struct ComparePendingLoad {
    ImageLoadSource source;
    CompareLoadReason reason=CompareLoadReason::ManualOpen;
};
struct ComparePaneSnapshot {
    std::shared_ptr<DecodedImage> image;
    std::wstring path;
    std::wstring displayName;
    ImageLoadSourceKind sourceKind=ImageLoadSourceKind::File;
    std::shared_ptr<const std::vector<BYTE>> clipboardBytes;
    std::uint64_t fileBytes=0u;
    bool fileBytesKnown=false;
    FileIdentityRecord identity{};
};
struct CompareFamilyNavigationPlan {
    bool active=false;
    std::wstring originalPath;
    std::size_t targetFileIndex=std::numeric_limits<std::size_t>::max();
    CompareLoadReason reason=CompareLoadReason::Navigation;
    std::array<std::optional<ImageLoadSource>,3> followers{};
    std::array<bool,3> completed{};
    std::wstring previousOriginal;
    bool needsCandidateScan=false;
    std::vector<std::wstring> candidatePaths;
    std::optional<CompareRole> inFlightFollower;
};
struct CompareDirectRecallSnapshot {
    bool valid=false;
    std::shared_ptr<DecodedImage> ownerImage;
    std::wstring ownerPath;
    FileIdentityRecord ownerIdentity{};
    std::array<std::wstring,3> paths{};
    std::array<FileIdentityRecord,3> identities{};
    CompareLayout layout=CompareLayout::TwoVertical;
    std::array<CompareRole,3> roleMru{CompareRole::Compare1,CompareRole::Compare2,CompareRole::Compare3};
};
struct CompareSessionCacheLookup {
    std::shared_ptr<DecodedImage> image;
    FileIdentityRecord identity{};
    bool native = false;
};
struct CompareSessionCacheEntry {
    std::shared_ptr<DecodedImage> proxy;
    std::shared_ptr<DecodedImage> native;
    FileIdentityRecord identity{};
    std::uint64_t lastUse = 0u;
};
class CompareSessionRuntime {
public:
    static constexpr std::size_t kPaneCount=4u;
    static constexpr std::size_t kCandidatePoolLimit=64u;

    // Compare keeps at most four visible panes, but may retain lightweight file-path
    // candidates for session-only replacement. Hidden candidates are never decoded
    // until promoted into a visible role.
    void ConfigureCandidatePool(const std::vector<std::wstring>& paths) {
        candidatePool_.clear();
        excludedCandidateKeys_.clear();
        for (const auto& path : paths) AppendCandidate(path);
    }
    bool AppendCandidate(const std::wstring& path) {
        if (path.empty()) return false;
        const std::wstring key = CandidateKey(path);
        if (key.empty()) return false;
        // Duplicate paths are already satisfied even when the pool is full.
        // Check identity before the capacity gate so restoring a visible pane
        // cannot incorrectly report the 64-item limit for an existing entry.
        for (const auto& existing : candidatePool_) {
            if (CandidateKey(existing) == key) return true;
        }
        if (candidatePool_.size() >= kCandidatePoolLimit) return false;
        candidatePool_.push_back(path);
        return true;
    }
    bool ExcludeCandidate(const std::wstring& path) {
        const std::wstring key = CandidateKey(path);
        if (key.empty()) return false;
        excludedCandidateKeys_.insert(key);
        return true;
    }
    bool CandidateExcluded(const std::wstring& path) const {
        const std::wstring key = CandidateKey(path);
        return !key.empty() && excludedCandidateKeys_.find(key) != excludedCandidateKeys_.end();
    }
    std::optional<std::wstring> NextEligibleCandidate(const std::vector<std::wstring>& visiblePaths) const {
        std::unordered_set<std::wstring> visibleKeys;
        for (const auto& path : visiblePaths) {
            const auto key = CandidateKey(path);
            if (!key.empty()) visibleKeys.insert(key);
        }
        for (const auto& candidate : candidatePool_) {
            const auto key = CandidateKey(candidate);
            if (key.empty() || excludedCandidateKeys_.count(key) != 0u || visibleKeys.count(key) != 0u) continue;
            return candidate;
        }
        return std::nullopt;
    }
    const std::vector<std::wstring>& CandidatePool() const noexcept { return candidatePool_; }
    void ClearCandidatePool() noexcept { candidatePool_.clear(); excludedCandidateKeys_.clear(); singleFlipIndex_ = 0u; }
    std::size_t SingleFlipIndex() const noexcept { return singleFlipIndex_; }
    void SetSingleFlipIndex(std::size_t index) noexcept { singleFlipIndex_ = index; }
    bool RemoveCandidate(const std::wstring& path) {
        const std::wstring key = CandidateKey(path);
        if (key.empty()) return false;
        excludedCandidateKeys_.erase(key);
        const auto oldSize = candidatePool_.size();
        candidatePool_.erase(
            std::remove_if(candidatePool_.begin(), candidatePool_.end(), [&](const std::wstring& item) {
                return CandidateKey(item) == key;
            }),
            candidatePool_.end());
        return candidatePool_.size() != oldSize;
    }
    bool RestoreOrAppendCandidate(const std::wstring& path) {
        const std::wstring key = CandidateKey(path);
        if (key.empty()) return false;
        excludedCandidateKeys_.erase(key);
        return AppendCandidate(path);
    }
    bool SwapCandidates(const std::wstring& firstPath, const std::wstring& secondPath) {
        const std::wstring firstKey = CandidateKey(firstPath);
        const std::wstring secondKey = CandidateKey(secondPath);
        if (firstKey.empty() || secondKey.empty() || firstKey == secondKey) return false;
        auto firstIt = std::find_if(candidatePool_.begin(), candidatePool_.end(), [&](const std::wstring& item) {
            return CandidateKey(item) == firstKey;
        });
        auto secondIt = std::find_if(candidatePool_.begin(), candidatePool_.end(), [&](const std::wstring& item) {
            return CandidateKey(item) == secondKey;
        });
        if (firstIt == candidatePool_.end() || secondIt == candidatePool_.end()) return false;
        std::iter_swap(firstIt, secondIt);
        return true;
    }
    std::vector<std::wstring> VisibleCandidates() const {
        std::vector<std::wstring> result;
        result.reserve(candidatePool_.size());
        for (const auto& candidate : candidatePool_) {
            const std::wstring key = CandidateKey(candidate);
            if (!key.empty() && excludedCandidateKeys_.count(key) == 0u) {
                result.push_back(candidate);
            }
        }
        return result;
    }

    // Layout bookkeeping belongs to the Compare session; ViewerApp may only request layout actions.
    CompareLayout Layout() const noexcept { return layout_; }
    const std::array<CompareRole,3>& RoleMru() const noexcept { return roleMru_; }
    const std::array<CompareRole,4>& RoleOrder() const noexcept { return roleOrder_; }
    void ConfigureLayout(CompareLayout layout,std::array<CompareRole,3> roleMru,
                         std::array<CompareRole,4> roleOrder) noexcept {
        layout_=layout; roleMru_=std::move(roleMru); roleOrder_=std::move(roleOrder);
    }
    bool ApplyLayout(CompareLayout layout,std::array<CompareRole,4> roleOrder) noexcept {
        if(layout_==layout) return false;
        layout_=layout; roleOrder_=std::move(roleOrder); return true;
    }
    void SetRoleMru(std::array<CompareRole,3> roleMru) noexcept { roleMru_=std::move(roleMru); }
    void PromoteRoleMru(CompareRole role) noexcept {
        const auto found=std::find(roleMru_.begin(),roleMru_.end(),role);
        if(found==roleMru_.end() || found==roleMru_.begin()) return;
        std::rotate(roleMru_.begin(),found,found+1);
    }
    bool SwapRoleOrderSlots(std::size_t first,std::size_t second) noexcept {
        if(first>=roleOrder_.size() || second>=roleOrder_.size() || first==second) return false;
        std::swap(roleOrder_[first],roleOrder_[second]); return true;
    }
    bool SetSingleFlipFrontRole(CompareRole role) noexcept {
        const auto found = std::find(roleOrder_.begin(), roleOrder_.end(), role);
        if (found == roleOrder_.end()) return false;
        if (found == roleOrder_.begin()) return true;
        std::rotate(roleOrder_.begin(), found, found + 1);
        return true;
    }
    bool Panning() const noexcept { return panning_; }
    void SetPanning(bool value) noexcept { panning_=value; }
    bool InitialPopulatePending() const noexcept { return initialPopulatePending_; }
    void SetInitialPopulatePending(bool value) noexcept { initialPopulatePending_=value; }

    // Compare behavior flags and view state are read-only to ViewerApp.
    bool SyncOperations() const noexcept { return syncOperations_; }
    void SetSyncOperations(bool value) noexcept { syncOperations_=value; }
    bool FollowNavigation() const noexcept { return followNavigation_; }
    bool RoleFixed(CompareRole role) const noexcept {
        const auto index = static_cast<std::size_t>(role);
        return index < fixedRoles_.size() && fixedRoles_[index];
    }
    void SetRoleFixed(CompareRole role, bool fixed) noexcept {
        const auto index = static_cast<std::size_t>(role);
        if (index < fixedRoles_.size()) fixedRoles_[index] = fixed;
    }
    void ResetFixedRoles() noexcept { fixedRoles_.fill(false); }
    void SetFollowNavigation(bool value) noexcept { followNavigation_=value; }
    int ActivePane() const noexcept { return activePane_; }
    void SetActivePane(int pane) noexcept { activePane_=pane; }
    const std::array<float,4>& ZoomFactor() const noexcept { return zoomFactor_; }
    const std::array<float,4>& CenterU() const noexcept { return centerU_; }
    const std::array<float,4>& CenterV() const noexcept { return centerV_; }
    const std::array<bool,4>& ActualSizePending() const noexcept { return actualSizePending_; }
    const std::array<CompareQualityIntent,4>& QualityIntent() const noexcept { return qualityIntent_; }
    const std::array<CompareUpgradeState,4>& UpgradeState() const noexcept { return upgradeState_; }
    void SetQualityIntent(std::size_t index,CompareQualityIntent intent) noexcept {
        if(index<kPaneCount) qualityIntent_[index]=intent;
    }
    void SetUpgradeState(std::size_t index,CompareUpgradeState state) noexcept {
        if(index<kPaneCount) upgradeState_[index]=state;
    }
    bool AnyUpgradeInFlight() const noexcept {
        return std::any_of(upgradeState_.begin(),upgradeState_.end(),[](CompareUpgradeState state){
            return state==CompareUpgradeState::Queued || state==CompareUpgradeState::Decoding;
        });
    }
    void SetPaneView(std::size_t index,float zoom,float u,float v) noexcept {
        if(index>=kPaneCount) return;
        zoomFactor_[index]=zoom;
        centerU_[index]=u;
        centerV_[index]=v;
    }
    void SetPaneZoom(std::size_t index,float zoom) noexcept { if(index<kPaneCount) zoomFactor_[index]=zoom; }
    void SetPaneCenter(std::size_t index,float u,float v) noexcept {
        if(index<kPaneCount){ centerU_[index]=u; centerV_[index]=v; }
    }
    void ResetPaneView(std::size_t index) noexcept {
        ClearPendingLoadWheelEvents(index);
        SetPaneView(index,1.0f,0.5f,0.5f);
    }
    void SetActualSizePending(std::size_t index,bool value) noexcept { if(index<kPaneCount) actualSizePending_[index]=value; }
    void ResetTransforms() noexcept {
        zoomFactor_.fill(1.0f); centerU_.fill(0.5f); centerV_.fill(0.5f); actualSizePending_.fill(false);
        singleFlipIndex_ = 0u;
        for(std::size_t index=0u;index<kPaneCount;++index) ClearPendingLoadWheelEvents(index);
    }
    void ApplyTransformToAllRoles(float zoom,float u,float v) noexcept {
        const float clampedZoom = std::clamp(zoom, 0.05f, 64.0f);
        const float clampedU = std::clamp(u, 0.0f, 1.0f);
        const float clampedV = std::clamp(v, 0.0f, 1.0f);
        zoomFactor_.fill(clampedZoom);
        centerU_.fill(clampedU);
        centerV_.fill(clampedV);
    }
    bool SyncPaneViewFromPeer(std::size_t targetIndex,
                              const std::array<std::size_t,4>& visibleIndices,
                              std::size_t visibleCount,
                              std::size_t preferredPeerIndex) noexcept {
        if (targetIndex >= kPaneCount) return false;
        if (!syncOperations_ && layout_ != CompareLayout::SingleFlip) return false;
        const auto pickPeer = [&](std::size_t candidate) -> bool {
            if (candidate >= kPaneCount || candidate == targetIndex || !paneImage_[candidate]) return false;
            zoomFactor_[targetIndex] = zoomFactor_[candidate];
            centerU_[targetIndex] = centerU_[candidate];
            centerV_[targetIndex] = centerV_[candidate];
            return true;
        };
        if (pickPeer(preferredPeerIndex)) return true;
        visibleCount = std::min(visibleCount, visibleIndices.size());
        for (std::size_t i = 0u; i < visibleCount; ++i) {
            if (pickPeer(visibleIndices[i])) return true;
        }
        for (std::size_t candidate = 0u; candidate < kPaneCount; ++candidate) {
            if (pickPeer(candidate)) return true;
        }
        return false;
    }
    void ApplyPan(std::size_t sourceIndex,float u,float v,
                  const std::array<std::size_t,4>& visibleIndices,std::size_t visibleCount) noexcept {
        if(sourceIndex>=kPaneCount) return;
        centerU_[sourceIndex]=std::clamp(u,0.0f,1.0f); centerV_[sourceIndex]=std::clamp(v,0.0f,1.0f);
        if(layout_==CompareLayout::SingleFlip){
            ApplyTransformToAllRoles(zoomFactor_[sourceIndex],centerU_[sourceIndex],centerV_[sourceIndex]);
            return;
        }
        if(!syncOperations_) return;
        visibleCount=std::min(visibleCount,visibleIndices.size());
        for(std::size_t i=0;i<visibleCount;++i){
            const std::size_t index=visibleIndices[i];
            if(index>=kPaneCount || index==sourceIndex) continue;
            centerU_[index]=centerU_[sourceIndex]; centerV_[index]=centerV_[sourceIndex];
        }
    }
    void ApplyZoom(std::size_t sourceIndex,float zoom,float u,float v,float multiplicativeFactor,
                   const std::array<std::size_t,4>& visibleIndices,std::size_t visibleCount) noexcept {
        if(sourceIndex>=kPaneCount) return;
        zoomFactor_[sourceIndex]=std::clamp(zoom,0.05f,64.0f);
        centerU_[sourceIndex]=std::clamp(u,0.0f,1.0f); centerV_[sourceIndex]=std::clamp(v,0.0f,1.0f);
        if(layout_==CompareLayout::SingleFlip){
            ApplyTransformToAllRoles(zoomFactor_[sourceIndex],centerU_[sourceIndex],centerV_[sourceIndex]);
            return;
        }
        if(!syncOperations_) return;
        visibleCount=std::min(visibleCount,visibleIndices.size());
        for(std::size_t i=0;i<visibleCount;++i){
            const std::size_t index=visibleIndices[i];
            if(index>=kPaneCount || index==sourceIndex) continue;
            if(paneImage_[index]) zoomFactor_[index]=std::clamp(zoomFactor_[index]*multiplicativeFactor,0.05f,64.0f);
            else zoomFactor_[index]=zoomFactor_[sourceIndex];
            centerU_[index]=centerU_[sourceIndex]; centerV_[index]=centerV_[sourceIndex];
        }
    }
    void ApplyFitActualView(std::size_t index,float zoom,bool requestActual) noexcept {
        if(index>=kPaneCount) return;
        ClearPendingLoadWheelEvents(index);
        zoomFactor_[index]=std::clamp(zoom,0.05f,64.0f); centerU_[index]=0.5f; centerV_[index]=0.5f;
        actualSizePending_[index]=requestActual;
        if(requestActual) qualityIntent_[index]=CompareQualityIntent::NativeRequired;
        else if(qualityIntent_[index]==CompareQualityIntent::NativeRequired) qualityIntent_[index]=CompareQualityIntent::NativePreferred;
    }

    // Load/upgrade generations are readable, but only behavior methods may mutate them.
    const std::array<std::atomic<std::uint64_t>,4>& UpgradeGeneration() const noexcept { return upgradeGeneration_; }
    const std::array<std::atomic<std::uint64_t>,4>& LoadGeneration() const noexcept { return loadGeneration_; }
    std::uint64_t LoadGenerationValue(std::size_t index) const noexcept {
        return index<kPaneCount?loadGeneration_[index].load(std::memory_order_acquire):0u;
    }
    std::uint64_t UpgradeGenerationValue(std::size_t index) const noexcept {
        return index<kPaneCount?upgradeGeneration_[index].load(std::memory_order_acquire):0u;
    }
    bool CanCommitLoad(std::size_t index,std::uint64_t generation,const UiAsyncTicket& ticket) const noexcept {
        return IsLoadGenerationCurrent(index,generation) && async_.CanCommit(index,CompareAsyncLane::Load,ticket);
    }
    bool CanCommitUpgrade(std::size_t index,std::uint64_t generation,const UiAsyncTicket& ticket) const noexcept {
        return IsUpgradeGenerationCurrent(index,generation) && async_.CanCommit(index,CompareAsyncLane::Upgrade,ticket);
    }
    bool DeliverLoadIfCurrent(std::size_t index,std::uint64_t generation,const UiAsyncTicket& ticket,
                              const std::function<bool()>& deliver) const {
        return IsLoadGenerationCurrent(index,generation) && async_.DeliverIfCurrent(index,CompareAsyncLane::Load,ticket,deliver);
    }
    bool DeliverUpgradeIfCurrent(std::size_t index,std::uint64_t generation,const UiAsyncTicket& ticket,
                                 const std::function<bool()>& deliver) const {
        return IsUpgradeGenerationCurrent(index,generation) && async_.DeliverIfCurrent(index,CompareAsyncLane::Upgrade,ticket,deliver);
    }
    bool RecordUpgradeDeliveryFailure(std::size_t index,const UiAsyncTicket& ticket) {
        return index<kPaneCount && async_.RecordDeliveryFailure(index,CompareAsyncLane::Upgrade,ticket);
    }
    std::optional<UiAsyncTicket> TakeUpgradeDeliveryFailure(std::size_t index) {
        return index<kPaneCount ? async_.TakeDeliveryFailure(index,CompareAsyncLane::Upgrade) : std::nullopt;
    }
    bool HasUpgradeDeliveryFailure() const noexcept {
        return async_.HasDeliveryFailure(CompareAsyncLane::Upgrade);
    }
    bool HasLoadDeliveryFailure() const noexcept {
        return async_.HasDeliveryFailure(CompareAsyncLane::Load);
    }
    // UI-owner settlement for a failed upgrade pointer delivery. A stale or
    // already-consumed ticket leaves the current slot untouched.
    bool SettleUpgradeDeliveryFailure(std::size_t index) {
        const auto ticket = TakeUpgradeDeliveryFailure(index);
        if (!ticket) return false;
        upgradeState_[index]=CompareUpgradeState::Failed;
        actualSizePending_[index]=false;
        return true;
    }
    bool IsLoadGenerationCurrent(std::size_t index,std::uint64_t generation) const noexcept {
        return index<kPaneCount && loadGeneration_[index].load(std::memory_order_acquire)==generation;
    }
    bool IsUpgradeGenerationCurrent(std::size_t index,std::uint64_t generation) const noexcept {
        return index<kPaneCount && upgradeGeneration_[index].load(std::memory_order_acquire)==generation;
    }
    void InvalidateAllGenerations() noexcept {
        for(auto& generation:loadGeneration_) ++generation;
        for(auto& generation:upgradeGeneration_) ++generation;
        async_.CancelAll(CompareAsyncLane::Load);
        async_.CancelAll(CompareAsyncLane::Upgrade);
    }
    void InvalidateLoad(std::size_t index) {
        if(index>=kPaneCount) return;
        ++loadGeneration_[index]; async_.Cancel(index,CompareAsyncLane::Load); ClearPendingLoad(index);
    }
    void InvalidateLoadAndUpgrade(std::size_t index) {
        if(index>=kPaneCount) return;
        ++loadGeneration_[index]; ++upgradeGeneration_[index];
        async_.Cancel(index,CompareAsyncLane::Load); async_.Cancel(index,CompareAsyncLane::Upgrade);
        ClearPendingLoad(index);
        actualSizePending_[index]=false;
        qualityIntent_[index]=CompareQualityIntent::ProxyAcceptable;
        upgradeState_[index]=CompareUpgradeState::Idle;
    }
    // Role swaps retire work for the old pane identities, but preserve the
    // user's quality request. The caller then swaps these intent fields with
    // the pane business state. In-flight work is reduced to Idle so a stale
    // completion cannot masquerade as a request for the new role.
    void InvalidateLoadAndUpgradeForSwap(std::size_t index) {
        if(index>=kPaneCount) return;
        ++loadGeneration_[index]; ++upgradeGeneration_[index];
        async_.Cancel(index,CompareAsyncLane::Load); async_.Cancel(index,CompareAsyncLane::Upgrade);
        ClearPendingLoad(index);
        upgradeState_[index]=CompareUpgradeState::Idle;
    }
    std::uint64_t BeginUpgrade(std::size_t index) {
        if(index>=kPaneCount) return 0u;
        return ++upgradeGeneration_[index];
    }
    CompareUpgradeStart BeginUpgradeRequest(std::size_t index,std::wstring sourceIdentity) {
        if(index>=kPaneCount) return {};
        const std::uint64_t generation=++upgradeGeneration_[index];
        UiAsyncTicket ticket=async_.Begin(index,CompareAsyncLane::Upgrade,std::move(sourceIdentity));
        upgradeState_[index]=CompareUpgradeState::Queued;
        return CompareUpgradeStart{generation,std::move(ticket)};
    }
    void InvalidateUpgrade(std::size_t index,bool clearIntent=false) {
        if(index>=kPaneCount) return;
        ++upgradeGeneration_[index]; async_.Cancel(index,CompareAsyncLane::Upgrade);
        upgradeState_[index]=CompareUpgradeState::Idle;
        if(clearIntent){ actualSizePending_[index]=false; qualityIntent_[index]=CompareQualityIntent::ProxyAcceptable; }
    }

    CompareLoadStart BeginLoadRequest(std::size_t roleIndex,const ImageLoadSource& source,
                                      CompareLoadReason reason,std::wstring sourceIdentity) {
        if(roleIndex>=kPaneCount) return {};
        const std::uint64_t generation=++loadGeneration_[roleIndex];
        ClearPendingLoadWheelEvents(roleIndex);
        pendingWheelGeneration_[roleIndex]=generation;
        if(sourceIdentity.empty() && source.kind==ImageLoadSourceKind::Clipboard) {
            sourceIdentity=L"#clipboard:"+std::to_wstring(generation);
        }
        UiAsyncTicket ticket=async_.Begin(roleIndex,CompareAsyncLane::Load,std::move(sourceIdentity));
        if(reason!=CompareLoadReason::CmykProof) {
            actualSizePending_[roleIndex]=false;
            ++upgradeGeneration_[roleIndex];
            async_.Cancel(roleIndex,CompareAsyncLane::Upgrade);
            qualityIntent_[roleIndex]=CompareQualityIntent::ProxyAcceptable;
            upgradeState_[roleIndex]=CompareUpgradeState::Idle;
            if(reason!=CompareLoadReason::Navigation) failedNavigationPaths_[roleIndex].clear();
        }
        pendingPathByPane_[roleIndex]=source.kind==ImageLoadSourceKind::File?source.path:std::wstring{};
        pendingDisplayNameByPane_[roleIndex]=source.displayName.empty()
            ? (source.kind==ImageLoadSourceKind::File?std::filesystem::path(source.path).filename().wstring():L"剪贴板图片")
            : source.displayName;
        pendingSourceByRole_[roleIndex]=source;
        pendingReasonByRole_[roleIndex]=reason;
        return CompareLoadStart{generation,std::move(ticket)};
    }
    void ClearPendingLoad(std::size_t roleIndex) {
        if(roleIndex>=kPaneCount) return;
        ClearPendingLoadWheelEvents(roleIndex);
        pendingWheelGeneration_[roleIndex]=0u;
        pendingPathByPane_[roleIndex].clear(); pendingDisplayNameByPane_[roleIndex].clear();
        pendingSourceByRole_[roleIndex].reset();
    }
    bool HasCurrentPendingReplacementLoad(std::size_t roleIndex,std::uint64_t generation) const noexcept {
        return roleIndex<kPaneCount && generation!=0u &&
            IsLoadGenerationCurrent(roleIndex,generation) && pendingWheelGeneration_[roleIndex]==generation &&
            pendingSourceByRole_[roleIndex].has_value() &&
            pendingReasonByRole_[roleIndex]!=CompareLoadReason::CmykProof;
    }
    bool RecordPendingLoadWheelEvent(std::size_t roleIndex,std::uint64_t generation,
                                     std::int32_t wheelDelta,float paneU,float paneV,
                                     bool targetHadImage) noexcept {
        if(!HasCurrentPendingReplacementLoad(roleIndex,generation)) return false;
        auto& events=pendingWheelEvents_[roleIndex];
        constexpr std::size_t kMaximumPendingWheelEvents=256u;
        try {
            if(events.size()>=kMaximumPendingWheelEvents) events.erase(events.begin());
            events.push_back(ComparePendingWheelEvent{
                wheelDelta,std::clamp(paneU,0.0f,1.0f),std::clamp(paneV,0.0f,1.0f),targetHadImage});
            return true;
        } catch(...) {
            return false;
        }
    }
    std::vector<ComparePendingWheelEvent> TakePendingLoadWheelEvents(
        std::size_t roleIndex,std::uint64_t generation,const ImageLoadSource& source) {
        std::vector<ComparePendingWheelEvent> events;
        if(!HasCurrentPendingReplacementLoad(roleIndex,generation) ||
           !PendingLoadSourceMatches(roleIndex,source)) return events;
        events=std::move(pendingWheelEvents_[roleIndex]);
        pendingWheelEvents_[roleIndex].clear();
        pendingWheelGeneration_[roleIndex]=0u;
        return events;
    }
    void ClearPendingLoadWheelGesture(std::size_t roleIndex) noexcept {
        ClearPendingLoadWheelEvents(roleIndex);
    }
    std::optional<ComparePendingLoad> TakePendingLoad(std::size_t roleIndex) {
        if(roleIndex>=kPaneCount || !pendingSourceByRole_[roleIndex]) return std::nullopt;
        ComparePendingLoad pending{*pendingSourceByRole_[roleIndex],pendingReasonByRole_[roleIndex]};
        ClearPendingLoad(roleIndex);
        return pending;
    }
    void ClearAllPendingLoadsAndInvalidate() {
        for(std::size_t index=0;index<kPaneCount;++index){
            ++loadGeneration_[index]; ++upgradeGeneration_[index]; ClearPendingLoad(index); actualSizePending_[index]=false;
            qualityIntent_[index]=CompareQualityIntent::ProxyAcceptable; upgradeState_[index]=CompareUpgradeState::Idle;
        }
        async_.CancelAll(CompareAsyncLane::Load);
        async_.CancelAll(CompareAsyncLane::Upgrade);
    }
    const std::array<std::wstring,4>& PendingPathByPane() const noexcept { return pendingPathByPane_; }
    const std::array<std::wstring,4>& PendingDisplayNameByPane() const noexcept { return pendingDisplayNameByPane_; }
    const std::array<std::optional<ImageLoadSource>,4>& PendingSourceByRole() const noexcept { return pendingSourceByRole_; }
    const std::array<CompareLoadReason,4>& PendingReasonByRole() const noexcept { return pendingReasonByRole_; }

    const std::wstring& FailedNavigationPath(std::size_t index) const noexcept {
        return failedNavigationPaths_[index];
    }
    void SetFailedNavigationPath(std::size_t index,std::wstring path) {
        failedNavigationPaths_[index]=std::move(path);
    }

    // Worker queue bookkeeping is private to the session runtime.
    void PublishLoadRequest(std::size_t roleIndex,CompareLoadRequest request) {
        if(roleIndex>=kPaneCount) return;
        {
            std::lock_guard<std::mutex> lock(loadMutex_);
            loadPending_[roleIndex]=std::move(request);
        }
        loadCondition_.notify_all();
    }
    bool WaitTakeLoadRequest(std::size_t roleIndex,CompareLoadRequest& request) {
        if(roleIndex>=kPaneCount) return false;
        std::unique_lock<std::mutex> lock(loadMutex_);
        loadCondition_.wait(lock,[this,roleIndex]{ return stopLoadWorkers_ || loadPending_[roleIndex].has_value(); });
        if(stopLoadWorkers_) return false;
        request=std::move(*loadPending_[roleIndex]); loadPending_[roleIndex].reset(); return true;
    }
    void ResumeLoadWorkers() {
        std::lock_guard<std::mutex> lock(loadMutex_); stopLoadWorkers_=false;
    }
    void RequestLoadWorkersStop() {
        async_.CancelAll(CompareAsyncLane::Load);
        {
            std::lock_guard<std::mutex> lock(loadMutex_);
            stopLoadWorkers_=true; for(auto& pending:loadPending_) pending.reset();
        }
        loadCondition_.notify_all();
    }

    CompareAsyncRuntime& Async() noexcept { return async_; }
    const CompareAsyncRuntime& Async() const noexcept { return async_; }
    std::vector<CompareUpgradeThreadEntry>& UpgradeThreads() noexcept { return upgradeThreads_; }
    std::array<std::thread,4>& LoadThreads() noexcept { return loadThreads_; }

    // Pane business content is read-only. D2D bitmap/proxy lifetime remains in ViewerApp.
    const std::array<std::wstring,4>& PanePath() const noexcept { return panePath_; }
    const std::array<std::wstring,4>& PaneDisplayName() const noexcept { return paneDisplayName_; }
    const std::array<ImageLoadSourceKind,4>& PaneSourceKind() const noexcept { return paneSourceKind_; }
    const std::array<std::shared_ptr<const std::vector<BYTE>>,4>& PaneClipboardBytes() const noexcept { return paneClipboardBytes_; }
    const std::array<std::uint64_t,4>& PaneFileBytes() const noexcept { return paneFileBytes_; }
    const std::array<bool,4>& PaneFileBytesKnown() const noexcept { return paneFileBytesKnown_; }
    const std::array<FileIdentityRecord,4>& PaneIdentity() const noexcept { return paneIdentity_; }
    const std::array<std::shared_ptr<DecodedImage>,4>& PaneImage() const noexcept { return paneImage_; }
    void CommitPaneSource(std::size_t index,std::shared_ptr<DecodedImage> image,const ImageLoadSource& source,
                          FileIdentityRecord identity={}) {
        if(index>=kPaneCount) return;
        failedNavigationPaths_[index].clear();
        ClearReadyNativeImage(index);
        paneImage_[index]=std::move(image);
        if(paneImage_[index] && !paneImage_[index]->displayProxy && !paneImage_[index]->fromRawPreview) {
            qualityIntent_[index]=CompareQualityIntent::NativePreferred;
            upgradeState_[index]=CompareUpgradeState::Ready;
        } else if(paneImage_[index]) {
            qualityIntent_[index]=CompareQualityIntent::NativePreferred;
            upgradeState_[index]=CompareUpgradeState::Idle;
        } else {
            qualityIntent_[index]=CompareQualityIntent::ProxyAcceptable;
            upgradeState_[index]=CompareUpgradeState::Idle;
        }
        panePath_[index]=source.kind==ImageLoadSourceKind::File?source.path:std::wstring{};
        paneDisplayName_[index]=source.displayName.empty()
            ? (source.kind==ImageLoadSourceKind::File?std::filesystem::path(source.path).filename().wstring():L"剪贴板图片")
            : source.displayName;
        paneSourceKind_[index]=source.kind;
        paneClipboardBytes_[index]=source.kind==ImageLoadSourceKind::Clipboard?source.encodedBytes:nullptr;
        if(source.kind==ImageLoadSourceKind::File){
            paneFileBytes_[index]=identity.valid?identity.fileSize:0u;
            paneFileBytesKnown_[index]=identity.valid; paneIdentity_[index]=identity;
        }else{
            paneFileBytes_[index]=source.encodedBytes?source.encodedBytes->size():0u;
            paneFileBytesKnown_[index]=static_cast<bool>(source.encodedBytes); paneIdentity_[index]={};
        }
    }
    void CommitPaneImage(std::size_t index,std::shared_ptr<DecodedImage> image) {
        if(index<kPaneCount) paneImage_[index]=std::move(image);
    }
    void SetReadyNativeImage(std::size_t index,std::shared_ptr<DecodedImage> image,FileIdentityRecord identity={},
                             UiAsyncTicket ticket={}) {
        if(index>=kPaneCount) return;
        readyNativeImage_[index]=std::move(image);
        readyNativeIdentity_[index]=identity;
        readyNativeTicket_[index]=std::move(ticket);
    }
    const std::array<std::shared_ptr<DecodedImage>,4>& ReadyNativeImage() const noexcept { return readyNativeImage_; }
    const std::array<FileIdentityRecord,4>& ReadyNativeIdentity() const noexcept { return readyNativeIdentity_; }
    const UiAsyncTicket& ReadyNativeTicket(std::size_t index) const noexcept { return readyNativeTicket_[index]; }
    void ClearReadyNativeImage(std::size_t index) noexcept {
        if(index<kPaneCount){
            readyNativeImage_[index].reset(); readyNativeIdentity_[index]={}; readyNativeTicket_[index]={};
        }
    }
    void CommitLoadedPane(std::size_t index,std::shared_ptr<DecodedImage> image,const ImageLoadSource& source,
                          FileIdentityRecord identity={}) {
        if(index>=kPaneCount) return;
        ClearPendingLoad(index);
        CommitPaneSource(index,std::move(image),source,identity);
        if(!syncOperations_ && layout_!=CompareLayout::SingleFlip) ResetPaneView(index);
    }
    void CommitPaneFilePreview(std::size_t index,std::wstring path,std::shared_ptr<DecodedImage> image,
                               std::uint64_t bytes,bool bytesKnown,std::wstring displayName={}) {
        if(index>=kPaneCount) return;
        ImageLoadSource source; source.kind=ImageLoadSourceKind::File; source.path=std::move(path); source.displayName=std::move(displayName);
        CommitPaneSource(index,std::move(image),source,{});
        paneFileBytes_[index]=bytes; paneFileBytesKnown_[index]=bytesKnown;
    }
    ComparePaneSnapshot SnapshotPane(std::size_t index) const {
        if(index>=kPaneCount) return {};
        return ComparePaneSnapshot{paneImage_[index],panePath_[index],paneDisplayName_[index],paneSourceKind_[index],
            paneClipboardBytes_[index],paneFileBytes_[index],paneFileBytesKnown_[index],paneIdentity_[index]};
    }
    void SetPaneFileMetadata(std::size_t index,std::uint64_t bytes,bool known,FileIdentityRecord identity={}) {
        if(index>=kPaneCount) return;
        paneFileBytes_[index]=bytes;
        paneFileBytesKnown_[index]=known;
        paneIdentity_[index]=identity;
    }
    void ClearPaneBusinessState(std::size_t index) {
        if(index>=kPaneCount) return;
        failedNavigationPaths_[index].clear();
        ClearPendingLoad(index); paneImage_[index].reset(); panePath_[index].clear(); paneDisplayName_[index].clear();
        paneSourceKind_[index]=ImageLoadSourceKind::File; paneClipboardBytes_[index].reset(); paneFileBytes_[index]=0u;
        paneFileBytesKnown_[index]=false; paneIdentity_[index]={}; actualSizePending_[index]=false; ClearReadyNativeImage(index);
        qualityIntent_[index]=CompareQualityIntent::ProxyAcceptable; upgradeState_[index]=CompareUpgradeState::Idle;
    }
    void SwapPaneBusinessState(std::size_t first,std::size_t second) {
        if(first>=kPaneCount || second>=kPaneCount || first==second) return;
        std::swap(panePath_[first],panePath_[second]);
        std::swap(paneDisplayName_[first],paneDisplayName_[second]);
        std::swap(paneSourceKind_[first],paneSourceKind_[second]);
        std::swap(paneClipboardBytes_[first],paneClipboardBytes_[second]);
        std::swap(paneFileBytes_[first],paneFileBytes_[second]);
        std::swap(paneFileBytesKnown_[first],paneFileBytesKnown_[second]);
        std::swap(paneIdentity_[first],paneIdentity_[second]);
        std::swap(paneImage_[first],paneImage_[second]);
        std::swap(readyNativeImage_[first],readyNativeImage_[second]);
        std::swap(readyNativeIdentity_[first],readyNativeIdentity_[second]);
        // Promoted pixels may be reused, but their old role tickets were retired.
        readyNativeTicket_[first]={};
        readyNativeTicket_[second]={};
        ClearPendingLoad(first); ClearPendingLoad(second);
        failedNavigationPaths_[first].clear(); failedNavigationPaths_[second].clear();
        std::swap(qualityIntent_[first],qualityIntent_[second]);
        std::swap(upgradeState_[first],upgradeState_[second]);
        std::swap(zoomFactor_[first],zoomFactor_[second]);
        std::swap(centerU_[first],centerU_[second]);
        std::swap(centerV_[first],centerV_[second]);
        std::swap(actualSizePending_[first],actualSizePending_[second]);
    }

    std::array<ID2D1Bitmap*,4>& PaneBitmap() noexcept { return paneBitmap_; }
    const std::array<ID2D1Bitmap*,4>& PaneBitmap() const noexcept { return paneBitmap_; }
    const std::array<std::shared_ptr<DecodedImage>,4>& InteractiveProxyImage() const noexcept { return interactiveProxyImage_; }
    void ClearInteractiveProxyImage(std::size_t index) noexcept { if(index<kPaneCount) interactiveProxyImage_[index].reset(); }
    void SetInteractiveProxyImage(std::size_t index,std::shared_ptr<DecodedImage> image) noexcept {
        if(index<kPaneCount) interactiveProxyImage_[index]=std::move(image);
    }
    void SwapInteractiveProxyImages(std::size_t first,std::size_t second) noexcept {
        if(first<kPaneCount && second<kPaneCount && first!=second) std::swap(interactiveProxyImage_[first],interactiveProxyImage_[second]);
    }
    bool CaptureInteractiveProxyFromPane(std::size_t index) noexcept {
        if(index>=kPaneCount || interactiveProxyImage_[index] || !paneImage_[index]) return false;
        if(!paneImage_[index]->displayProxy && !paneImage_[index]->fromRawPreview) return false;
        interactiveProxyImage_[index]=paneImage_[index]; return true;
    }
    std::array<ID2D1Bitmap*,4>& InteractiveProxyBitmap() noexcept { return interactiveProxyBitmap_; }

    const CompareFamilyNavigationPlan& FamilyNavigationPlan() const noexcept { return familyNavigationPlan_; }
    void ResetFamilyNavigationPlan() noexcept { familyNavigationPlan_=CompareFamilyNavigationPlan{}; }
    void BeginFamilyNavigationPlan(std::wstring originalPath,std::size_t targetFileIndex,
                                   std::array<std::optional<ImageLoadSource>,3> followers,
                                   CompareLoadReason reason=CompareLoadReason::Navigation,
                                   std::wstring previousOriginal={},bool needsCandidateScan=false) {
        familyNavigationPlan_=CompareFamilyNavigationPlan{};
        familyNavigationPlan_.active=true;
        familyNavigationPlan_.originalPath=std::move(originalPath);
        familyNavigationPlan_.targetFileIndex=targetFileIndex;
        familyNavigationPlan_.reason=reason;
        familyNavigationPlan_.followers=std::move(followers);
        familyNavigationPlan_.previousOriginal=std::move(previousOriginal);
        familyNavigationPlan_.needsCandidateScan=needsCandidateScan;
    }
    bool SetFamilyNavigationCandidates(std::vector<std::wstring> candidates,
        std::array<std::optional<ImageLoadSource>,3> followers) {
        if(!familyNavigationPlan_.active || !familyNavigationPlan_.needsCandidateScan || familyNavigationPlan_.inFlightFollower) return false;
        familyNavigationPlan_.candidatePaths=std::move(candidates);
        familyNavigationPlan_.followers=std::move(followers);
        familyNavigationPlan_.needsCandidateScan=false;
        return true;
    }
    std::optional<std::pair<CompareRole,ImageLoadSource>> BeginNextFamilyFollower(std::optional<std::size_t> preferred={}) {
        if(!familyNavigationPlan_.active || familyNavigationPlan_.inFlightFollower || !followNavigation_ || familyNavigationPlan_.needsCandidateScan) return std::nullopt;
        const auto pending=[&](std::size_t i) {return i<familyNavigationPlan_.followers.size() && !familyNavigationPlan_.completed[i] && familyNavigationPlan_.followers[i] && familyNavigationPlan_.followers[i]->Valid();};
        const auto begin=[&](std::size_t i) {
            const auto role=static_cast<CompareRole>(i);familyNavigationPlan_.inFlightFollower=role;
            return std::make_pair(role,*familyNavigationPlan_.followers[i]);
        };
        if(preferred && pending(*preferred)) return begin(*preferred);
        for(std::size_t i=0;i<familyNavigationPlan_.followers.size();++i) if(pending(i)) return begin(i);
        ResetFamilyNavigationPlan(); return std::nullopt;
    }
    bool ReplaceInFlightFamilyFollower(CompareRole role, const ImageLoadSource& source) {
        if (!familyNavigationPlan_.inFlightFollower || *familyNavigationPlan_.inFlightFollower != role ||
            !source.Valid() || static_cast<std::size_t>(role) >= familyNavigationPlan_.followers.size()) return false;
        familyNavigationPlan_.followers[static_cast<std::size_t>(role)] = source;
        return true;
    }
    bool CompleteFamilyFollower(CompareRole role) noexcept {
        if(!familyNavigationPlan_.inFlightFollower || *familyNavigationPlan_.inFlightFollower!=role) return false;
        familyNavigationPlan_.completed[static_cast<std::size_t>(role)]=true;
        familyNavigationPlan_.inFlightFollower.reset();
        return true;
    }

    bool DirectRecallSession() const noexcept { return directRecallSession_; }
    void SetDirectRecallSession(bool value) noexcept { directRecallSession_=value; }
    void ClearDirectRecall() noexcept {
        recallOwnerImage_.reset(); recallOwnerPath_.clear(); recallOwnerIdentity_={};
        recallPaths_.fill(std::wstring{}); recallIdentities_.fill(FileIdentityRecord{});
        recallLayout_=CompareLayout::TwoVertical;
        recallRoleMru_={CompareRole::Compare1,CompareRole::Compare2,CompareRole::Compare3};
        recallValid_=false;
    }
    void CommitDirectRecall(std::shared_ptr<DecodedImage> ownerImage,std::wstring ownerPath,
                            FileIdentityRecord ownerIdentity,std::array<std::wstring,3> paths,
                            std::array<FileIdentityRecord,3> identities,CompareLayout layout,
                            std::array<CompareRole,3> roleMru) {
        recallOwnerImage_=std::move(ownerImage); recallOwnerPath_=std::move(ownerPath); recallOwnerIdentity_=ownerIdentity;
        recallPaths_=std::move(paths); recallIdentities_=std::move(identities); recallLayout_=layout;
        recallRoleMru_=std::move(roleMru); recallValid_=true;
    }
    CompareDirectRecallSnapshot SnapshotDirectRecall() const {
        CompareDirectRecallSnapshot snapshot;
        snapshot.valid=recallValid_; snapshot.ownerImage=recallOwnerImage_.lock(); snapshot.ownerPath=recallOwnerPath_;
        snapshot.ownerIdentity=recallOwnerIdentity_; snapshot.paths=recallPaths_; snapshot.identities=recallIdentities_;
        snapshot.layout=recallLayout_; snapshot.roleMru=recallRoleMru_; return snapshot;
    }

    static std::size_t SessionImageByteSize(const std::shared_ptr<DecodedImage>& image) noexcept {
        if(!image) return 0u;
        std::size_t total=image->srgbPixels.size()+image->displayPixels.size();
        for(const auto& frame:image->animationSrgbFrames) total+=frame.size();
        for(const auto& frame:image->animationDisplayFrames) total+=frame.size();
        total+=image->animationDelaysMs.size()*sizeof(UINT);
        return total;
    }
    void ClearSessionCache() noexcept {
        sessionCache_.clear(); sessionCacheBytes_=0u; sessionCacheUseCounter_=0u;
    }
    void StoreSessionImage(const std::wstring& path,const std::shared_ptr<DecodedImage>& image,
                           FileIdentityRecord identity={}) {
        if(path.empty() || !image || !identity.valid) return;
        auto found=sessionCache_.find(path);
        if(found!=sessionCache_.end() && found->second.identity.valid &&
           !SameFileIdentity(found->second.identity,identity)) {
            sessionCacheBytes_=sessionCacheBytes_>=SessionEntryBytes(found->second)
                ? sessionCacheBytes_-SessionEntryBytes(found->second):0u;
            sessionCache_.erase(found); found=sessionCache_.end();
        }
        if(found==sessionCache_.end()) found=sessionCache_.emplace(path,CompareSessionCacheEntry{}).first;
        sessionCacheBytes_=sessionCacheBytes_>=SessionEntryBytes(found->second)
            ? sessionCacheBytes_-SessionEntryBytes(found->second):0u;
        if(image->displayProxy || image->fromRawPreview) found->second.proxy=image;
        else found->second.native=image;
        found->second.identity=identity;
        found->second.lastUse=++sessionCacheUseCounter_;
        sessionCacheBytes_+=SessionEntryBytes(found->second);
    }
    CompareSessionCacheLookup LookupSessionImage(const std::wstring& path,const FileIdentityRecord& identity,
                                                 bool preferNative) {
        const auto found=sessionCache_.find(path);
        if(found==sessionCache_.end()) return {};
        // An unavailable current identity is not evidence that the cached entry is stale.
        // Skip reuse until identity is known; only evict on a proven mismatch.
        if(!identity.valid) return {};
        if(!found->second.identity.valid || !SameFileIdentity(identity,found->second.identity)) {
            sessionCacheBytes_=sessionCacheBytes_>=SessionEntryBytes(found->second)
                ? sessionCacheBytes_-SessionEntryBytes(found->second):0u;
            sessionCache_.erase(found); return {};
        }
        found->second.lastUse=++sessionCacheUseCounter_;
        if(preferNative && found->second.native) return {found->second.native,found->second.identity,true};
        if(found->second.proxy) return {found->second.proxy,found->second.identity,false};
        if(found->second.native) return {found->second.native,found->second.identity,true};
        return {};
    }
    // When a compare entry aliases a payload already owned by another cache,
    // the owner callback may provide that owner's pointer query.  Recompute a
    // deduplicated session total for that cross-owner sample; the normal local
    // trim bookkeeping remains session-cache-only and does not need a global
    // payload registry.
    std::size_t SessionCacheBytes(
        const std::function<bool(const DecodedImage*)>& ownedElsewhere = {}) const {
        if (!ownedElsewhere) return sessionCacheBytes_;
        std::unordered_set<const DecodedImage*> seen;
        std::size_t total = 0u;
        const auto add = [&](const std::shared_ptr<DecodedImage>& image) {
            if (!image || !seen.insert(image.get()).second) return;
            if (ownedElsewhere(image.get())) return;
            total += SessionImageByteSize(image);
        };
        for (const auto& item : sessionCache_) {
            add(item.second.proxy);
            add(item.second.native);
        }
        return total;
    }
    std::size_t SessionNativeCount() const noexcept {
        return static_cast<std::size_t>(std::count_if(sessionCache_.begin(),sessionCache_.end(),[](const auto& item){
            return static_cast<bool>(item.second.native);
        }));
    }
    void TrimSessionCache(std::size_t nativeByteLimit,std::size_t totalByteLimit,
                          const std::wstring& activePath,const std::vector<std::wstring>& visiblePaths) {
        auto isVisible=[&](const std::wstring& path){
            return std::any_of(visiblePaths.begin(),visiblePaths.end(),[&](const std::wstring& visible){
                return path==visible;
            });
        };
        auto nativeBytes=[&](){
            std::size_t total=0u;
            for(const auto& item:sessionCache_) total+=SessionImageByteSize(item.second.native);
            return total;
        };
        auto chooseNative=[&](bool allowVisible){
            auto candidate=sessionCache_.end();
            for(auto it=sessionCache_.begin();it!=sessionCache_.end();++it){
                if(!it->second.native || it->first==activePath) continue;
                if(!allowVisible && isVisible(it->first)) continue;
                if(candidate==sessionCache_.end() || it->second.lastUse<candidate->second.lastUse) candidate=it;
            }
            return candidate;
        };
        while(nativeBytes()>nativeByteLimit || sessionCacheBytes_>totalByteLimit){
            auto candidate=chooseNative(false);
            if(candidate==sessionCache_.end()) candidate=chooseNative(true);
            if(candidate==sessionCache_.end()) break;
            const std::size_t bytes=SessionImageByteSize(candidate->second.native);
            candidate->second.native.reset();
            sessionCacheBytes_=sessionCacheBytes_>=bytes?sessionCacheBytes_-bytes:0u;
            if(!candidate->second.proxy){ sessionCache_.erase(candidate); }
        }
        constexpr std::size_t kSessionProxyPathLimit=256u;
        while((sessionCache_.size()>kSessionProxyPathLimit || sessionCacheBytes_>totalByteLimit) && sessionCache_.size()>1u){
            auto candidate=sessionCache_.end();
            for(auto it=sessionCache_.begin();it!=sessionCache_.end();++it){
                if(it->first==activePath || isVisible(it->first)) continue;
                if(candidate==sessionCache_.end() || it->second.lastUse<candidate->second.lastUse) candidate=it;
            }
            if(candidate==sessionCache_.end()) break;
            const std::size_t bytes=SessionEntryBytes(candidate->second);
            sessionCacheBytes_=sessionCacheBytes_>=bytes?sessionCacheBytes_-bytes:0u;
            sessionCache_.erase(candidate);
        }
    }

    bool PrefixRuleActive() const noexcept { return prefixRuleActive_; }
    const std::wstring& PrefixRuleBase() const noexcept { return prefixRuleBase_; }
    void SetPrefixRule(std::wstring base) { prefixRuleBase_=std::move(base); prefixRuleActive_=!prefixRuleBase_.empty(); }
    void ClearPrefixRule() noexcept { prefixRuleActive_=false; prefixRuleBase_.clear(); }
    bool PendingPrefixAfterFolderScan() const noexcept { return pendingPrefixAfterFolderScan_; }
    void MarkPendingPrefixAfterFolderScan() noexcept { pendingPrefixAfterFolderScan_=true; }
    void ClearPendingPrefixAfterFolderScan() noexcept { pendingPrefixAfterFolderScan_=false; }
private:
    void ClearPendingLoadWheelEvents(std::size_t roleIndex) noexcept {
        if(roleIndex<kPaneCount) pendingWheelEvents_[roleIndex].clear();
    }

    bool PendingLoadSourceMatches(std::size_t roleIndex,const ImageLoadSource& source) const noexcept {
        if(roleIndex>=kPaneCount || !pendingSourceByRole_[roleIndex]) return false;
        const ImageLoadSource& pending=*pendingSourceByRole_[roleIndex];
        if(pending.kind!=source.kind) return false;
        if(pending.kind==ImageLoadSourceKind::File) return pending.path==source.path;
        return pending.encodedBytes==source.encodedBytes;
    }

    static std::wstring CandidateKey(const std::wstring& path) {
        std::wstring key = std::filesystem::path(path).lexically_normal().wstring();
        std::transform(key.begin(), key.end(), key.begin(), [](wchar_t ch) {
            return static_cast<wchar_t>(std::towlower(ch));
        });
        return key;
    }

    static std::size_t SessionEntryBytes(const CompareSessionCacheEntry& entry) noexcept {
        std::size_t total=SessionImageByteSize(entry.proxy);
        if(entry.native && entry.native.get()!=entry.proxy.get()) total+=SessionImageByteSize(entry.native);
        return total;
    }

    CompareLayout layout_=CompareLayout::TwoVertical;
    std::array<CompareRole,3> roleMru_{CompareRole::Compare1,CompareRole::Compare2,CompareRole::Compare3};
    std::array<CompareRole,4> roleOrder_{CompareRole::Original,CompareRole::Compare1,CompareRole::Compare2,CompareRole::Compare3};
    bool syncOperations_=true, followNavigation_=true, panning_=false, initialPopulatePending_=false;
    std::array<bool,3> fixedRoles_{};
    int activePane_=0;
    std::array<float,4> zoomFactor_{1,1,1,1}, centerU_{0.5f,0.5f,0.5f,0.5f}, centerV_{0.5f,0.5f,0.5f,0.5f};
    std::array<bool,4> actualSizePending_{};
    std::array<CompareQualityIntent,4> qualityIntent_{
        CompareQualityIntent::ProxyAcceptable,CompareQualityIntent::ProxyAcceptable,
        CompareQualityIntent::ProxyAcceptable,CompareQualityIntent::ProxyAcceptable};
    std::array<CompareUpgradeState,4> upgradeState_{
        CompareUpgradeState::Idle,CompareUpgradeState::Idle,CompareUpgradeState::Idle,CompareUpgradeState::Idle};
    std::array<std::atomic<std::uint64_t>,4> upgradeGeneration_{}, loadGeneration_{};
    CompareAsyncRuntime async_;
    std::vector<CompareUpgradeThreadEntry> upgradeThreads_;
    std::array<std::thread,4> loadThreads_{};
    std::array<std::optional<CompareLoadRequest>,4> loadPending_{};
    std::mutex loadMutex_; std::condition_variable loadCondition_; bool stopLoadWorkers_=false;
    std::array<std::wstring,4> panePath_{}, paneDisplayName_{};
    std::array<ImageLoadSourceKind,4> paneSourceKind_{ImageLoadSourceKind::File,ImageLoadSourceKind::File,ImageLoadSourceKind::File,ImageLoadSourceKind::File};
    std::array<std::shared_ptr<const std::vector<BYTE>>,4> paneClipboardBytes_{};
    std::array<std::uint64_t,4> paneFileBytes_{}; std::array<bool,4> paneFileBytesKnown_{};
    std::array<FileIdentityRecord,4> paneIdentity_{};
    std::array<std::shared_ptr<DecodedImage>,4> paneImage_{};
    std::array<std::shared_ptr<DecodedImage>,4> readyNativeImage_{};
    std::array<FileIdentityRecord,4> readyNativeIdentity_{};
    std::array<UiAsyncTicket,4> readyNativeTicket_{};
    std::array<ID2D1Bitmap*,4> paneBitmap_{nullptr,nullptr,nullptr,nullptr};
    std::array<std::shared_ptr<DecodedImage>,4> interactiveProxyImage_{};
    std::array<ID2D1Bitmap*,4> interactiveProxyBitmap_{nullptr,nullptr,nullptr,nullptr};
    std::array<std::wstring,4> pendingPathByPane_{}, pendingDisplayNameByPane_{};
    std::array<std::optional<ImageLoadSource>,4> pendingSourceByRole_{};
    std::array<CompareLoadReason,4> pendingReasonByRole_{CompareLoadReason::ManualOpen,CompareLoadReason::ManualOpen,CompareLoadReason::ManualOpen,CompareLoadReason::ManualOpen};
    std::array<std::uint64_t,4> pendingWheelGeneration_{};
    std::array<std::vector<ComparePendingWheelEvent>,4> pendingWheelEvents_{};
    std::array<std::wstring,4> failedNavigationPaths_{};
    CompareFamilyNavigationPlan familyNavigationPlan_{};
    std::unordered_map<std::wstring,CompareSessionCacheEntry> sessionCache_;
    std::vector<std::wstring> candidatePool_;
    std::unordered_set<std::wstring> excludedCandidateKeys_;
    std::size_t sessionCacheBytes_=0u;
    std::uint64_t sessionCacheUseCounter_=0u;
    bool directRecallSession_=false, recallValid_=false;
    std::weak_ptr<DecodedImage> recallOwnerImage_; std::wstring recallOwnerPath_; FileIdentityRecord recallOwnerIdentity_{};
    std::array<std::wstring,3> recallPaths_{}; std::array<FileIdentityRecord,3> recallIdentities_{};
    CompareLayout recallLayout_=CompareLayout::TwoVertical;
    std::array<CompareRole,3> recallRoleMru_{CompareRole::Compare1,CompareRole::Compare2,CompareRole::Compare3};
    bool prefixRuleActive_ = false;
    std::wstring prefixRuleBase_;
    bool pendingPrefixAfterFolderScan_ = false;
    std::size_t singleFlipIndex_ = 0u;
};
} // namespace fasticc
