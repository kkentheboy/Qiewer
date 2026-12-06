#include "image_load_runtime.h"
#include <cassert>

static fasticc::DecodeRequest MakeUpgradeRequest(
    std::uint64_t generation, std::uint64_t epoch, std::uint64_t contentRevision,
    const fasticc::UiAsyncTicket& ticket) {
    fasticc::DecodeRequest request;
    request.generation = generation;
    request.path = L"a.jpg";
    request.monitorProfilePath = L"profile.icc";
    request.maximumEdge = 2048u;
    request.upgradeEpoch = epoch;
    request.contentRevision = contentRevision;
    request.fitViewportWidth = 1280u;
    request.fitViewportHeight = 720u;
    request.viewportQualityUpgrade = true;
    request.ticket = ticket;
    return request;
}

static void TestUpgradeSnapshotAcrossHandoff() {
    fasticc::ImageLoadRuntime runtime;
    const auto generation = runtime.AdvanceGeneration();
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"a.jpg");
    const auto request = MakeUpgradeRequest(
        generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
    runtime.QueueLatestUpgrade(request);

    auto candidate = request;
    candidate.ticket = {};
    fasticc::UiAsyncTicket acceptedTicket;
    assert(runtime.HasReusableUpgrade(candidate, &acceptedTicket)); // queued
    assert(acceptedTicket.generation == ticket.generation &&
        acceptedTicket.sourceIdentity == ticket.sourceIdentity);

    fasticc::DecodeRequest running;
    assert(runtime.WaitTakeLatestUpgrade(running));
    assert(runtime.HasReusableUpgrade(candidate, &acceptedTicket)); // running

    // The runtime has no separate UI-handoff state: the same accepted snapshot
    // remains live until its exact terminal is delivered or retired.
    assert(runtime.HasReusableUpgrade(candidate, &acceptedTicket)); // awaiting UI
    runtime.RetireUpgradeRequest(ticket);
    assert(!runtime.HasReusableUpgrade(candidate));
}

static void TestUpgradeDecodeIdentity() {
    fasticc::ImageLoadRuntime runtime;
    const auto generation = runtime.AdvanceGeneration();
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"a.jpg");
    const auto base = MakeUpgradeRequest(
        generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
    runtime.QueueLatestUpgrade(base);

    const auto expectMismatch = [&](auto change) {
        auto candidate = base;
        candidate.ticket = {};
        change(candidate);
        assert(!runtime.HasReusableUpgrade(candidate));
    };
    expectMismatch([](auto& request) { ++request.generation; });
    expectMismatch([](auto& request) { request.path = L"b.jpg"; });
    expectMismatch([](auto& request) { request.monitorProfilePath = L"other.icc"; });
    expectMismatch([](auto& request) { ++request.maximumEdge; });
    expectMismatch([](auto& request) { ++request.fitViewportWidth; });
    expectMismatch([](auto& request) { ++request.fitViewportHeight; });
    expectMismatch([](auto& request) { ++request.contentRevision; });
    expectMismatch([](auto& request) { request.sequenceProxy = true; });
    expectMismatch([](auto& request) { request.foregroundPreview = true; });
    expectMismatch([](auto& request) { request.fastBrowsePreview = true; });
    expectMismatch([](auto& request) { request.viewportQualityUpgrade = false; });
    expectMismatch([](auto& request) { ++request.upgradeEpoch; });
}

