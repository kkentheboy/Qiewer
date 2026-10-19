#include "edit_commit_coordinator.h"

#include <cassert>
#include <cstdint>
#include <iostream>

namespace {

fasticc::FileIdentityRecord Identity(std::uint64_t fileIndex, std::uint64_t fileSize = 100u) {
    fasticc::FileIdentityRecord identity{};
    identity.valid = true;
    identity.hasStableFileId = true;
    identity.volumeSerialNumber = 7u;
    identity.fileIndex = fileIndex;
    identity.fileSize = fileSize;
    return identity;
}

fasticc::SourceRevisionToken SourceToken(
    const std::wstring& source,
    const fasticc::FileIdentityRecord& identity) {
    fasticc::SourceRevisionToken token{};
    token.sourcePath = source;
    token.sourceIdentity = identity;
    token.sessionRevision = 9u;
    token.submissionGeneration = 12u;
    return token;
}

fasticc::EditCommitPostAction DeleteAction(
    const std::wstring& source,
    const fasticc::FileIdentityRecord& sourceIdentity,
    const std::wstring& companion,
    const fasticc::FileIdentityRecord& companionIdentity) {
    fasticc::EditCommitPostAction action;
    action.kind = fasticc::EditCommitPostActionKind::DeleteSource;
    action.path = source;
    action.sourceViewGeneration = 77u;
    action.deleteSourceMembers.emplace_back(source, sourceIdentity);
    action.deleteSourceMembers.emplace_back(companion, companionIdentity);
    return action;
}

void AssertSameMembers(
    const std::vector<std::pair<std::wstring, fasticc::FileIdentityRecord>>& members,
    const fasticc::FileIdentityRecord& sourceIdentity,
    const fasticc::FileIdentityRecord& companionIdentity) {
    assert(members.size() == 2u);
    assert(fasticc::SameFileIdentity(members[0].second, sourceIdentity));
    assert(fasticc::SameFileIdentity(members[1].second, companionIdentity));
}

} // namespace

