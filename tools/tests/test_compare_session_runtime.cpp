#include "compare_session_runtime.h"
#include "compare_async_runtime.h"
#include <array>
#include <cassert>
#include <cmath>

void TestCompareAsyncRuntime() {
    fasticc::CompareAsyncRuntime asyncRuntime;
    const auto aLoad = asyncRuntime.Begin(0u, fasticc::CompareAsyncLane::Load, L"a");
    const auto bLoad = asyncRuntime.Begin(1u, fasticc::CompareAsyncLane::Load, L"b");
    const auto aUpgrade = asyncRuntime.Begin(0u, fasticc::CompareAsyncLane::Upgrade, L"a");
    asyncRuntime.Cancel(0u, fasticc::CompareAsyncLane::Load);
    assert(!asyncRuntime.CanCommit(0u, fasticc::CompareAsyncLane::Load, aLoad));
    assert(asyncRuntime.CanCommit(1u, fasticc::CompareAsyncLane::Load, bLoad));
    assert(asyncRuntime.CanCommit(0u, fasticc::CompareAsyncLane::Upgrade, aUpgrade));

    const auto load = asyncRuntime.Begin(2u, fasticc::CompareAsyncLane::Load, L"x");
    const auto upgrade = asyncRuntime.Begin(2u, fasticc::CompareAsyncLane::Upgrade, L"x");
    asyncRuntime.CancelAll(fasticc::CompareAsyncLane::Load);
    assert(!asyncRuntime.CanCommit(2u, fasticc::CompareAsyncLane::Load, load));
    assert(asyncRuntime.CanCommit(2u, fasticc::CompareAsyncLane::Upgrade, upgrade));

    const auto first = asyncRuntime.Begin(0u, fasticc::CompareAsyncLane::Upgrade, L"first");
    const auto second = asyncRuntime.Begin(1u, fasticc::CompareAsyncLane::Upgrade, L"second");
    assert(!asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));
    assert(asyncRuntime.RecordDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade, first));
    assert(asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));
    assert(asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));
    assert(!asyncRuntime.HasDeliveryFailure(1u, fasticc::CompareAsyncLane::Upgrade));
    assert(!asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Load));
    const auto settled = asyncRuntime.TakeDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade);
    assert(settled && settled->generation == first.generation);
    assert(!asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));
    assert(!asyncRuntime.TakeDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade));
    assert(asyncRuntime.CanCommit(1u, fasticc::CompareAsyncLane::Upgrade, second));

    const auto stale = asyncRuntime.Begin(0u, fasticc::CompareAsyncLane::Upgrade, L"new");
    assert(!asyncRuntime.RecordDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade, first));
    assert(!asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));
    assert(asyncRuntime.CanCommit(0u, fasticc::CompareAsyncLane::Upgrade, stale));
    assert(asyncRuntime.RecordDeliveryFailure(0u, fasticc::CompareAsyncLane::Upgrade, stale));
    assert(asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));
    asyncRuntime.Cancel(0u, fasticc::CompareAsyncLane::Upgrade);
    assert(!asyncRuntime.HasDeliveryFailure(fasticc::CompareAsyncLane::Upgrade));

    const auto a = asyncRuntime.Begin(0u, fasticc::CompareAsyncLane::Load, L"a");
    const auto b = asyncRuntime.Begin(3u, fasticc::CompareAsyncLane::Upgrade, L"b");
    asyncRuntime.SetClosing(true);
    assert(!asyncRuntime.CanCommit(0u, fasticc::CompareAsyncLane::Load, a));
    assert(!asyncRuntime.CanCommit(3u, fasticc::CompareAsyncLane::Upgrade, b));
}

