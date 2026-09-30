#include "temporary_group_runtime.h"
#include <cstdlib>
#include <iostream>

namespace {
void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return left == right;
}
}

int main() {
    fasticc::TemporaryGroupRuntime runtime;

    fasticc::TemporaryGroupState state;
    state.revision = 7u;
    state.paths = {L"a", L"b", L"c"};
    runtime.CommitState(std::move(state));
    Check(runtime.State().revision == 7u, "temporary group state must be runtime-owned");
    Check(runtime.State().paths.size() == 3u, "temporary group paths must survive state commit");

    runtime.ReplaceFileIdentities({{L"a", {}}, {L"b", {}}});
    Check(runtime.FileIdentities().size() == 2u, "file identities must be replaced atomically");

    const auto availability = runtime.BeginAvailabilityAuthority(L"group");
    Check(runtime.CanCommitAvailability(availability), "availability authority should start current");
    const std::uint64_t firstGeneration = runtime.NextAvailabilityGeneration();
    Check(firstGeneration > 0u, "availability generation must advance");

    fasticc::TemporaryGroupAvailabilityRequest first;
    first.generation = firstGeneration;
    first.revision = 7u;
    first.paths = {L"a"};
    fasticc::TemporaryGroupAvailabilityRequest latest;
    latest.generation = runtime.NextAvailabilityGeneration();
    latest.revision = 8u;
    latest.paths = {L"b"};
    runtime.QueueAvailabilityRequest(std::move(first));
    runtime.QueueAvailabilityRequest(std::move(latest));
    const auto taken = runtime.WaitTakeAvailabilityRequest();
    Check(taken.has_value(), "latest availability request should be available");
    Check(taken->revision == 8u && taken->paths.size() == 1u && taken->paths[0] == L"b",
          "availability queue must be latest-only");

    runtime.SetFallbackImage(L"a", nullptr);
    Check(runtime.FallbackImagesSnapshot().size() == 1u, "fallback image must be runtime-owned");
    runtime.SetSourceFingerprint(L"a", "fp");
    Check(runtime.FindSourceFingerprint(L"a").value_or("") == "fp", "fingerprint should be runtime-owned");
    Check(runtime.MarkThumbnailCacheDirty(L"a", SamePath), "first dirty mark should be accepted");
    Check(!runtime.MarkThumbnailCacheDirty(L"a", SamePath), "duplicate dirty mark must be deduplicated");
    Check(runtime.ThumbnailCacheDirtySnapshot().size() == 1u, "dirty path should be runtime-owned");

    const auto laneA = runtime.BeginThumbnailCacheWrite(L"a", L"a", SamePath);
    Check(laneA.has_value(), "first cache-write lane should be reserved");
    Check(!runtime.ThumbnailCacheWriteAlreadyQueued(*laneA), "first cache write should own a lane");
    Check(runtime.CanCommitThumbnailCacheWrite(laneA->gateIndex, laneA->ticket),
          "first cache-write authority should start current");

    const auto duplicateA = runtime.BeginThumbnailCacheWrite(L"a", L"a", SamePath);
    Check(duplicateA.has_value() && runtime.ThumbnailCacheWriteAlreadyQueued(*duplicateA),
          "same path must be accepted without starting a duplicate writer");
    Check(runtime.ThumbnailCacheWritesInFlightCount() == 1u,
          "duplicate path must not consume a second writer lane");

    const auto laneB = runtime.BeginThumbnailCacheWrite(L"b", L"b", SamePath);
    Check(laneB.has_value() && !runtime.ThumbnailCacheWriteAlreadyQueued(*laneB),
          "second unique path should use the second writer lane");
    Check(runtime.ThumbnailCacheWritesInFlightCount() == 2u, "two writer lanes should be occupied");

    const auto blockedC = runtime.BeginThumbnailCacheWrite(L"c", L"c", SamePath);
    Check(!blockedC.has_value(), "third unique path must wait while both writer lanes are occupied");

    runtime.CancelThumbnailCacheWrite(laneA->gateIndex, L"a", SamePath);
    Check(runtime.ThumbnailCacheWritesInFlightCount() == 1u, "cancel must release its writer lane");
    const auto laneC = runtime.BeginThumbnailCacheWrite(L"c", L"c", SamePath);
    Check(laneC.has_value() && !runtime.ThumbnailCacheWriteAlreadyQueued(*laneC),
          "released writer lane must be reusable");

    runtime.CompleteThumbnailCacheWrite(laneB->gateIndex, L"b", SamePath);
    runtime.CompleteThumbnailCacheWrite(laneC->gateIndex, L"c", SamePath);
    Check(runtime.ThumbnailCacheWritesInFlightCount() == 0u,
          "all completed cache writes must release their lanes");

    runtime.SetWindowAlive(false);
    Check(!runtime.CanCommitAvailability(availability), "dead window must block availability commit");
    Check(!runtime.CanCommitThumbnailCacheWrite(laneB->gateIndex, laneB->ticket),
          "dead window must block cache-write commit");

    fasticc::TemporaryGroupAvailabilityRequest stoppedRequest;
    stoppedRequest.revision = 9u;
    runtime.QueueAvailabilityRequest(std::move(stoppedRequest));
    runtime.RequestAvailabilityWorkerStop();
    Check(!runtime.WaitTakeAvailabilityRequest().has_value(),
          "stopped availability worker must not consume pending work");

    std::cout << "PASS: temporary group runtime behavior\n";
    return 0;
}
