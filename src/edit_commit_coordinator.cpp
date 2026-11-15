#include "edit_commit_coordinator.h"

#include <utility>

namespace fasticc {

namespace {

using DeleteSourceMember = std::pair<std::wstring, FileIdentityRecord>;

bool ValidateDeleteSourceMembers(
    const std::vector<DeleteSourceMember>& members,
    const std::wstring& sourcePath,
    const FileIdentityRecord* expectedSourceIdentity) {
    if (members.empty() || sourcePath.empty()) return false;
    if (members.front().first.empty() ||
        !SamePath(members.front().first, sourcePath) ||
        !members.front().second.valid) {
        return false;
    }
    if (expectedSourceIdentity &&
        (!expectedSourceIdentity->valid ||
         !SameFileIdentity(members.front().second, *expectedSourceIdentity))) {
        return false;
    }
    for (std::size_t i = 0; i < members.size(); ++i) {
        if (members[i].first.empty() || !members[i].second.valid) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (SamePath(members[i].first, members[j].first)) return false;
        }
    }
    return true;
}

DeleteSourcePostActionResolution ResolveDeleteSourcePostActionImpl(
    const EditCommitPostAction& action,
    const std::wstring& sourcePath,
    const std::wstring& outputPath,
    const FileIdentityRecord* expectedSourceIdentity,
    const FileIdentityRecord* committedIdentity) {
    DeleteSourcePostActionResolution resolved;
    if (action.kind != EditCommitPostActionKind::DeleteSource ||
        action.sourceViewGeneration == 0u || sourcePath.empty()) {
        return resolved;
    }
    if (!action.path.empty() && !SamePath(action.path, sourcePath)) return resolved;
    if (!ValidateDeleteSourceMembers(
            action.deleteSourceMembers, sourcePath, expectedSourceIdentity)) {
        return resolved;
    }

    resolved.members = action.deleteSourceMembers;
    // A source save that published in place may replace the physical File ID.
    // Only the transaction-returned identity may authorize that one member. A
    // copy output is deliberately ignored, even when its identity is valid.
    if (!outputPath.empty() && SamePath(outputPath, sourcePath)) {
        if (!committedIdentity || !committedIdentity->valid) {
            resolved.members.clear();
            return resolved;
        }
        resolved.members.front().second = *committedIdentity;
        resolved.usedCommittedIdentity = true;
    }
    resolved.valid = true;
    return resolved;
}

} // namespace

DeleteSourcePostActionResolution ResolveDeleteSourcePostAction(
    const EditCommitPostAction& action,
    const SourceRevisionToken& originalSource,
    const std::wstring& sourcePath,
    const std::wstring& outputPath,
    const FileIdentityRecord* committedIdentity) {
    if (!originalSource.Valid() ||
        originalSource.sourcePath.empty() || sourcePath.empty() ||
        !SamePath(originalSource.sourcePath, sourcePath)) {
        return {};
    }
    return ResolveDeleteSourcePostActionImpl(
        action, sourcePath, outputPath, &originalSource.sourceIdentity, committedIdentity);
}

std::uint64_t CommitPostActionAuthority::Reserve() noexcept {
    ++nextId_;
    if (nextId_ == 0u) ++nextId_;
    return nextId_;
}

std::uint64_t CommitPostActionAuthority::Begin() noexcept {
    const auto id = Reserve();
    Activate(id);
    return id;
}

EditCommitRequest EditCommitRequest::InteractiveSave() noexcept {
    EditCommitRequest request;
    request.writeMode = EditCommitWriteMode::OverwriteOriginal;
    request.exitPolicy = EditCommitExitPolicy::ExitOnSuccess;
    request.undoPolicy = EditCommitUndoPolicy::InstallDiskBoundary;
    request.overwriteRule = EditCommitOverwriteRule::RequireSafeOverwrite;
    request.presentation = EditCommitPresentation::Interactive;
    request.notifyUser = true;
    return request;
}

EditCommitRequest EditCommitRequest::SaveCopy() noexcept {
    EditCommitRequest request;
    request.writeMode = EditCommitWriteMode::SaveCopy;
    request.exitPolicy = EditCommitExitPolicy::StayInWorkspace;
    request.undoPolicy = EditCommitUndoPolicy::None;
    request.overwriteRule = EditCommitOverwriteRule::AllowCopyFallback;
    request.presentation = EditCommitPresentation::Interactive;
    request.notifyUser = true;
    return request;
}

EditCommitRequest EditCommitRequest::OneShotOverwrite() noexcept {
    EditCommitRequest request = InteractiveSave();
    request.presentation = EditCommitPresentation::OneShot;
    return request;
}

EditCommitTicket EditCommitCoordinator::Prepare(
    const EditCommitRequest& request,
    std::wstring sourcePath,
    FileIdentityRecord sourceIdentity,
    std::uint64_t sessionRevision,
    std::uint64_t submissionGeneration) {
    if (sourcePath.empty() || !sourceIdentity.valid || submissionGeneration == 0u) {
        return {};
    }
    if (nextId_ == 0u) nextId_ = 1u;
    EditCommitTicket ticket;
    ticket.id = nextId_++;
    ticket.request = request;
    ticket.source.sourcePath = std::move(sourcePath);
    ticket.source.sourceIdentity = std::move(sourceIdentity);
    ticket.source.sessionRevision = sessionRevision;
    ticket.source.submissionGeneration = submissionGeneration;
    return ticket;
}

void EditCommitCoordinator::PublishPrepared(EditCommitTicket&& ticket) noexcept {
    Reset();
    active_ = std::move(ticket);
}

EditCommitTicket EditCommitCoordinator::Begin(
    const EditCommitRequest& request,
    std::wstring sourcePath,
    FileIdentityRecord sourceIdentity,
    std::uint64_t sessionRevision,
    std::uint64_t submissionGeneration) {
    auto ticket = Prepare(request, std::move(sourcePath), std::move(sourceIdentity),
        sessionRevision, submissionGeneration);
    PublishPrepared(std::move(ticket));
    return active_;
}

bool EditCommitCoordinator::Matches(
    std::uint64_t commitId,
    std::uint64_t submissionGeneration,
    std::uint64_t sessionRevision,
    const std::wstring& sourcePath,
    const FileIdentityRecord& sourceIdentity) const noexcept {
    if (!Active() || commitId == 0u || active_.id != commitId) return false;
    if (active_.source.submissionGeneration != submissionGeneration ||
        active_.source.sessionRevision != sessionRevision ||
        active_.source.sourcePath != sourcePath) {
        return false;
    }
    if (active_.source.sourceIdentity.valid && sourceIdentity.valid &&
        !SameFileIdentity(active_.source.sourceIdentity, sourceIdentity)) {
        return false;
    }
    return true;
}

void EditCommitCoordinator::MarkDiskUndoBoundaryInstalled() noexcept {
    if (Active()) diskUndoBoundaryInstalled_ = true;
}

void EditCommitCoordinator::Reset() noexcept {
    active_ = {};
    undoRequested_ = false;
    diskUndoBoundaryInstalled_ = false;
}

} // namespace fasticc
