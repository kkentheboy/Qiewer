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
    const auto backupIdentity = fasticc::QueryFileIdentity(backup.backupPath);
    const auto sourceIdentity = fasticc::QueryFileIdentity(source.wstring());
    assert(backupIdentity.valid && backupIdentity.hasStableFileId);
    assert(sourceIdentity.valid && sourceIdentity.hasStableFileId);
    assert(backupIdentity.volumeSerialNumber != sourceIdentity.volumeSerialNumber ||
           backupIdentity.fileIndex != sourceIdentity.fileIndex);

    // An already-open writer must block creation instead of allowing a
    // checkpoint that the writer can mutate via the original file object.
    const std::filesystem::path writerSource = root / L"writer-source.bin";
    WriteBytes(writerSource, "protected-content");
    HANDLE writer = CreateFileW(
        writerSource.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(writer != INVALID_HANDLE_VALUE);
    const auto writerIdentity = fasticc::QueryFileIdentity(writerSource.wstring());
    auto rejected = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        writerSource.wstring(), fallbackUndo.wstring(), &writerIdentity);
    assert(!rejected.Succeeded());
    assert(ReadBytes(writerSource) == "protected-content");
    CloseHandle(writer);
    auto afterWriterClosed = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        writerSource.wstring(), fallbackUndo.wstring(), &writerIdentity);
    assert(afterWriterClosed.Succeeded());
    fasticc::FileCommitTransaction::DeleteUndoCheckpoint(afterWriterClosed.backupPath);


    // Recovery is a non-consuming copy from a held checkpoint handle and a
    // no-overwrite object publication; rollback never hardlinks the backup.
    const auto undoDestination = root / L"deleted-undo-new.bin";
    const auto recovery = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        backup.backupPath, undoDestination.wstring());
    assert(recovery.committed && recovery.committedIdentity.hasStableFileId);
    assert(ReadBytes(undoDestination) == "before");
    assert(ReadBytes(backup.backupPath) == "before");
    const auto restoredIdentity = fasticc::QueryFileIdentity(undoDestination.wstring());
    assert(restoredIdentity.valid && restoredIdentity.hasStableFileId);
    assert(restoredIdentity.fileIndex != backupIdentity.fileIndex ||
           restoredIdentity.volumeSerialNumber != backupIdentity.volumeSerialNumber);

    const auto occupiedRestore = root / L"occupied-undo-new.bin";
    WriteBytes(occupiedRestore, "third-party-occupant");
    const auto restoreCollision = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        backup.backupPath, occupiedRestore.wstring());
    assert(!restoreCollision.committed);
    assert(ReadBytes(occupiedRestore) == "third-party-occupant");
    assert(ReadBytes(backup.backupPath) == "before");

    // An old expected identity is not permission to delete a new occupant.
    const auto ownedRemoval = root / L"owned-remove.bin";
    const auto replacementRemoval = root / L"replacement-remove.bin";
    WriteBytes(ownedRemoval, "original-owned");
    const auto expectedRemoval = fasticc::QueryFileIdentity(ownedRemoval.wstring());
    WriteBytes(replacementRemoval, "replacement-owned");
    assert(MoveFileExW(replacementRemoval.c_str(), ownedRemoval.c_str(), MOVEFILE_REPLACE_EXISTING));
    assert(!fasticc::FileCommitTransaction::DeleteOwnedFile(
        ownedRemoval.wstring(), expectedRemoval));
    assert(ReadBytes(ownedRemoval) == "replacement-owned");
    const auto matchingRemoval = fasticc::QueryFileIdentity(ownedRemoval.wstring());
    assert(fasticc::FileCommitTransaction::DeleteOwnedFile(
        ownedRemoval.wstring(), matchingRemoval));
    assert(!std::filesystem::exists(ownedRemoval));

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
    // Unsafe cleanup-by-path is not required; prepared output may be retained.
    assert(!stale.committed);

    // A foreign reader that denies DELETE prevents any object displacement.
    const auto heldSource = root / L"held-replace.bin";
    const auto heldStage = root / L"held-replace-stage.bin";
    WriteBytes(heldSource, "protected-original");
    WriteBytes(heldStage, "prepared-version");
    const auto heldIdentity = fasticc::QueryFileIdentity(heldSource.wstring());
    HANDLE heldReader = CreateFileW(heldSource.c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(heldReader != INVALID_HANDLE_VALUE);
    const auto blockedReplace = fasticc::FileCommitTransaction::ReplaceSource(
        heldSource.wstring(), heldStage.wstring(), &heldIdentity, false);
    assert(!blockedReplace.committed);
    assert(ReadBytes(heldSource) == "protected-original");
    CloseHandle(heldReader);

    const auto successfulReplace = fasticc::FileCommitTransaction::ReplaceSource(
        heldSource.wstring(), heldStage.wstring(), &heldIdentity, false);
    assert(successfulReplace.committed);
    assert(ReadBytes(heldSource) == "prepared-version");
    assert(fasticc::SameFileIdentity(successfulReplace.committedIdentity,
        fasticc::QueryFileIdentity(heldSource.wstring())));

    const std::filesystem::path newStage = root / L"new-stage.bin";
    const std::filesystem::path destination = root / L"published.bin";
    WriteBytes(newStage, "published");
    auto published = fasticc::FileCommitTransaction::PublishNew(
        newStage.wstring(), destination.wstring());
    assert(published.committed);
    assert(fasticc::SameFileIdentity(published.committedIdentity,
        fasticc::QueryFileIdentity(destination.wstring())));
    assert(ReadBytes(destination) == "published");

    // A prepared-file token must reject a pathname replaced just before
    // publication, even when its replacement also contains plausible bytes.
    const auto stageTokenSource = root / L"stage-token.bin";
    const auto stageTokenIntruder = root / L"stage-token-intruder.bin";
    const auto stageTokenDestination = root / L"stage-token-destination.bin";
    WriteBytes(stageTokenSource, "planned-staged-bytes");
    const auto stageToken = fasticc::QueryFileIdentity(stageTokenSource.wstring());
    WriteBytes(stageTokenIntruder, "foreign-staged-bytes");
    assert(MoveFileExW(stageTokenIntruder.c_str(), stageTokenSource.c_str(),
        MOVEFILE_REPLACE_EXISTING));
    const auto stageConflict = fasticc::FileCommitTransaction::PublishNew(
        stageTokenSource.wstring(), stageTokenDestination.wstring(), &stageToken);
    assert(!stageConflict.committed);
    assert(!std::filesystem::exists(stageTokenDestination));
    assert(ReadBytes(stageTokenSource) == "foreign-staged-bytes");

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
            assert(std::filesystem::exists(stagingPath + L".journal"));
            WriteBytes(callbackSource, "third-party-during-callback");
            return MoveFileExW(
                stagingPath.c_str(), callbackDestination.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        });
    assert(callbackCalled && callbackResult.recycled);
    assert(ReadBytes(callbackSource) == "third-party-during-callback");
    assert(ReadBytes(callbackDestination) == "callback-original");
    // A confirmed recycle discharges the durable staging intent.
    // The callback observed it before moving the actual staged object.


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
    assert(std::filesystem::exists(occupiedResult.recoveryPath + L".journal"));
    std::filesystem::remove(occupiedResult.recoveryPath + L".journal");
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
    assert(!std::filesystem::exists(unmovedStaging + L".journal"));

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

    fasticc::FileCommitTransaction::DeleteUndoCheckpoint(backup.backupPath);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    return 0;
}
