#include "temporary_group_runtime.h"
#include "file_identity.h"
#include "test_hooks.h"
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <atomic>
#include <string>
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

class ScopedEnvironmentVariable final {
public:
    ScopedEnvironmentVariable(const wchar_t* name, const std::wstring& value)
        : name_(name) {
        const DWORD required = GetEnvironmentVariableW(name, nullptr, 0u);
        if (required > 0u) {
            previous_.resize(static_cast<std::size_t>(required));
            const DWORD written = GetEnvironmentVariableW(
                name, previous_.data(), required);
            if (written > 0u) {
                previous_.resize(static_cast<std::size_t>(written));
                hadPrevious_ = true;
            } else {
                previous_.clear();
            }
        }
        SetEnvironmentVariableW(name, value.c_str());
    }

    ~ScopedEnvironmentVariable() {
        SetEnvironmentVariableW(name_.c_str(), hadPrevious_ ? previous_.c_str() : nullptr);
    }

    ScopedEnvironmentVariable(const ScopedEnvironmentVariable&) = delete;
    ScopedEnvironmentVariable& operator=(const ScopedEnvironmentVariable&) = delete;

private:
    std::wstring name_;
    std::wstring previous_;
    bool hadPrevious_ = false;
};

#if defined(QIEWER_ENABLE_TEST_HOOKS)
std::wstring FinalImagePathFromTemporary(const std::wstring& temporaryPath) {
    const std::size_t marker = temporaryPath.find(L".write.");
    return marker == std::wstring::npos ? std::wstring{} : temporaryPath.substr(0u, marker);
}

std::string AsciiPath(const std::filesystem::path& path) {
    const std::wstring wide = path.wstring();
    std::string result;
    result.reserve(wide.size());
    for (const wchar_t value : wide) result.push_back(static_cast<char>(value));
    return result;
}

void WriteFixtureBytes(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    Check(file.good(), "fixture file should open for writing");
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    Check(file.good(), "fixture file should be written");
}
#endif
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