int main(){
    fasticc::CompareSessionRuntime s;
    assert(s.PanePath().size()==4u && s.LoadThreads().size()==4u);
    assert(s.Layout()==fasticc::CompareLayout::TwoVertical);

    // The session owner must accept every user-facing layout without losing
    // the four persistent role slots; geometry is projected by ViewerApp.
    const std::array<fasticc::CompareLayout,5> allLayouts{
        fasticc::CompareLayout::SingleFlip,
        fasticc::CompareLayout::TwoVertical,
        fasticc::CompareLayout::TwoHorizontal,
        fasticc::CompareLayout::ThreeColumns,
        fasticc::CompareLayout::FourGrid};
    const std::array<fasticc::CompareRole,4> canonicalRoles{
        fasticc::CompareRole::Original,
        fasticc::CompareRole::Compare1,
        fasticc::CompareRole::Compare2,
        fasticc::CompareRole::Compare3};
    for (const auto layout : allLayouts) {
        s.ConfigureLayout(layout,
            {fasticc::CompareRole::Compare1,fasticc::CompareRole::Compare2,fasticc::CompareRole::Compare3},
            canonicalRoles);
        assert(s.Layout()==layout);
        assert(s.RoleOrder()==canonicalRoles);
        assert(s.PanePath().size()==4u);
    }
    s.SetActivePane(2);
    assert(s.ActivePane()==2);
    s.SetFollowNavigation(true);
    assert(s.FollowNavigation());
    s.SetFollowNavigation(false);
    assert(!s.FollowNavigation());

    s.ConfigureLayout(
        fasticc::CompareLayout::FourGrid,
        {fasticc::CompareRole::Compare3,fasticc::CompareRole::Compare2,fasticc::CompareRole::Compare1},
        {fasticc::CompareRole::Original,fasticc::CompareRole::Compare3,fasticc::CompareRole::Compare2,fasticc::CompareRole::Compare1});
    assert(s.Layout()==fasticc::CompareLayout::FourGrid);
    assert(s.RoleMru()[0]==fasticc::CompareRole::Compare3);
    s.PromoteRoleMru(fasticc::CompareRole::Compare1);
    assert(s.RoleMru()[0]==fasticc::CompareRole::Compare1);
    assert(s.SwapRoleOrderSlots(1u,3u));
    assert(s.RoleOrder()[1]==fasticc::CompareRole::Compare1);
    assert(s.ApplyLayout(
        fasticc::CompareLayout::TwoVertical,
        {fasticc::CompareRole::Original,fasticc::CompareRole::Compare1,fasticc::CompareRole::Compare2,fasticc::CompareRole::Compare3}));

    fasticc::ImageLoadSource file;
    file.kind=fasticc::ImageLoadSourceKind::File;
    file.path=L"a.jpg";
    file.displayName=L"A";
    fasticc::FileIdentityRecord identity{};
    identity.valid=true;
    identity.fileSize=1234u;
    identity.hasStableFileId=true;
    identity.volumeSerialNumber=7u;
    identity.fileIndex=11u;
    s.CommitPaneSource(0u,{},file,identity);
    assert(s.PanePath()[0]==L"a.jpg");
    assert(s.PaneDisplayName()[0]==L"A");
    assert(s.PaneFileBytesKnown()[0] && s.PaneFileBytes()[0]==1234u);

    auto qualityProxy=std::make_shared<fasticc::DecodedImage>();
    qualityProxy->displayProxy=true;
    qualityProxy->srgbPixels.resize(64u);
    s.CommitPaneSource(0u,qualityProxy,file,identity);
    assert(s.QualityIntent()[0]==fasticc::CompareQualityIntent::NativePreferred);
    assert(s.UpgradeState()[0]==fasticc::CompareUpgradeState::Idle);
    s.StoreSessionImage(file.path,qualityProxy,identity);
    const auto cachedProxy=s.LookupSessionImage(file.path,identity,false);
    assert(cachedProxy.image==qualityProxy && !cachedProxy.native);
    auto qualityNative=std::make_shared<fasticc::DecodedImage>();
    qualityNative->srgbPixels.resize(256u);
    s.StoreSessionImage(file.path,qualityNative,identity);
    const auto cachedNative=s.LookupSessionImage(file.path,identity,true);
    assert(cachedNative.image==qualityNative && cachedNative.native);
    assert(s.SessionNativeCount()==1u);
    // The Viewer CPU owner can retain the same Native payload when Compare is
    // entered from the current image.  Its owner-local pointer query must let
    // the Compare usage sample exclude that payload without a global tracker.
    assert(s.SessionCacheBytes() == 320u);
    assert(s.SessionCacheBytes([&](const fasticc::DecodedImage* payload) {
        return payload == qualityNative.get();
    }) == 64u);

    auto start=s.BeginLoadRequest(1u,file,fasticc::CompareLoadReason::ManualOpen,L"a.jpg");
    assert(start.generation==1u);
    assert(s.IsLoadGenerationCurrent(1u,start.generation));
    assert(s.CanCommitLoad(1u,start.generation,start.ticket));
    auto pending=s.TakePendingLoad(1u);
    assert(pending && pending->reason==fasticc::CompareLoadReason::ManualOpen);
    assert(!s.PendingSourceByRole()[1]);

    {
        fasticc::CompareSessionRuntime wheel;
        fasticc::ImageLoadSource requested=file;
        requested.path=L"wheel-target.jpg";
        const auto load=wheel.BeginLoadRequest(
            0u,requested,fasticc::CompareLoadReason::ManualOpen,L"wheel-target.jpg");
        assert(wheel.HasCurrentPendingReplacementLoad(0u,load.generation));
        assert(wheel.RecordPendingLoadWheelEvent(0u,load.generation,120,0.25f,0.75f,true));
        // Sync changes affect only subsequent propagation. They do not discard
        // the role-local input being held for this exact target generation.
        wheel.SetSyncOperations(false);
        assert(wheel.RecordPendingLoadWheelEvent(0u,load.generation,-120,0.8f,0.2f,false));
        fasticc::ImageLoadSource wrongSource=requested;
        wrongSource.path=L"other.jpg";
        assert(wheel.TakePendingLoadWheelEvents(0u,load.generation,wrongSource).empty());
        const auto events=wheel.TakePendingLoadWheelEvents(0u,load.generation,requested);
        assert(events.size()==2u);
        assert(events[0].wheelDelta==120 && events[0].targetHadImage);
        assert(events[1].wheelDelta==-120 && !events[1].targetHadImage);
        assert(wheel.TakePendingLoadWheelEvents(0u,load.generation,requested).empty());

        const auto superseded=wheel.BeginLoadRequest(
            0u,requested,fasticc::CompareLoadReason::ManualOpen,L"wheel-target.jpg");
        assert(wheel.RecordPendingLoadWheelEvent(0u,superseded.generation,120,0.5f,0.5f,true));
        const auto latest=wheel.BeginLoadRequest(
            0u,file,fasticc::CompareLoadReason::ManualOpen,L"a.jpg");
        assert(!wheel.HasCurrentPendingReplacementLoad(0u,superseded.generation));
        assert(!wheel.RecordPendingLoadWheelEvent(0u,superseded.generation,120,0.5f,0.5f,true));
        assert(wheel.TakePendingLoadWheelEvents(0u,latest.generation,file).empty());

        const auto bounded=wheel.BeginLoadRequest(
            1u,requested,fasticc::CompareLoadReason::ManualOpen,L"wheel-target.jpg");
        for(std::int32_t i=0;i<300;++i) {
            assert(wheel.RecordPendingLoadWheelEvent(1u,bounded.generation,i,0.5f,0.5f,false));
        }
        const auto boundedEvents=wheel.TakePendingLoadWheelEvents(1u,bounded.generation,requested);
        assert(boundedEvents.size()==256u);
        assert(boundedEvents.front().wheelDelta==44 && boundedEvents.back().wheelDelta==299);

        const auto fitPending=wheel.BeginLoadRequest(
            2u,requested,fasticc::CompareLoadReason::ManualOpen,L"wheel-target.jpg");
        assert(wheel.RecordPendingLoadWheelEvent(2u,fitPending.generation,120,0.5f,0.5f,false));
        wheel.ApplyFitActualView(2u,1.0f,false);
        assert(wheel.TakePendingLoadWheelEvents(2u,fitPending.generation,requested).empty());

        const auto cancelled=wheel.BeginLoadRequest(
            3u,requested,fasticc::CompareLoadReason::ManualOpen,L"wheel-target.jpg");
        assert(wheel.RecordPendingLoadWheelEvent(3u,cancelled.generation,120,0.5f,0.5f,false));
        wheel.InvalidateLoad(3u);
        assert(!wheel.HasCurrentPendingReplacementLoad(3u,cancelled.generation));
        assert(wheel.TakePendingLoadWheelEvents(3u,cancelled.generation,requested).empty());

        const auto proof=wheel.BeginLoadRequest(
            3u,requested,fasticc::CompareLoadReason::CmykProof,L"wheel-target.jpg");
        assert(!wheel.HasCurrentPendingReplacementLoad(3u,proof.generation));
        assert(!wheel.RecordPendingLoadWheelEvent(3u,proof.generation,120,0.5f,0.5f,false));
    }

    {
        fasticc::CompareSessionRuntime navigation;
        navigation.CommitPaneSource(0u,qualityProxy,file,identity);
        navigation.SetFailedNavigationPath(0u,L"unreadable.jpg");
        assert(navigation.PanePath()[0]==L"a.jpg");
        const auto next=navigation.BeginLoadRequest(0u,file,fasticc::CompareLoadReason::Navigation,L"a.jpg");
        assert(navigation.FailedNavigationPath(0u)==L"unreadable.jpg");
        navigation.CommitPaneSource(0u,qualityProxy,file,identity);
        assert(navigation.FailedNavigationPath(0u).empty());
        const auto upgrade=navigation.BeginUpgradeRequest(0u,L"a.jpg");
        const auto proof=navigation.BeginLoadRequest(0u,file,fasticc::CompareLoadReason::CmykProof,L"a.jpg");
        assert(!navigation.CanCommitLoad(0u,next.generation,next.ticket));
        assert(navigation.CanCommitLoad(0u,proof.generation,proof.ticket));
        assert(navigation.CanCommitUpgrade(0u,upgrade.generation,upgrade.ticket));
        assert(navigation.PaneImage()[0]==qualityProxy);
    }

    s.SetPaneView(0u,2.0f,0.25f,0.75f);
    s.SetPaneView(1u,1.5f,0.2f,0.8f);
    s.CommitPaneImage(1u,std::make_shared<fasticc::DecodedImage>());
    std::array<std::size_t,4> visible{0u,1u,2u,3u};
    s.SetSyncOperations(true);
    s.ApplyPan(0u,0.4f,0.6f,visible,2u);
    assert(s.CenterU()[0]==0.4f && s.CenterV()[0]==0.6f);
    assert(s.CenterU()[1]==0.4f && s.CenterV()[1]==0.6f);
    s.ApplyZoom(0u,3.0f,0.45f,0.55f,2.0f,visible,2u);
    assert(s.ZoomFactor()[0]==3.0f);
    assert(s.ZoomFactor()[1]==3.0f);
    assert(s.CenterU()[1]==0.45f && s.CenterV()[1]==0.55f);

    s.ApplyFitActualView(0u,2.0f,true);
    assert(s.QualityIntent()[0]==fasticc::CompareQualityIntent::NativeRequired);
    auto upgrade=s.BeginUpgradeRequest(0u,L"a.jpg");
    assert(upgrade.generation==1u);
    assert(s.UpgradeState()[0]==fasticc::CompareUpgradeState::Queued);
    assert(s.CanCommitUpgrade(0u,upgrade.generation,upgrade.ticket));
    s.ApplyZoom(0u,3.5f,0.5f,0.5f,1.0f,visible,2u);
    assert(s.QualityIntent()[0]==fasticc::CompareQualityIntent::NativeRequired);
    s.InvalidateUpgrade(0u);
    assert(!s.CanCommitUpgrade(0u,upgrade.generation,upgrade.ticket));
    assert(s.QualityIntent()[0]==fasticc::CompareQualityIntent::NativeRequired);

    {
        fasticc::CompareSessionRuntime delivery;
        const auto failed=delivery.BeginUpgradeRequest(0u,L"delivery.jpg");
        delivery.SetActualSizePending(0u,true);
        assert(!delivery.HasUpgradeDeliveryFailure());
        assert(delivery.RecordUpgradeDeliveryFailure(0u,failed.ticket));
        assert(delivery.HasUpgradeDeliveryFailure());
        assert(delivery.SettleUpgradeDeliveryFailure(0u));
        assert(!delivery.HasUpgradeDeliveryFailure());
        assert(delivery.UpgradeState()[0]==fasticc::CompareUpgradeState::Failed &&
               !delivery.ActualSizePending()[0]);
        assert(!delivery.SettleUpgradeDeliveryFailure(0u));
    }

    // A role swap cancels old tickets without discarding the per-pane Native /
    // 1:1 request. The request follows the business state into its new slot.
    {
        fasticc::CompareSessionRuntime swap;
        fasticc::ImageLoadSource firstSource;
        firstSource.kind=fasticc::ImageLoadSourceKind::File;
        firstSource.path=L"first.jpg";
        fasticc::ImageLoadSource secondSource;
        secondSource.kind=fasticc::ImageLoadSourceKind::File;
        secondSource.path=L"second.jpg";
        fasticc::FileIdentityRecord firstIdentity{};
        firstIdentity.valid=true; firstIdentity.fileSize=10u;
        firstIdentity.hasStableFileId=true; firstIdentity.volumeSerialNumber=1u;
        firstIdentity.fileIndex=1u;
        fasticc::FileIdentityRecord secondIdentity=firstIdentity;
        secondIdentity.fileIndex=2u;
        swap.CommitPaneSource(0u,std::make_shared<fasticc::DecodedImage>(),firstSource,firstIdentity);
        swap.CommitPaneSource(1u,std::make_shared<fasticc::DecodedImage>(),secondSource,secondIdentity);
        swap.SetQualityIntent(0u,fasticc::CompareQualityIntent::NativeRequired);
        swap.SetQualityIntent(1u,fasticc::CompareQualityIntent::NativePreferred);
        swap.SetActualSizePending(0u,true);
        swap.SetActualSizePending(1u,false);
        const auto oldUpgrade=swap.BeginUpgradeRequest(0u,L"first.jpg");
        swap.SetUpgradeState(0u,fasticc::CompareUpgradeState::Decoding);
        swap.InvalidateLoadAndUpgradeForSwap(0u);
        swap.InvalidateLoadAndUpgradeForSwap(1u);
        swap.SwapPaneBusinessState(0u,1u);
        assert(!swap.CanCommitUpgrade(0u,oldUpgrade.generation,oldUpgrade.ticket));
        assert(swap.PanePath()[0]==L"second.jpg" && swap.PanePath()[1]==L"first.jpg");
        assert(swap.QualityIntent()[0]==fasticc::CompareQualityIntent::NativePreferred &&
               swap.QualityIntent()[1]==fasticc::CompareQualityIntent::NativeRequired);
        assert(!swap.ActualSizePending()[0] && swap.ActualSizePending()[1]);
        assert(swap.UpgradeState()[0]==fasticc::CompareUpgradeState::Idle &&
               swap.UpgradeState()[1]==fasticc::CompareUpgradeState::Idle);
    }

    const auto snapshot=s.SnapshotPane(0u);
    assert(snapshot.path==L"a.jpg" && snapshot.fileBytes==1234u);

    s.SetPrefixRule(L"family");
    assert(s.PrefixRuleActive() && s.PrefixRuleBase()==L"family");
    s.MarkPendingPrefixAfterFolderScan();
    assert(s.PendingPrefixAfterFolderScan());
    s.ClearPendingPrefixAfterFolderScan();
    assert(!s.PendingPrefixAfterFolderScan());
    s.ClearPrefixRule();
    assert(!s.PrefixRuleActive() && s.PrefixRuleBase().empty());

    auto owner=std::make_shared<fasticc::DecodedImage>();
    std::array<std::wstring,3> recallPaths{L"b.jpg",L"c.jpg",L"d.jpg"};
    std::array<fasticc::FileIdentityRecord,3> recallIds{};
    s.CommitDirectRecall(owner,L"a.jpg",identity,recallPaths,recallIds,
        fasticc::CompareLayout::ThreeColumns,
        {fasticc::CompareRole::Compare2,fasticc::CompareRole::Compare1,fasticc::CompareRole::Compare3});
    const auto recall=s.SnapshotDirectRecall();
    assert(recall.valid && recall.ownerImage==owner && recall.ownerPath==L"a.jpg");
    assert(recall.paths[1]==L"c.jpg" && recall.layout==fasticc::CompareLayout::ThreeColumns);
    s.ClearDirectRecall();
    assert(!s.SnapshotDirectRecall().valid);

    auto proxy=std::make_shared<fasticc::DecodedImage>();
    proxy->displayProxy=true;
    s.CommitPaneImage(2u,proxy);
    assert(s.CaptureInteractiveProxyFromPane(2u));
    assert(s.InteractiveProxyImage()[2u]==proxy);
    s.SwapInteractiveProxyImages(2u,3u);
    assert(s.InteractiveProxyImage()[3u]==proxy);
    s.ClearInteractiveProxyImage(3u);
    assert(!s.InteractiveProxyImage()[3u]);

    s.ClearPaneBusinessState(0u);
    assert(s.PanePath()[0].empty());

    s.ConfigureCandidatePool({L"a.jpg",L"b.jpg",L"c.jpg"});
    assert(s.SwapCandidates(L"a.jpg",L"C.JPG"));
    const auto swapped=s.VisibleCandidates();
    assert(swapped.size()==3u && swapped[0]==L"c.jpg" && swapped[1]==L"b.jpg" && swapped[2]==L"a.jpg");
    assert(!s.SwapCandidates(L"a.jpg",L"a.jpg"));
    assert(!s.SwapCandidates(L"a.jpg",L"missing.jpg"));

    {
        fasticc::CompareSessionRuntime candidateLimit;
        std::vector<std::wstring> paths;
        paths.reserve(fasticc::CompareSessionRuntime::kCandidatePoolLimit);
        for (std::size_t index = 0u; index < fasticc::CompareSessionRuntime::kCandidatePoolLimit; ++index) {
            paths.push_back(L"candidate-" + std::to_wstring(index) + L".jpg");
        }
        candidateLimit.ConfigureCandidatePool(paths);
        assert(candidateLimit.CandidatePool().size() == 64u);
        assert(candidateLimit.VisibleCandidates().size() == 64u);
        assert(candidateLimit.RestoreOrAppendCandidate(paths.front()));
        assert(candidateLimit.RestoreOrAppendCandidate(L"CANDIDATE-0.JPG"));
        assert(candidateLimit.CandidatePool().size() == 64u);
        assert(!candidateLimit.AppendCandidate(L"candidate-64.jpg"));
        assert(candidateLimit.CandidatePool().size() == 64u);
        candidateLimit.ClearCandidatePool();
        assert(candidateLimit.CandidatePool().empty());
        assert(candidateLimit.VisibleCandidates().empty());
    }

    {
        fasticc::CompareSessionRuntime runtime;
        auto img = std::make_shared<fasticc::DecodedImage>();
        img->width = 4096u; img->height = 4096u;
        fasticc::ImageLoadSource srcA;
        srcA.kind = fasticc::ImageLoadSourceKind::File;
        srcA.path = L"a.jpg";
        fasticc::ImageLoadSource srcB;
        srcB.kind = fasticc::ImageLoadSourceKind::File;
        srcB.path = L"b.jpg";
        fasticc::ImageLoadSource srcC;
        srcC.kind = fasticc::ImageLoadSourceKind::File;
        srcC.path = L"c.jpg";
        runtime.SetSyncOperations(true);
        runtime.CommitLoadedPane(3u, img, srcA, fasticc::FileIdentityRecord{});
        runtime.CommitLoadedPane(0u, img, srcB, fasticc::FileIdentityRecord{});
        const std::array<std::size_t, 4> threeVisible{3u, 0u, 1u, 2u};
        runtime.ApplyZoom(3u, 2.5f, 0.35f, 0.45f, 2.5f, threeVisible, 3u);
        runtime.CommitLoadedPane(1u, img, srcC, fasticc::FileIdentityRecord{});
        assert(runtime.SyncPaneViewFromPeer(1u, threeVisible, 3u, 3u));
        assert(std::fabs(runtime.ZoomFactor()[1u] - 2.5f) < 0.001f);
        assert(std::fabs(runtime.CenterU()[1u] - 0.35f) < 0.001f);
        assert(std::fabs(runtime.CenterV()[1u] - 0.45f) < 0.001f);

        runtime.SetSyncOperations(false);
        assert(runtime.ApplyLayout(fasticc::CompareLayout::SingleFlip,
            {fasticc::CompareRole::Original, fasticc::CompareRole::Compare1,
             fasticc::CompareRole::Compare2, fasticc::CompareRole::Compare3}));
        const std::array<std::size_t, 4> singleVisible{3u, 0u, 1u, 2u};
        runtime.ApplyZoom(3u, 3.25f, 0.25f, 0.75f, 3.25f, singleVisible, 1u);
        for (std::size_t slot = 0u; slot < 4u; ++slot) {
            assert(std::fabs(runtime.ZoomFactor()[slot] - 3.25f) < 0.001f);
            assert(std::fabs(runtime.CenterU()[slot] - 0.25f) < 0.001f);
            assert(std::fabs(runtime.CenterV()[slot] - 0.75f) < 0.001f);
        }
        assert(runtime.SetSingleFlipFrontRole(fasticc::CompareRole::Compare2));
        assert(runtime.RoleOrder()[0] == fasticc::CompareRole::Compare2);
    }
    {
        fasticc::CompareSessionRuntime runtime;
        using Role=fasticc::CompareRole;
        fasticc::ImageLoadSource b,c;
        b.kind=c.kind=fasticc::ImageLoadSourceKind::File;
        b.path=L"b.jpg"; c.path=L"c.jpg";
        runtime.SetFollowNavigation(true);
        runtime.BeginFamilyNavigationPlan(L"a.jpg",0u,{b,std::nullopt,std::nullopt});
        auto next=runtime.BeginNextFamilyFollower();
        assert(next && next->first==Role::Compare1 && next->second.path==b.path);
        assert(!runtime.ReplaceInFlightFamilyFollower(Role::Compare2,c));
        assert(runtime.ReplaceInFlightFamilyFollower(Role::Compare1,c));
        assert(runtime.FamilyNavigationPlan().followers[0]->path==c.path);
        assert(runtime.CompleteFamilyFollower(Role::Compare1));
        assert(!runtime.BeginNextFamilyFollower());
        runtime.BeginFamilyNavigationPlan(L"new/a.jpg",0u,{},fasticc::CompareLoadReason::ManualOpen,L"old/a.jpg",true);
        assert(!runtime.BeginNextFamilyFollower() && runtime.FamilyNavigationPlan().needsCandidateScan);
        assert(runtime.SetFamilyNavigationCandidates({b.path,c.path},{b,c,std::nullopt}));
        assert(!runtime.SetFamilyNavigationCandidates({},{}));
        next=runtime.BeginNextFamilyFollower(1u);
        assert(next && next->first==Role::Compare2);
        assert(runtime.CompleteFamilyFollower(Role::Compare2));
        next=runtime.BeginNextFamilyFollower();
        assert(next && next->first==Role::Compare1);
        assert(runtime.CompleteFamilyFollower(Role::Compare1));
        assert(!runtime.BeginNextFamilyFollower());
        runtime.SetRoleFixed(Role::Compare2,true);
        assert(runtime.RoleFixed(Role::Compare2) && !runtime.RoleFixed(Role::Original));
        runtime.ResetFixedRoles();
        assert(!runtime.RoleFixed(Role::Compare2));
    }
    TestCompareAsyncRuntime();
    return 0;
}