static void TestIdleDetailReuseAndPromotion() {
    fasticc::ImageLoadRuntime runtime;
    const auto generation = runtime.AdvanceGeneration();
    fasticc::UiAsyncGate gate;
    const auto ticket = gate.Begin(L"a.jpg");
    auto idleRequest = MakeUpgradeRequest(
        generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
    idleRequest.idleDetailCache = true;
    runtime.QueueLatestUpgrade(idleRequest);

    auto explicitRequest = idleRequest;
    explicitRequest.idleDetailCache = false;
    explicitRequest.ticket = {};
    fasticc::UiAsyncTicket acceptedTicket;
    assert(runtime.HasReusableUpgrade(explicitRequest, &acceptedTicket));
    assert(acceptedTicket.generation == ticket.generation);
    assert(runtime.PromoteUpgradeToInteractive(acceptedTicket));
    assert(runtime.IsUpgradeInteractive(ticket));
}

static void TestUpgradeRetirementAndRetry() {
    fasticc::ImageLoadRuntime runtime;
    const auto generation = runtime.AdvanceGeneration();
    fasticc::UiAsyncGate gate;

    const auto firstTicket = gate.Begin(L"a.jpg");
    auto firstRequest = MakeUpgradeRequest(
        generation, runtime.CurrentUpgradeEpoch(), 17u, firstTicket);
    runtime.QueueLatestUpgrade(firstRequest);
    fasticc::DecodeRequest completed;
    assert(runtime.WaitTakeLatestUpgrade(completed));
    runtime.RetireUpgradeRequest(firstTicket); // failed or undelivered terminal
    assert(!runtime.HasReusableUpgrade(firstRequest));

    const auto secondTicket = gate.Begin(L"a.jpg");
    auto secondRequest = MakeUpgradeRequest(
        generation, runtime.CurrentUpgradeEpoch(), 17u, secondTicket);
    runtime.QueueLatestUpgrade(secondRequest);
    assert(runtime.PromoteUpgradeToInteractive(secondTicket));
    runtime.RetireUpgradeRequest(firstTicket); // old terminal cannot retire new work
    fasticc::UiAsyncTicket acceptedTicket;
    assert(runtime.HasReusableUpgrade(secondRequest, &acceptedTicket));
    assert(acceptedTicket.generation == secondTicket.generation);
    assert(runtime.IsUpgradeInteractive(secondTicket));

    runtime.RetireUpgradeRequest(secondTicket);
    assert(!runtime.HasReusableUpgrade(secondRequest));
    assert(!runtime.IsUpgradeInteractive(secondTicket));

    const auto retryTicket = gate.Begin(L"a.jpg");
    auto retryRequest = MakeUpgradeRequest(
        generation, runtime.CurrentUpgradeEpoch(), 17u, retryTicket);
    runtime.QueueLatestUpgrade(retryRequest);
    assert(runtime.HasReusableUpgrade(retryRequest));

    assert(runtime.PromoteUpgradeToInteractive(retryTicket));
    runtime.CancelQueuedUpgrade();
    assert(!runtime.HasReusableUpgrade(retryRequest));
    assert(!runtime.IsUpgradeInteractive(retryTicket));
}

static void TestUpgradeCurrentnessAndCancellation() {
    {
        fasticc::ImageLoadRuntime runtime;
        const auto generation = runtime.AdvanceGeneration();
        fasticc::UiAsyncGate gate;
        const auto ticket = gate.Begin(L"a.jpg");
        const auto request = MakeUpgradeRequest(
            generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
        runtime.QueueLatestUpgrade(request);
        runtime.AdvanceUpgradeEpoch();
        assert(!runtime.HasReusableUpgrade(request));
    }
    {
        fasticc::ImageLoadRuntime runtime;
        const auto generation = runtime.AdvanceGeneration();
        fasticc::UiAsyncGate gate;
        const auto ticket = gate.Begin(L"a.jpg");
        const auto request = MakeUpgradeRequest(
            generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
        runtime.QueueLatestUpgrade(request);
        runtime.AdvanceGeneration();
        assert(!runtime.HasReusableUpgrade(request));
    }
    {
        fasticc::ImageLoadRuntime runtime;
        const auto generation = runtime.AdvanceGeneration();
        fasticc::UiAsyncGate gate;
        const auto ticket = gate.Begin(L"a.jpg");
        const auto request = MakeUpgradeRequest(
            generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
        runtime.QueueLatestUpgrade(request);
        gate.Cancel();
        assert(!runtime.HasReusableUpgrade(request));
        runtime.RetireUpgradeRequest(ticket); // cancelled tickets remain retireable
        assert(!runtime.HasReusableUpgrade(request));
    }
    {
        fasticc::ImageLoadRuntime runtime;
        const auto generation = runtime.AdvanceGeneration();
        fasticc::UiAsyncGate gate;
        const auto ticket = gate.Begin(L"a.jpg");
        const auto request = MakeUpgradeRequest(
            generation, runtime.CurrentUpgradeEpoch(), 17u, ticket);
        runtime.QueueLatestUpgrade(request);
        assert(runtime.PromoteUpgradeToInteractive(ticket));
        runtime.RequestUpgradeWorkerStop();
        assert(!runtime.HasReusableUpgrade(request));
        assert(!runtime.IsUpgradeInteractive(ticket));
    }
}

int main() {
    TestUpgradeSnapshotAcrossHandoff();
    TestUpgradeDecodeIdentity();
    TestIdleDetailReuseAndPromotion();
    TestUpgradeRetirementAndRetry();
    TestUpgradeCurrentnessAndCancellation();

    fasticc::ImageLoadRuntime runtime;
    assert(runtime.CurrentGeneration() == 0u);
    assert(runtime.CurrentUpgradeEpoch() == 1u);

    const auto generation = runtime.AdvanceGeneration();
    assert(generation == 1u && runtime.IsCurrentGeneration(generation));
    runtime.SetForegroundActive(true);
    assert(runtime.IsForegroundActive());

    constexpr std::uint64_t contentRevision = 17u;
    fasticc::DecodeRequest foreground;
    foreground.generation = generation;
    foreground.contentRevision = contentRevision;
    foreground.path = L"a.jpg";
    runtime.QueueLatestForeground(std::move(foreground));
    fasticc::DecodeRequest taken;
    assert(runtime.WaitTakeForeground(taken, [](const fasticc::DecodeRequest&) { return true; }));
    assert(taken.path == L"a.jpg" && taken.contentRevision == contentRevision);

    runtime.SchedulePendingFullUpgrade(L"a.jpg", generation, 2048u, contentRevision);
    assert(runtime.HasPendingFullUpgrade());
    const auto pendingUpgrade = runtime.TakePendingFullUpgrade();
    assert(pendingUpgrade.path == L"a.jpg" && pendingUpgrade.generation == generation &&
        pendingUpgrade.maximumEdge == 2048u && pendingUpgrade.contentRevision == contentRevision &&
        !runtime.HasPendingFullUpgrade());

    runtime.SetRawActualSizeUpgrade(L"a.jpg", generation);
    assert(runtime.RawActualSizeUpgradePath() == L"a.jpg");
    assert(runtime.RawActualSizeUpgradeGeneration() == generation);
    runtime.ClearRawActualSizeUpgrade();
    assert(runtime.RawActualSizeUpgradePath().empty());

    const auto upgradeEpoch = runtime.AdvanceUpgradeEpoch();
    assert(upgradeEpoch == 2u);
    runtime.PrepareUpgradeWorker();
    fasticc::DecodeRequest upgrade;
    upgrade.generation = generation;
    upgrade.path = L"a.jpg";
    upgrade.upgradeEpoch = upgradeEpoch;
    upgrade.contentRevision = contentRevision;
    runtime.QueueLatestUpgrade(std::move(upgrade));
    fasticc::DecodeRequest takenUpgrade;
    assert(runtime.WaitTakeLatestUpgrade(takenUpgrade));
    assert(takenUpgrade.upgradeEpoch == upgradeEpoch &&
        takenUpgrade.contentRevision == contentRevision);

    runtime.CancelForegroundForCurrentGeneration();
    assert(!runtime.IsForegroundActive());
}