int main() {
    using namespace fasticc;

    const EditCommitRequest save = EditCommitRequest::InteractiveSave();
    assert(save.writeMode == EditCommitWriteMode::OverwriteOriginal);
    assert(save.exitPolicy == EditCommitExitPolicy::ExitOnSuccess);
    assert(save.undoPolicy == EditCommitUndoPolicy::InstallDiskBoundary);
    assert(save.overwriteRule == EditCommitOverwriteRule::RequireSafeOverwrite);
    assert(save.presentation == EditCommitPresentation::Interactive);

    const EditCommitRequest saveCopyRequest = EditCommitRequest::SaveCopy();
    assert(saveCopyRequest.writeMode == EditCommitWriteMode::SaveCopy);
    assert(saveCopyRequest.exitPolicy == EditCommitExitPolicy::StayInWorkspace);
    assert(saveCopyRequest.undoPolicy == EditCommitUndoPolicy::None);

    const EditCommitRequest oneShot = EditCommitRequest::OneShotOverwrite();
    assert(oneShot.writeMode == EditCommitWriteMode::OverwriteOriginal);
    assert(oneShot.exitPolicy == EditCommitExitPolicy::ExitOnSuccess);
    assert(oneShot.undoPolicy == EditCommitUndoPolicy::InstallDiskBoundary);
    assert(oneShot.presentation == EditCommitPresentation::OneShot);

    FileIdentityRecord identity{};
    identity.valid = true;
    identity.hasStableFileId = true;
    identity.volumeSerialNumber = 7u;
    identity.fileIndex = 42u;
    identity.fileSize = 100u;

    EditCommitCoordinator coordinator;
    const EditCommitTicket ticket = coordinator.Begin(
        save, L"C:\\images\\a.jpg", identity, 9u, 12u);
    assert(ticket.Valid());
    assert(ticket.source.MatchesSubmission(12u, 9u, L"C:\\images\\a.jpg"));
    assert(ticket.source.MatchesFile(L"C:\\images\\a.jpg", identity));
    assert(!ticket.source.MatchesSubmission(13u, 9u, L"C:\\images\\a.jpg"));
    assert(coordinator.Active());
    assert(coordinator.Matches(ticket.id, 12u, 9u, L"C:\\images\\a.jpg", identity));
    assert(!coordinator.Matches(ticket.id, 13u, 9u, L"C:\\images\\a.jpg", identity));

    coordinator.RequestUndoAfterCommit();
    assert(coordinator.UndoRequested());
    assert(!coordinator.ShouldRunUndoAfterWorkspaceExit());
    coordinator.MarkDiskUndoBoundaryInstalled();
    assert(coordinator.DiskUndoBoundaryInstalled());
    assert(coordinator.ShouldRunUndoAfterWorkspaceExit());

    coordinator.Reset();
    assert(!coordinator.Active());
    assert(!coordinator.UndoRequested());

    CommitPostActionAuthority postActionAuthority;
    const std::uint64_t firstAction = postActionAuthority.Begin();
    assert(firstAction != 0u);
    assert(postActionAuthority.Matches(firstAction));
    postActionAuthority.Complete(firstAction);
    assert(!postActionAuthority.Active());
    const std::uint64_t secondAction = postActionAuthority.Begin();
    assert(secondAction != 0u && secondAction != firstAction);
    postActionAuthority.Cancel();
    assert(!postActionAuthority.Matches(secondAction));

    const std::wstring source = L"C:\\images\\a.jpg";
    const std::wstring companion = L"C:\\images\\a.raw";
    const std::wstring copyPath = L"C:\\images\\a_edited.jpg";
    const FileIdentityRecord sourceIdentity = Identity(42u);
    const FileIdentityRecord companionIdentity = Identity(43u, 200u);
    const FileIdentityRecord copyIdentity = Identity(44u, 300u);
    const SourceRevisionToken sourceToken = SourceToken(source, sourceIdentity);
    const EditCommitPostAction deleteAction = DeleteAction(
        source, sourceIdentity, companion, companionIdentity);

    // Saving a copy must leave DeleteSource bound to the captured source pair;
    // the published copy identity is deliberately ignored.
    const DeleteSourcePostActionResolution copyResolution =
        ResolveDeleteSourcePostAction(
            deleteAction, sourceToken, source, copyPath, &copyIdentity);
    assert(copyResolution.Valid());
    assert(!copyResolution.usedCommittedIdentity);
    AssertSameMembers(copyResolution.members, sourceIdentity, companionIdentity);

    // An in-place transaction may replace the primary File ID. Only the
    // transaction-returned identity transfers to that member; the companion
    // remains anchored to its original captured identity.
    const FileIdentityRecord committedSourceIdentity = Identity(142u);
    const DeleteSourcePostActionResolution inPlaceResolution =
        ResolveDeleteSourcePostAction(
            deleteAction, sourceToken, source, source, &committedSourceIdentity);
    assert(inPlaceResolution.Valid());
    assert(inPlaceResolution.usedCommittedIdentity);
    assert(SameFileIdentity(
        inPlaceResolution.members[0].second, committedSourceIdentity));
    assert(SameFileIdentity(inPlaceResolution.members[1].second, companionIdentity));

    // A missing trusted identity cannot authorize an in-place source target.
    assert(!ResolveDeleteSourcePostAction(
        deleteAction, sourceToken, source, source).Valid());

    // A stale/replaced original source is rejected before any output identity
    // can be transferred, and a mismatched action path cannot retarget it.
    const SourceRevisionToken staleToken = SourceToken(source, Identity(999u));
    assert(!ResolveDeleteSourcePostAction(
        deleteAction, staleToken, source, copyPath, &copyIdentity).Valid());
    EditCommitPostAction retargetedAction = deleteAction;
    retargetedAction.path = L"C:\\images\\other.jpg";
    assert(!ResolveDeleteSourcePostAction(
        retargetedAction, sourceToken, source, copyPath, &copyIdentity).Valid());

    // Synchronous callers use the same frozen member payload and must not
    // silently synthesize a target from a newly discovered output path.
    EditCommitPostAction sourceOnlyAction = deleteAction;
    sourceOnlyAction.path.clear();
    const DeleteSourcePostActionResolution syncResolution =
        ResolveDeleteSourcePostAction(sourceOnlyAction, sourceToken, source, copyPath, &copyIdentity);
    assert(syncResolution.Valid());
    AssertSameMembers(syncResolution.members, sourceIdentity, companionIdentity);

    EditCommitPostAction missingViewGeneration = deleteAction;
    missingViewGeneration.sourceViewGeneration = 0u;
    assert(!ResolveDeleteSourcePostAction(
        missingViewGeneration, sourceToken, source, copyPath, &copyIdentity).Valid());

    std::cout << "QiewerEditCommitCoordinatorTests PASS\n";
    return 0;
}
