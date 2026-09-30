#include "edit_commit_coordinator.h"

#include <cassert>
#include <cstdint>
#include <iostream>

int main() {
    using namespace fasticc;

    const EditCommitRequest save = EditCommitRequest::InteractiveSave();
    assert(save.writeMode == EditCommitWriteMode::OverwriteOriginal);
    assert(save.exitPolicy == EditCommitExitPolicy::ExitOnSuccess);
    assert(save.undoPolicy == EditCommitUndoPolicy::InstallDiskBoundary);
    assert(save.overwriteRule == EditCommitOverwriteRule::RequireSafeOverwrite);
    assert(save.presentation == EditCommitPresentation::Interactive);

    const EditCommitRequest copy = EditCommitRequest::SaveCopy();
    assert(copy.writeMode == EditCommitWriteMode::SaveCopy);
    assert(copy.exitPolicy == EditCommitExitPolicy::StayInWorkspace);
    assert(copy.undoPolicy == EditCommitUndoPolicy::None);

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

    std::cout << "QiewerEditCommitCoordinatorTests PASS\n";
    return 0;
}
