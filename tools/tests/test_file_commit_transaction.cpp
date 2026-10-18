#include "file_commit_transaction.h"
#include "file_identity.h"

#include <windows.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

void WriteBytes(const std::filesystem::path& path, const std::string& value) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    assert(stream.good());
    stream.write(value.data(), static_cast<std::streamsize>(value.size()));
    stream.close();
    assert(stream.good());
}

std::string ReadBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    assert(stream.good());
    return std::string(
        std::istreambuf_iterator<char>(stream),
        std::istreambuf_iterator<char>());
}

} // namespace

int main() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
        (L"qiewer_file_commit_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
         std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(root);

    const std::filesystem::path source = root / L"source.bin";
    const std::filesystem::path fallbackUndo = root / L"undo";
    WriteBytes(source, "before");
    const fasticc::FileIdentityRecord initial = fasticc::QueryFileIdentity(source.wstring());
    assert(initial.valid);

    auto backup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        source.wstring(), fallbackUndo.wstring(), &initial);
    assert(backup.Succeeded());
    assert(std::filesystem::exists(backup.backupPath));
    assert(ReadBytes(backup.backupPath) == "before");

    const std::filesystem::path staged = root / L"staged.bin";
    WriteBytes(staged, "after");
    auto replace = fasticc::FileCommitTransaction::ReplaceSource(
        source.wstring(), staged.wstring(), &backup.sourceIdentity, false);
    assert(replace.committed);
    assert(fasticc::SameFileIdentity(replace.committedIdentity,
        fasticc::QueryFileIdentity(source.wstring())));
    assert(ReadBytes(source) == "after");
    assert(ReadBytes(backup.backupPath) == "before");

    const std::filesystem::path staleStage = root / L"stale.bin";
    WriteBytes(staleStage, "must-not-win");
    auto stale = fasticc::FileCommitTransaction::ReplaceSource(
        source.wstring(), staleStage.wstring(), &initial, false);
    assert(!stale.committed);
    assert(ReadBytes(source) == "after");
    assert(!std::filesystem::exists(staleStage));

    const std::filesystem::path newStage = root / L"new-stage.bin";
    const std::filesystem::path destination = root / L"published.bin";
    WriteBytes(newStage, "published");
    auto published = fasticc::FileCommitTransaction::PublishNew(
        newStage.wstring(), destination.wstring());
    assert(published.committed);
    assert(fasticc::SameFileIdentity(published.committedIdentity,
        fasticc::QueryFileIdentity(destination.wstring())));
    assert(ReadBytes(destination) == "published");

    const std::filesystem::path collisionStage = root / L"collision-stage.bin";
    WriteBytes(collisionStage, "collision");
    auto collision = fasticc::FileCommitTransaction::PublishNew(
        collisionStage.wstring(), destination.wstring());
    assert(!collision.committed);
    assert(ReadBytes(destination) == "published");
    assert(!std::filesystem::exists(collisionStage));

    const auto thirdPartyStage = root / L"third-party.bin";
    WriteBytes(thirdPartyStage, "third-party");
    assert(MoveFileExW(thirdPartyStage.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING));
    assert(!fasticc::SameFileIdentity(published.committedIdentity,
        fasticc::QueryFileIdentity(destination.wstring())));
    assert(ReadBytes(destination) == "third-party");

    const auto makeSource = [&](const wchar_t* name, const char* contents) {
        const auto path = root / name;
        WriteBytes(path, contents);
        return path;
    };

    // A same-name replacement must be rejected before the source object is
    // renamed to staging, and the callback must never receive a path.
    const auto replacedSource = makeSource(L"replaced-source.bin", "original");
    const auto replacedIdentity = fasticc::QueryFileIdentity(replacedSource.wstring());
    const auto replacement = root / L"replacement-source.bin";
    WriteBytes(replacement, "third-party");
    assert(MoveFileExW(
        replacement.c_str(), replacedSource.c_str(), MOVEFILE_REPLACE_EXISTING));
    bool replacementCallback = false;
    const auto replacedResult = fasticc::FileCommitTransaction::RecycleSource(
        replacedSource.wstring(), &replacedIdentity,
        [&](const std::wstring&) {
            replacementCallback = true;
            return true;
        });
    assert(!replacedResult.recycled && !replacementCallback);
    assert(ReadBytes(replacedSource) == "third-party");

    // A successful project-local adapter moves only the private staging path.
    // A new file at the original path during that callback is left untouched.
    const auto callbackSource = makeSource(L"callback-source.bin", "callback-original");
    const auto callbackIdentity = fasticc::QueryFileIdentity(callbackSource.wstring());
    const auto callbackRecycle = root / L"mock-recycle";
    std::filesystem::create_directories(callbackRecycle);
    const auto callbackDestination = callbackRecycle / L"callback-source.bin";
    bool callbackCalled = false;
    const auto callbackResult = fasticc::FileCommitTransaction::RecycleSource(
        callbackSource.wstring(), &callbackIdentity,
        [&](const std::wstring& stagingPath) {
            callbackCalled = true;
            assert(!std::filesystem::exists(callbackSource));
            WriteBytes(callbackSource, "third-party-during-callback");
            return MoveFileExW(
                stagingPath.c_str(), callbackDestination.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        });
    assert(callbackCalled && callbackResult.recycled);
    assert(ReadBytes(callbackSource) == "third-party-during-callback");
    assert(ReadBytes(callbackDestination) == "callback-original");

    // A cancelled adapter restores the same object through a non-overwriting
    // handle rename and leaves no staging path behind.
    const auto cancelledSource = makeSource(L"cancelled-source.bin", "cancelled-original");
    const auto cancelledIdentity = fasticc::QueryFileIdentity(cancelledSource.wstring());
    bool cancelledCallback = false;
    const auto cancelledResult = fasticc::FileCommitTransaction::RecycleSource(
        cancelledSource.wstring(), &cancelledIdentity,
        [&](const std::wstring& stagingPath) {
            cancelledCallback = true;
            assert(std::filesystem::exists(stagingPath));
            assert(!std::filesystem::exists(cancelledSource));
            return false;
        });
    assert(cancelledCallback && !cancelledResult.recycled && cancelledResult.recoveryPath.empty());
    assert(ReadBytes(cancelledSource) == "cancelled-original");

    // If a third party claims the original name while the adapter is running,
    // recovery must refuse to overwrite it and return the retained staging path.
    const auto occupiedSource = makeSource(L"occupied-source.bin", "owned-original");
    const auto occupiedIdentity = fasticc::QueryFileIdentity(occupiedSource.wstring());
    const auto occupiedResult = fasticc::FileCommitTransaction::RecycleSource(
        occupiedSource.wstring(), &occupiedIdentity,
        [&](const std::wstring& stagingPath) {
            assert(std::filesystem::exists(stagingPath));
            WriteBytes(occupiedSource, "third-party-claim");
            return false;
        });
    assert(!occupiedResult.recycled && !occupiedResult.recoveryPath.empty());
    assert(std::filesystem::exists(occupiedResult.recoveryPath));
    assert(ReadBytes(occupiedSource) == "third-party-claim");
    assert(ReadBytes(occupiedResult.recoveryPath) == "owned-original");
    std::filesystem::remove(occupiedResult.recoveryPath);

    // A locked source cannot be opened with DELETE while the other handle does
    // not share delete/write; no callback or destructive fallback is allowed.
    const auto lockedSource = makeSource(L"locked-source.bin", "locked");
    const auto lockedIdentity = fasticc::QueryFileIdentity(lockedSource.wstring());
    HANDLE lock = CreateFileW(
        lockedSource.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(lock != INVALID_HANDLE_VALUE);
    bool lockedCallback = false;
    const auto lockedResult = fasticc::FileCommitTransaction::RecycleSource(
        lockedSource.wstring(), &lockedIdentity,
        [&](const std::wstring&) {
            lockedCallback = true;
            return true;
        });
    CloseHandle(lock);
    assert(!lockedResult.recycled && !lockedCallback);
    assert(ReadBytes(lockedSource) == "locked");

    // Destructive recovery is fail-closed when the caller cannot supply a
    // stable identity, even if the path currently exists.
    const auto invalidIdentitySource = makeSource(L"invalid-identity.bin", "invalid");
    fasticc::FileIdentityRecord invalidIdentity{};
    bool invalidIdentityCallback = false;
    const auto invalidIdentityResult = fasticc::FileCommitTransaction::RecycleSource(
        invalidIdentitySource.wstring(), &invalidIdentity,
        [&](const std::wstring&) {
            invalidIdentityCallback = true;
            return true;
        });
    assert(!invalidIdentityResult.recycled && !invalidIdentityCallback);
    assert(ReadBytes(invalidIdentitySource) == "invalid");

    // Exceptions from the adapter leave the exact staged object available for
    // the same non-overwriting recovery path.
    const auto throwingSource = makeSource(L"throwing-source.bin", "throwing-original");
    const auto throwingIdentity = fasticc::QueryFileIdentity(throwingSource.wstring());
    bool throwingCallback = false;
    const auto throwingResult = fasticc::FileCommitTransaction::RecycleSource(
        throwingSource.wstring(), &throwingIdentity,
        [&](const std::wstring&) -> bool {
            throwingCallback = true;
            throw 17;
        });
    assert(throwingCallback && !throwingResult.recycled && throwingResult.recoveryPath.empty());
    assert(ReadBytes(throwingSource) == "throwing-original");

    // A callback that claims success without moving the staged object must not
    // be reported as recycled; the original object is restored.
    const auto unmovedSource = makeSource(L"unmoved-source.bin", "unmoved-original");
    const auto unmovedIdentity = fasticc::QueryFileIdentity(unmovedSource.wstring());
    std::wstring unmovedStaging;
    const auto unmovedResult = fasticc::FileCommitTransaction::RecycleSource(
        unmovedSource.wstring(), &unmovedIdentity,
        [&](const std::wstring& stagingPath) {
            unmovedStaging = stagingPath;
            return true;
        });
    assert(!unmovedResult.recycled && unmovedResult.recoveryPath.empty());
    assert(ReadBytes(unmovedSource) == "unmoved-original");
    assert(!unmovedStaging.empty() && !std::filesystem::exists(unmovedStaging));

    // A missing source is rejected before the callback and cannot trigger a
    // path-based or destructive fallback.
    const auto missingSource = makeSource(L"missing-source.bin", "missing-original");
    const auto missingIdentity = fasticc::QueryFileIdentity(missingSource.wstring());
    assert(DeleteFileW(missingSource.c_str()) != FALSE);
    bool missingCallback = false;
    const auto missingResult = fasticc::FileCommitTransaction::RecycleSource(
        missingSource.wstring(), &missingIdentity,
        [&](const std::wstring&) {
            missingCallback = true;
            return true;
        });
    assert(!missingResult.recycled && !missingCallback);
    assert(!std::filesystem::exists(missingSource));

    // A multi-member delete keeps each member's object and checkpoint
    // independent. The first member can be recycled while a later member
    // fails with a newly occupied source name; undo may restore the first
    // member, but must refuse to overwrite the third-party object at the
    // second member's name.
    const auto batchRecycle = root / L"batch-recycle";
    std::filesystem::create_directories(batchRecycle);
    const auto batchFirst = makeSource(L"batch-first.bin", "batch-first-original");
    const auto batchSecond = makeSource(L"batch-second.bin", "batch-second-original");
    const auto batchFirstIdentity = fasticc::QueryFileIdentity(batchFirst.wstring());
    const auto batchSecondIdentity = fasticc::QueryFileIdentity(batchSecond.wstring());
    const auto batchFirstBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        batchFirst.wstring(), fallbackUndo.wstring(), &batchFirstIdentity);
    const auto batchSecondBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        batchSecond.wstring(), fallbackUndo.wstring(), &batchSecondIdentity);
    assert(batchFirstBackup.Succeeded() && batchSecondBackup.Succeeded());

    const auto batchFirstRecycle = batchRecycle / L"batch-first.bin";
    const auto batchFirstResult = fasticc::FileCommitTransaction::RecycleSource(
        batchFirst.wstring(), &batchFirstIdentity,
        [&](const std::wstring& stagingPath) {
            return MoveFileExW(
                stagingPath.c_str(), batchFirstRecycle.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        });
    assert(batchFirstResult.recycled && batchFirstResult.recoveryPath.empty());
    assert(!std::filesystem::exists(batchFirst));
    assert(ReadBytes(batchFirstRecycle) == "batch-first-original");
    assert(ReadBytes(batchFirstBackup.backupPath) == "batch-first-original");

    const auto batchSecondResult = fasticc::FileCommitTransaction::RecycleSource(
        batchSecond.wstring(), &batchSecondIdentity,
        [&](const std::wstring&) {
            WriteBytes(batchSecond, "batch-second-third-party");
            return false;
        });
    assert(!batchSecondResult.recycled && !batchSecondResult.recoveryPath.empty());
    assert(ReadBytes(batchSecond) == "batch-second-third-party");
    assert(ReadBytes(batchSecondResult.recoveryPath) == "batch-second-original");
    assert(ReadBytes(batchSecondBackup.backupPath) == "batch-second-original");

    const auto batchFirstUndoStage = root / L"batch-first-undo.tmp";
    assert(CopyFileW(batchFirstBackup.backupPath.c_str(), batchFirstUndoStage.c_str(), TRUE));
    const auto batchFirstUndoIdentity = fasticc::QueryFileIdentity(batchFirstUndoStage.wstring());
    const auto batchFirstUndo = fasticc::FileCommitTransaction::PublishNew(
        batchFirstUndoStage.wstring(), batchFirst.wstring(), &batchFirstUndoIdentity);
    assert(batchFirstUndo.committed);
    assert(ReadBytes(batchFirst) == "batch-first-original");

    const auto batchSecondUndoStage = root / L"batch-second-undo.tmp";
    assert(CopyFileW(batchSecondBackup.backupPath.c_str(), batchSecondUndoStage.c_str(), TRUE));
    const auto batchSecondUndoIdentity = fasticc::QueryFileIdentity(batchSecondUndoStage.wstring());
    const auto batchSecondUndo = fasticc::FileCommitTransaction::PublishNew(
        batchSecondUndoStage.wstring(), batchSecond.wstring(), &batchSecondUndoIdentity);
    assert(!batchSecondUndo.committed);
    assert(ReadBytes(batchSecond) == "batch-second-third-party");
    assert(ReadBytes(batchSecondBackup.backupPath) == "batch-second-original");

    fasticc::FileCommitTransaction::DeleteUndoCheckpoint(batchFirstBackup.backupPath);
    fasticc::FileCommitTransaction::DeleteUndoCheckpoint(batchSecondBackup.backupPath);
    std::error_code batchRecoveryError;
    std::filesystem::remove(batchSecondResult.recoveryPath, batchRecoveryError);

    fasticc::FileCommitTransaction::DeleteUndoCheckpoint(backup.backupPath);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    return 0;
}
