#include "temporary_group_runtime.h"
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <atomic>
#include <thread>
#include <windows.h>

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

    namespace fs = std::filesystem;
    const fs::path storeRoot = fs::current_path() / L"temporary_group_store_runtime_test";
    std::error_code error;
    fs::remove_all(storeRoot, error);
    fs::create_directories(storeRoot, error);
    Check(!error, "temporary group store fixture directory should be created");

    fasticc::TemporaryGroupStoreOptions storeOptions;
    storeOptions.statePath = (storeRoot / L"temporary_group.dat").wstring();
    storeOptions.mutexName = L"Local\\Qiewer.TemporaryGroupStoreTest." +
        std::to_wstring(GetCurrentProcessId());
    const auto missing = fasticc::LoadTemporaryGroupStateResult(storeOptions);
    Check(missing.status == fasticc::TemporaryGroupLoadStatus::NotFound,
          "missing temporary group must be typed as NotFound");

    fasticc::TemporaryGroupState updated;
    Check(fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& state) {
        state.open = true;
        state.paths = {L"first"};
    }, updated, storeOptions), "NotFound store must allow first mutation");
    Check(updated.revision == 1u && updated.paths.size() == 1u,
          "first mutation must publish a revisioned group");
    const auto loaded = fasticc::LoadTemporaryGroupStateResult(storeOptions);
    Check(loaded.status == fasticc::TemporaryGroupLoadStatus::Loaded &&
        loaded.state.revision == 1u && loaded.state.paths == std::vector<std::wstring>{L"first"},
        "healthy store must load as Loaded");

    // A valid empty group is different from a failed read and remains writable.
    Check(fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& state) {
        state.paths.clear();
        state.open = false;
    }, updated, storeOptions), "Loaded store must allow clearing to a valid empty group");
    const auto validEmpty = fasticc::LoadTemporaryGroupStateResult(storeOptions);
    Check(validEmpty.status == fasticc::TemporaryGroupLoadStatus::Loaded &&
        validEmpty.state.paths.empty() && validEmpty.state.revision == 2u,
        "valid empty group must remain Loaded");

    const fs::path corruptPath = storeRoot / L"corrupt.dat";
    {
        std::ofstream corrupt(corruptPath, std::ios::binary);
        corrupt << "QIEWER_TEMP_GROUP_V1\nrevision=bad\nopen=1\ncollapsed=0\n";
    }
    fasticc::TemporaryGroupStoreOptions corruptOptions = storeOptions;
    corruptOptions.statePath = corruptPath.wstring();
    corruptOptions.mutexName += L".corrupt";
    const auto corruptLoad = fasticc::LoadTemporaryGroupStateResult(corruptOptions);
    Check(corruptLoad.status == fasticc::TemporaryGroupLoadStatus::Corrupt,
          "malformed known-version store must be Corrupt");
    fasticc::TemporaryGroupState rejectedUpdate;
    Check(!fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& state) {
        state.paths = {L"must-not-publish"};
    }, rejectedUpdate, corruptOptions),
          "Corrupt store must reject mutation");
    std::ifstream corruptAfter(corruptPath, std::ios::binary);
    const std::string corruptBytes((std::istreambuf_iterator<char>(corruptAfter)),
        std::istreambuf_iterator<char>());
    corruptAfter.close();
    Check(corruptBytes.find("revision=bad") != std::string::npos,
          "rejected corrupt mutation must preserve the original file");

    const fs::path unsupportedPath = storeRoot / L"unsupported.dat";
    {
        std::ofstream unsupported(unsupportedPath, std::ios::binary);
        unsupported << "QIEWER_TEMP_GROUP_V2\nrevision=1\nopen=0\ncollapsed=0\n";
    }
    fasticc::TemporaryGroupStoreOptions unsupportedOptions = storeOptions;
    unsupportedOptions.statePath = unsupportedPath.wstring();
    unsupportedOptions.mutexName += L".unsupported";
    Check(fasticc::LoadTemporaryGroupStateResult(unsupportedOptions).status ==
        fasticc::TemporaryGroupLoadStatus::Unsupported,
        "future temporary group version must be Unsupported");
    Check(!fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState&) {}, rejectedUpdate,
        unsupportedOptions), "Unsupported store must reject mutation");

    std::atomic<bool> mutexHolderReady{false};
    std::atomic<bool> mutexHolderAcquired{false};
    std::atomic<bool> mutexHolderRelease{false};
    std::thread mutexHolder([&] {
        HANDLE handle = CreateMutexW(nullptr, FALSE, storeOptions.mutexName.c_str());
        const bool acquired = handle && WaitForSingleObject(handle, 0u) == WAIT_OBJECT_0;
        mutexHolderAcquired.store(acquired, std::memory_order_release);
        mutexHolderReady.store(true, std::memory_order_release);
        if (acquired) {
            while (!mutexHolderRelease.load(std::memory_order_acquire)) Sleep(1u);
            ReleaseMutex(handle);
        }
        if (handle) CloseHandle(handle);
    });
    while (!mutexHolderReady.load(std::memory_order_acquire)) Sleep(1u);
    const bool holderAcquired = mutexHolderAcquired.load(std::memory_order_acquire);
    const bool busy = holderAcquired &&
        fasticc::LoadTemporaryGroupStateResult(storeOptions).status ==
            fasticc::TemporaryGroupLoadStatus::Busy;
    mutexHolderRelease.store(true, std::memory_order_release);
    mutexHolder.join();
    Check(holderAcquired, "fixture mutex must be held for Busy test");
    Check(busy, "held fixture mutex must be Busy");

    fasticc::TemporaryGroupStoreOptions readErrorOptions = storeOptions;
    const fs::path directoryPath = storeRoot / L"read_error_directory";
    fs::create_directories(directoryPath, error);
    readErrorOptions.statePath = directoryPath.wstring();
    readErrorOptions.mutexName += L".read-error";
    Check(fasticc::LoadTemporaryGroupStateResult(readErrorOptions).status ==
        fasticc::TemporaryGroupLoadStatus::ReadError,
        "unreadable fixture path must be ReadError");

    // Sequential updates through the same injected store emulate two instances
    // and must reload the newest state under the cross-process lock.
    Check(fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& state) {
        state.paths.push_back(L"second");
    }, updated, storeOptions), "first instance mutation should succeed");
    Check(fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& state) {
        state.paths.push_back(L"third");
    }, updated, storeOptions), "second instance mutation should merge");
    const auto merged = fasticc::LoadTemporaryGroupStateResult(storeOptions);
    Check(merged.status == fasticc::TemporaryGroupLoadStatus::Loaded &&
        merged.state.paths == std::vector<std::wstring>{L"second", L"third"},
        "successive instance mutations must not discard each other");

    // Reproduce failed copy + shutdown with a competing destination. A failed
    // no-overwrite copy never grants cleanup authority over that destination.
    const fs::path copySource = storeRoot / L"export-source.bin";
    const fs::path occupied = storeRoot / L"export-occupied.bin";
    const fs::path copied = storeRoot / L"export-success.bin";
    { std::ofstream file(copySource, std::ios::binary); file << "source"; }
    { std::ofstream file(occupied, std::ios::binary); file << "competitor"; }
    const auto readBytes = [](const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    };
    const auto occupiedIdentity = fasticc::QueryFileIdentity(occupied.wstring(), false);
    std::atomic_bool cancelled{true};
    Check(!fasticc::CopyTemporaryGroupFileCancelable(copySource.wstring(), occupied.wstring(), cancelled),
        "shutdown copy to occupied destination must fail");
    Check(readBytes(occupied) == "competitor" && fasticc::SameFileIdentity(occupiedIdentity,
        fasticc::QueryFileIdentity(occupied.wstring(), false)), "failed shutdown copy must preserve competitor object");
    cancelled.store(false);
    Check(fasticc::CopyTemporaryGroupFileCancelable(copySource.wstring(), copied.wstring(), cancelled),
        "normal copy must succeed");
    cancelled.store(true);
    Check(readBytes(copied) == "source", "later cancellation must retain completed output");
    const fs::path cancelledTarget = storeRoot / L"export-cancelled.bin";
    Check(!fasticc::CopyTemporaryGroupFileCancelable(copySource.wstring(), cancelledTarget.wstring(), cancelled),
        "progress cancellation must stop copy");
    Check(!fs::exists(cancelledTarget), "CopyFileEx must remove its own cancelled partial copy");
    fs::remove_all(storeRoot, error);

    std::cout << "PASS: temporary group runtime behavior\n";
    return 0;
}