#if defined(QIEWER_ENABLE_TEST_HOOKS)
    // Cache-pair fault fixtures stay under the repository's test_artifacts root.
    // They are intentionally not run against the production LocalAppData cache.
    const fs::path cacheRoot = fs::current_path() / L"test_artifacts" /
        (L"temporary_group_cache_runtime_test_" + std::to_wstring(GetCurrentProcessId()) +
         L"_" + std::to_wstring(GetTickCount64()));
    fs::create_directories(cacheRoot, error);
    Check(!error, "temporary group cache fixture directory should be created");
    ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    ScopedEnvironmentVariable controlledRoot(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", cacheRoot.wstring());

    const auto commitFixture = [](const fs::path& source, const std::string& imageBytes) {
        WriteFixtureBytes(source, "source");
        const std::string fingerprint = fasticc::FileIdentityFingerprintString(
            fasticc::QueryFileIdentity(source.wstring(), false));
        Check(!fingerprint.empty(), "cache source fixture must have a physical identity");
        const std::wstring temporary = fasticc::TemporaryGroupThumbnailCacheTemporaryPath(source.wstring());
        Check(!temporary.empty(), "cache fixture temporary path should be available");
        WriteFixtureBytes(fs::path(temporary), imageBytes);
        Check(fasticc::CommitTemporaryGroupThumbnailCache(
            source.wstring(), fingerprint, temporary), "cache fixture pair should commit");
        return FinalImagePathFromTemporary(temporary);
    };

    // A legacy meta file lacks image_fingerprint. Replacing the image while
    // retaining that meta must be a cache miss, so it can be rebuilt safely.
    const fs::path legacySource = cacheRoot / L"legacy-source.jpg";
    const std::wstring legacyImage = commitFixture(legacySource, "legacy-image");
    const std::wstring legacyMeta = legacyImage + L".meta";
    const std::string legacyFingerprint = fasticc::FileIdentityFingerprintString(
        fasticc::QueryFileIdentity(legacySource.wstring(), false));
    WriteFixtureBytes(fs::path(legacyImage), "replacement-image");
    WriteFixtureBytes(fs::path(legacyMeta),
        "QIEWER_TEMP_THUMB_V1\npath=" + AsciiPath(legacySource) +
        "\nfingerprint=" + legacyFingerprint + "\n");
    std::wstring resolved;
    Check(!fasticc::ResolveTemporaryGroupThumbnailCache(legacySource.wstring(), resolved),
        "legacy meta without image identity must miss after image replacement");

    // A source fingerprint is required even when the image identity is valid.
    const fs::path emptyFingerprintSource = cacheRoot / L"empty-fingerprint-source.jpg";
    const std::wstring emptyFingerprintImage = commitFixture(emptyFingerprintSource, "image");
    const std::wstring emptyFingerprintMeta = emptyFingerprintImage + L".meta";
    const std::string imageFingerprint = fasticc::FileIdentityFingerprintString(
        fasticc::QueryFileIdentity(emptyFingerprintImage, false));
    WriteFixtureBytes(fs::path(emptyFingerprintMeta),
        "QIEWER_TEMP_THUMB_V1\npath=" + AsciiPath(emptyFingerprintSource) +
        "\nfingerprint=\nimage_fingerprint=" + imageFingerprint + "\n");
    Check(!fasticc::ResolveTemporaryGroupThumbnailCache(
              emptyFingerprintSource.wstring(), resolved),
        "empty source fingerprint must miss even with a valid image identity");

    // A complete pair remains usable when its source is temporarily missing.
    const fs::path missingSource = cacheRoot / L"missing-source.jpg";
    const std::wstring missingImage = commitFixture(missingSource, "fallback-image");
    std::error_code cacheError;
    fs::remove(missingSource, cacheError);
    Check(!cacheError, "owned missing-source fixture should be removed");
    std::string missingFingerprint;
    Check(fasticc::ResolveTemporaryGroupThumbnailCache(
              missingSource.wstring(), resolved, &missingFingerprint) &&
        resolved == missingImage && missingFingerprint.empty(),
        "valid cache pair should remain a fallback when its source is missing");

    // Force only the metadata publication to fail with an owned directory at
    // the metadata target. The final image must not survive as an orphan.
    const fs::path failedMetaSource = cacheRoot / L"failed-meta-source.jpg";
    WriteFixtureBytes(failedMetaSource, "source");
    const std::string failedMetaFingerprint = fasticc::FileIdentityFingerprintString(
        fasticc::QueryFileIdentity(failedMetaSource.wstring(), false));
    const std::wstring failedMetaTemporary =
        fasticc::TemporaryGroupThumbnailCacheTemporaryPath(failedMetaSource.wstring());
    const std::wstring failedMetaImage = FinalImagePathFromTemporary(failedMetaTemporary);
    const std::wstring failedMetaPath = failedMetaImage + L".meta";
    WriteFixtureBytes(fs::path(failedMetaTemporary), "image");
    fs::create_directories(failedMetaPath, cacheError);
    Check(!cacheError, "owned metadata failure fixture should be created");
    Check(!fasticc::CommitTemporaryGroupThumbnailCache(
              failedMetaSource.wstring(), failedMetaFingerprint, failedMetaTemporary),
        "metadata publication failure must reject the cache commit");
    Check(!fs::exists(fs::path(failedMetaImage)),
        "failed metadata commit must remove its image pair member");
    fs::remove_all(fs::path(failedMetaPath), cacheError);

    // Two independent writers for one source must leave a pair whose image and
    // metadata agree. The source and all outputs remain inside this fixture.
    const fs::path twoWriterSource = cacheRoot / L"two-writer-source.jpg";
    WriteFixtureBytes(twoWriterSource, "source");
    const std::string twoWriterFingerprint = fasticc::FileIdentityFingerprintString(
        fasticc::QueryFileIdentity(twoWriterSource.wstring(), false));
    const std::wstring twoWriterTemporaryA =
        fasticc::TemporaryGroupThumbnailCacheTemporaryPath(twoWriterSource.wstring());
    std::wstring twoWriterTemporaryB =
        fasticc::TemporaryGroupThumbnailCacheTemporaryPath(twoWriterSource.wstring());
    if (twoWriterTemporaryB == twoWriterTemporaryA) twoWriterTemporaryB += L".second";
    WriteFixtureBytes(fs::path(twoWriterTemporaryA), "writer-a");
    WriteFixtureBytes(fs::path(twoWriterTemporaryB), "writer-b");
    std::atomic<bool> twoWriterStart{false};
    bool writerA = false;
    bool writerB = false;
    std::thread writerThreadA([&] {
        while (!twoWriterStart.load(std::memory_order_acquire)) std::this_thread::yield();
        writerA = fasticc::CommitTemporaryGroupThumbnailCache(
            twoWriterSource.wstring(), twoWriterFingerprint, twoWriterTemporaryA);
    });
    std::thread writerThreadB([&] {
        while (!twoWriterStart.load(std::memory_order_acquire)) std::this_thread::yield();
        writerB = fasticc::CommitTemporaryGroupThumbnailCache(
            twoWriterSource.wstring(), twoWriterFingerprint, twoWriterTemporaryB);
    });
    twoWriterStart.store(true, std::memory_order_release);
    writerThreadA.join();
    writerThreadB.join();
    // The production cache deliberately uses a bounded (8 ms) lock wait.
    // A write-through publication can outlast that wait on a busy disk. The
    // other writer may correctly refuse and clean only its own temporary file.
    Check(writerA || writerB, "at least one concurrent cache writer must publish");
    Check(fasticc::ResolveTemporaryGroupThumbnailCache(twoWriterSource.wstring(), resolved),
        "two cache writers must leave a readable image/meta pair");
    const auto retryRejectedWriter = [&](bool published, const std::wstring& temporary,
                                         const char* bytes) {
        if (published) return;
        Check(!fs::exists(fs::path(temporary)), "rejected cache writer must clean its own stage");
        WriteFixtureBytes(fs::path(temporary), bytes);
        Check(fasticc::CommitTemporaryGroupThumbnailCache(
            twoWriterSource.wstring(), twoWriterFingerprint, temporary),
            "rejected cache writer must publish on an explicit uncontended retry");
        Check(fasticc::ResolveTemporaryGroupThumbnailCache(twoWriterSource.wstring(), resolved),
            "explicit retry must retain a readable image/meta pair");
    };
    retryRejectedWriter(writerA, twoWriterTemporaryA, "writer-a");
    retryRejectedWriter(writerB, twoWriterTemporaryB, "writer-b");

    fs::remove_all(cacheRoot, cacheError);
#else
    // Production builds must ignore controlled roots. Do not call the cache
    // APIs here, since those would use the real LocalAppData cache.
    {
        ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironmentVariable controlledRoot(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", storeRoot.wstring());
        wchar_t root[32]{};
        Check(::qiewer::test_hooks::ReadEnvironmentVariable(
            L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root, 32u) == 0u && root[0] == 0,
            "production builds must not honor a controlled cache root");
    }
#endif
    fs::remove_all(storeRoot, error);

    std::cout << "PASS: temporary group runtime behavior\n";
    return 0;
}
