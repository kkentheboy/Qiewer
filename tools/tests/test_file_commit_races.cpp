// Exercise the actual transaction with deterministic interleaving at Win32's
// rename boundary. All objects belong to this finite, project-local test.
#include <windows.h>
#include <aclapi.h>
#include <cassert>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <string>

namespace {
enum class Injection {
    None,
    SwapSource,
    ClaimDestination,
    SwapStage,
    CheckpointSecurityRead,
    CheckpointStageCreate,
    CheckpointStageWrite,
    CheckpointStageFlush,
    CheckpointMappingWrite,
};
Injection injection = Injection::None;
std::filesystem::path raceSourcePath, raceStagePath, raceOutsiderPath;
unsigned int renames = 0u;
bool injected = false;
HANDLE faultStageHandle = INVALID_HANDLE_VALUE;
HANDLE faultMappingHandle = INVALID_HANDLE_VALUE;

bool HasPathToken(LPCWSTR path, const wchar_t* token) {
    return path != nullptr && token != nullptr && std::wstring(path).find(token) != std::wstring::npos;
}

bool IsMappingPath(LPCWSTR path) {
    if (path == nullptr) return false;
    const std::wstring value(path);
    return value.size() >= 4u && value.compare(value.size() - 4u, 4u, L".map") == 0;
}

DWORD WINAPI InterleavedGetSecurityInfo(
    HANDLE object,
    SE_OBJECT_TYPE objectType,
    SECURITY_INFORMATION securityInformation,
    PSID* owner,
    PSID* group,
    PACL* dacl,
    PACL* sacl,
    PSECURITY_DESCRIPTOR* descriptor) {
    if (injection == Injection::CheckpointSecurityRead) {
        injected = true;
        return ERROR_ACCESS_DENIED;
    }
    return ::GetSecurityInfo(
        object, objectType, securityInformation, owner, group, dacl, sacl, descriptor);
}

HANDLE WINAPI InterleavedCreateFileW(
    LPCWSTR path,
    DWORD access,
    DWORD shareMode,
    LPSECURITY_ATTRIBUTES securityAttributes,
    DWORD creationDisposition,
    DWORD flagsAndAttributes,
    HANDLE templateFile) {
    if (injection == Injection::CheckpointStageCreate &&
        HasPathToken(path, L".qiewer_undo_restore_")) {
        injected = true;
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    HANDLE handle = ::CreateFileW(
        path, access, shareMode, securityAttributes, creationDisposition,
        flagsAndAttributes, templateFile);
    if (handle != INVALID_HANDLE_VALUE && HasPathToken(path, L".qiewer_undo_restore_"))
        faultStageHandle = handle;
    if (handle != INVALID_HANDLE_VALUE && IsMappingPath(path))
        faultMappingHandle = handle;
    return handle;
}

BOOL WINAPI InterleavedWriteFile(
    HANDLE file,
    LPCVOID buffer,
    DWORD bytesToWrite,
    LPDWORD bytesWritten,
    LPOVERLAPPED overlapped) {
    if (injection == Injection::CheckpointStageWrite && file == faultStageHandle) {
        injected = true;
        SetLastError(ERROR_WRITE_FAULT);
        if (bytesWritten) *bytesWritten = 0u;
        return FALSE;
    }
    if (injection == Injection::CheckpointMappingWrite && file == faultMappingHandle) {
        injected = true;
        SetLastError(ERROR_WRITE_FAULT);
        if (bytesWritten) *bytesWritten = 0u;
        return FALSE;
    }
    return ::WriteFile(file, buffer, bytesToWrite, bytesWritten, overlapped);
}

BOOL WINAPI InterleavedFlushFileBuffers(HANDLE file) {
    if (injection == Injection::CheckpointStageFlush && file == faultStageHandle) {
        injected = true;
        SetLastError(ERROR_WRITE_FAULT);
        return FALSE;
    }
    return ::FlushFileBuffers(file);
}

void Write(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    assert(out.good());
}
std::string Read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    assert(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
BOOL WINAPI InterleavedSetFileInformationByHandle(
    HANDLE file, FILE_INFO_BY_HANDLE_CLASS kind, LPVOID data, DWORD size) {
    if (kind == FileRenameInfo) {
        ++renames;
        if (injection == Injection::SwapSource && renames == 1u) {
            // A pathname replace at the former vulnerable boundary must be
            // refused while the exact raceSourcePath object is locked.
            injected = true;
            assert(!MoveFileExW(raceOutsiderPath.c_str(), raceSourcePath.c_str(), MOVEFILE_REPLACE_EXISTING));
            assert(GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_ACCESS_DENIED);
        }
        if (injection == Injection::ClaimDestination && renames == 2u) {
            injected = true;
            Write(raceSourcePath, "third-party-claim");
        }
        if (injection == Injection::SwapStage && renames == 2u) {
            injected = true;
            assert(!MoveFileExW(raceOutsiderPath.c_str(), raceStagePath.c_str(), MOVEFILE_REPLACE_EXISTING));
        }
    }
    return SetFileInformationByHandle(file, kind, data, size);
}
} // namespace

#define SetFileInformationByHandle InterleavedSetFileInformationByHandle
#define GetSecurityInfo InterleavedGetSecurityInfo
#define CreateFileW InterleavedCreateFileW
#define WriteFile InterleavedWriteFile
#define FlushFileBuffers InterleavedFlushFileBuffers
#include "../../src/file_commit_transaction.cpp"
#undef SetFileInformationByHandle
#undef GetSecurityInfo
#undef CreateFileW
#undef WriteFile
#undef FlushFileBuffers

int main() {
    const auto root = std::filesystem::current_path() / L"test_artifacts" /
        (L"file-commit-races-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(root);
    const auto makeSource = [&](const wchar_t* name, const char* content) {
        const auto path = root / name;
        Write(path, content);
        return path;
    };
    raceSourcePath = root / L"raceSourcePath.bin";
    raceStagePath = root / L"raceStagePath.bin";
    raceOutsiderPath = root / L"raceOutsiderPath.bin";
    for (const auto action : {Injection::SwapSource, Injection::ClaimDestination, Injection::SwapStage}) {
        Write(raceSourcePath, "original");
        Write(raceStagePath, "edited");
        Write(raceOutsiderPath, "third-party");
        const auto identity = fasticc::QueryFileIdentity(raceSourcePath.wstring());
        injection = action;
        injected = false;
        renames = 0u;
        const auto result = fasticc::FileCommitTransaction::ReplaceSource(
            raceSourcePath.wstring(), raceStagePath.wstring(), &identity, false);
        injection = Injection::None;
        if (!injected) {
            std::string message(result.error.size() * 4u, '\0');
            const int n = WideCharToMultiByte(CP_UTF8, 0, result.error.data(), static_cast<int>(result.error.size()),
                message.data(), static_cast<int>(message.size()), nullptr, nullptr);
            message.resize(static_cast<std::size_t>(n));
            std::cerr << "commit refused before injection code=" << result.errorCode << " " << message << "\n";
        }
        assert(injected);
        assert(Read(raceOutsiderPath) == "third-party");
        if (action == Injection::ClaimDestination) {
            assert(!result.committed && !result.recoveryPath.empty());
            assert(Read(raceSourcePath) == "third-party-claim");
            assert(Read(result.recoveryPath) == "original");
            assert(result.stagedPath == raceStagePath.wstring());
            assert(Read(raceStagePath) == "edited");
        } else {
            assert(result.committed && result.recoveryPath.empty());
            assert(Read(raceSourcePath) == "edited");
        }
    }

    // A checkpoint is an independent physical snapshot even when an existing
    // writable handle may later mutate the old raceSourcePath object.
    Write(raceSourcePath, "snapshot-before");
    HANDLE writer = CreateFileW(raceSourcePath.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(writer != INVALID_HANDLE_VALUE);
    const auto identity = fasticc::QueryFileIdentity(raceSourcePath.wstring());
    // A live writer makes a snapshot ambiguous. Mainline now refuses it
    // rather than copying concurrently; the later unleased source still gets
    // an independent object, so subsequent source writes cannot mutate Undo.
    const auto refusedCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        raceSourcePath.wstring(), (root / L"undo").wstring(), &identity);
    assert(!refusedCheckpoint.Succeeded());
    CloseHandle(writer);
    const auto checkpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        raceSourcePath.wstring(), (root / L"undo").wstring(), &identity);
    assert(checkpoint.Succeeded());
    writer = CreateFileW(raceSourcePath.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(writer != INVALID_HANDLE_VALUE);
    assert(!fasticc::SameFileIdentityIgnoringChangeTime(checkpoint.sourceIdentity,
        fasticc::QueryFileIdentity(checkpoint.backupPath)));
    DWORD written = 0u;
    const char changed[] = "old-handle-edit";
    assert(WriteFile(writer, changed, sizeof(changed) - 1u, &written, nullptr));
    assert(FlushFileBuffers(writer));
    CloseHandle(writer);
    assert(Read(checkpoint.backupPath) == "snapshot-before");

    // Checkpoint preparation faults must identify the failing phase and retain
    // the source. Every fault below is injected for both sibling and fallback
    // attempts; no failed data-stage attempt may publish a checkpoint.
    const std::string sourceBeforeFaults = Read(raceSourcePath);
    const auto faultIdentity = fasticc::QueryFileIdentity(raceSourcePath.wstring());
    const auto assertCheckpointFault = [&](Injection fault,
        const wchar_t* expectedStage, DWORD expectedCode) {
        injection = fault;
        injected = false;
        faultStageHandle = INVALID_HANDLE_VALUE;
        faultMappingHandle = INVALID_HANDLE_VALUE;
        const auto result = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            raceSourcePath.wstring(), (root / L"undo").wstring(), &faultIdentity);
        injection = Injection::None;
        faultStageHandle = INVALID_HANDLE_VALUE;
        faultMappingHandle = INVALID_HANDLE_VALUE;
        assert(injected);
        assert(!result.Succeeded());
        assert(result.stage == expectedStage);
        assert(result.errorCode == expectedCode);
        assert(!result.error.empty());
        assert(result.attempts.size() == 2u);
        assert(!result.attempts[0].fallback && result.attempts[0].stage == expectedStage &&
            result.attempts[0].errorCode == expectedCode);
        assert(result.attempts[1].fallback && result.attempts[1].stage == expectedStage &&
            result.attempts[1].errorCode == expectedCode);
        assert(result.backupPath.empty() && result.mappingPath.empty());
        assert(std::filesystem::exists(raceSourcePath));
        assert(Read(raceSourcePath) == sourceBeforeFaults);
    };
    assertCheckpointFault(
        Injection::CheckpointSecurityRead, L"source-security", ERROR_ACCESS_DENIED);
    assertCheckpointFault(
        Injection::CheckpointStageCreate, L"stage-create", ERROR_ACCESS_DENIED);
    assertCheckpointFault(
        Injection::CheckpointStageWrite, L"stage-write", ERROR_WRITE_FAULT);
    assertCheckpointFault(
        Injection::CheckpointStageFlush, L"stage-flush", ERROR_WRITE_FAULT);

    // Mapping persistence happens after the independent checkpoint has been
    // published. A mapping write fault must retain both artifacts and its
    // receipt; it must not silently retry into fallback or report success.
    injection = Injection::CheckpointMappingWrite;
    injected = false;
    faultStageHandle = INVALID_HANDLE_VALUE;
    faultMappingHandle = INVALID_HANDLE_VALUE;
    const auto mappingFault = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        raceSourcePath.wstring(), (root / L"undo").wstring(), &faultIdentity);
    injection = Injection::None;
    faultStageHandle = INVALID_HANDLE_VALUE;
    faultMappingHandle = INVALID_HANDLE_VALUE;
    assert(injected);
    assert(!mappingFault.Succeeded());
    assert(mappingFault.stage == L"mapping");
    assert(mappingFault.errorCode == ERROR_WRITE_FAULT);
    assert(!mappingFault.error.empty());
    assert(mappingFault.attempts.size() == 1u);
    assert(!mappingFault.attempts.front().fallback &&
        mappingFault.attempts.front().stage == L"mapping" &&
        mappingFault.attempts.front().errorCode == ERROR_WRITE_FAULT);
    assert(!mappingFault.backupPath.empty() && !mappingFault.mappingPath.empty());
    assert(std::filesystem::exists(mappingFault.backupPath));
    assert(std::filesystem::exists(mappingFault.mappingPath));
    assert(mappingFault.checkpointIdentity.valid && mappingFault.checkpointIdentity.hasStableFileId);
    assert(!mappingFault.Succeeded());
    assert(Read(mappingFault.backupPath) == sourceBeforeFaults);
    assert(Read(raceSourcePath) == sourceBeforeFaults);

    // An open writable handle prevents a raceSourcePath commit; no sharing fallback.
    Write(raceSourcePath, "locked");
    Write(raceStagePath, "edited");
    const auto lockedIdentity = fasticc::QueryFileIdentity(raceSourcePath.wstring());
    writer = CreateFileW(raceSourcePath.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(writer != INVALID_HANDLE_VALUE);
    const auto locked = fasticc::FileCommitTransaction::ReplaceSource(
        raceSourcePath.wstring(), raceStagePath.wstring(), &lockedIdentity, false);
    assert(!locked.committed && Read(raceSourcePath) == "locked");
    CloseHandle(writer);

    // A ReplaceSource source-lock failure happens before the transaction can
    // acquire its normal stage handle. Mainline retains the stage and reports
    // it to the owner, even with a captured identity. The owner can perform
    // identity-bound cleanup; no pathname is silently deleted here.
    const auto earlyLockedSource = makeSource(L"early-locked-source.bin", "early-locked");
    const auto earlyOwnedStage = makeSource(L"early-owned-stage.bin", "early-edited");
    const auto earlySourceIdentity = fasticc::QueryFileIdentity(earlyLockedSource.wstring());
    const auto earlyStageIdentity = fasticc::QueryFileIdentity(earlyOwnedStage.wstring());
    HANDLE earlyLock = CreateFileW(
        earlyLockedSource.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(earlyLock != INVALID_HANDLE_VALUE);
    const auto earlyOwnedResult = fasticc::FileCommitTransaction::ReplaceSource(
        earlyLockedSource.wstring(), earlyOwnedStage.wstring(), &earlySourceIdentity, false,
        &earlyStageIdentity);
    assert(!earlyOwnedResult.committed && earlyOwnedResult.stagedPath == earlyOwnedStage.wstring());
    assert(Read(earlyLockedSource) == "early-locked");
    assert(Read(earlyOwnedStage) == "early-edited");
    CloseHandle(earlyLock);

    const auto earlyRetainedSource = makeSource(L"early-retained-source.bin", "early-retained");
    const auto earlyRetainedStage = makeSource(L"early-retained-stage.bin", "retained-edited");
    const auto earlyRetainedIdentity = fasticc::QueryFileIdentity(earlyRetainedSource.wstring());
    earlyLock = CreateFileW(
        earlyRetainedSource.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(earlyLock != INVALID_HANDLE_VALUE);
    const auto earlyRetainedResult = fasticc::FileCommitTransaction::ReplaceSource(
        earlyRetainedSource.wstring(), earlyRetainedStage.wstring(), &earlyRetainedIdentity, false);
    assert(!earlyRetainedResult.committed &&
        earlyRetainedResult.stagedPath == earlyRetainedStage.wstring());
    assert(Read(earlyRetainedSource) == "early-retained");
    assert(Read(earlyRetainedStage) == "retained-edited");
    CloseHandle(earlyLock);

    // Even with an expected identity, a stage pathname claimed by another
    // object must be retained rather than deleting the claimant.
    const auto claimedSource = makeSource(L"claimed-stage-source.bin", "claimed-source");
    const auto claimedStage = makeSource(L"claimed-stage.bin", "owned-stage");
    const auto claimedOutsider = makeSource(L"claimed-stage-outsider.bin", "third-party-stage");
    const auto claimedStageIdentity = fasticc::QueryFileIdentity(claimedStage.wstring());
    assert(MoveFileExW(
        claimedOutsider.c_str(), claimedStage.c_str(), MOVEFILE_REPLACE_EXISTING));
    const auto claimedSourceIdentity = fasticc::QueryFileIdentity(claimedSource.wstring());
    earlyLock = CreateFileW(
        claimedSource.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(earlyLock != INVALID_HANDLE_VALUE);
    const auto claimedResult = fasticc::FileCommitTransaction::ReplaceSource(
        claimedSource.wstring(), claimedStage.wstring(), &claimedSourceIdentity, false,
        &claimedStageIdentity);
    assert(!claimedResult.committed && claimedResult.stagedPath == claimedStage.wstring());
    assert(Read(claimedStage) == "third-party-stage");
    CloseHandle(earlyLock);

    // A stage sharing conflict must also report the retained stage path; no
    // path-based cleanup is allowed while another handle owns the object.
    const auto lockedStageSource = makeSource(L"locked-stage-source.bin", "source");
    const auto lockedStage = makeSource(L"locked-stage.bin", "stage");
    const auto lockedStageIdentity = fasticc::QueryFileIdentity(lockedStage.wstring());
    HANDLE stageLock = CreateFileW(
        lockedStage.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(stageLock != INVALID_HANDLE_VALUE);
    const auto lockedStageResult = fasticc::FileCommitTransaction::PublishNew(
        lockedStage.wstring(), (root / L"locked-stage-destination.bin").wstring(),
        &lockedStageIdentity);
    assert(!lockedStageResult.committed &&
        lockedStageResult.stagedPath == lockedStage.wstring());
    assert(Read(lockedStage) == "stage");
    CloseHandle(stageLock);

    // Replacing bytes preserves ordinary attributes, creation time and DACL
    // inheritance protection instead of inheriting the stage's defaults.
    const auto metadataSource = makeSource(L"metadata-source.bin", "before");
    const auto metadataStage = makeSource(L"metadata-stage.bin", "after");
    HANDLE metadata = CreateFileW(metadataSource.c_str(), FILE_WRITE_ATTRIBUTES | READ_CONTROL | WRITE_DAC,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(metadata != INVALID_HANDLE_VALUE);
    FILETIME creation{};
    GetSystemTimeAsFileTime(&creation);
    creation.dwHighDateTime -= 1u;
    assert(SetFileTime(metadata, &creation, nullptr, nullptr));
    DWORD securityBytes = 0u;
    GetKernelObjectSecurity(metadata, DACL_SECURITY_INFORMATION, nullptr, 0u, &securityBytes);
    std::vector<BYTE> descriptor(securityBytes);
    assert(GetKernelObjectSecurity(metadata, DACL_SECURITY_INFORMATION,
        descriptor.data(), securityBytes, &securityBytes));
    assert(SetKernelObjectSecurity(metadata,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, descriptor.data()));
    assert(GetKernelObjectSecurity(metadata, DACL_SECURITY_INFORMATION,
        descriptor.data(), securityBytes, &securityBytes));
    SECURITY_DESCRIPTOR_CONTROL originalControl{};
    DWORD originalRevision = 0u;
    assert(GetSecurityDescriptorControl(descriptor.data(), &originalControl, &originalRevision));
    CloseHandle(metadata);
    assert(SetFileAttributesW(metadataSource.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE));
    const auto metadataExpected = fasticc::QueryFileIdentity(metadataSource.wstring());
    const auto metadataResult = fasticc::FileCommitTransaction::ReplaceSource(
        metadataSource.wstring(), metadataStage.wstring(), &metadataExpected, false);
    assert(metadataResult.committed && Read(metadataSource) == "after");
    assert((GetFileAttributesW(metadataSource.c_str()) & FILE_ATTRIBUTE_HIDDEN) != 0u);
    metadata = CreateFileW(metadataSource.c_str(), FILE_READ_ATTRIBUTES | READ_CONTROL,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(metadata != INVALID_HANDLE_VALUE);
    FILETIME actualCreation{};
    assert(GetFileTime(metadata, &actualCreation, nullptr, nullptr));
    assert(CompareFileTime(&creation, &actualCreation) == 0);
    GetKernelObjectSecurity(metadata, DACL_SECURITY_INFORMATION, nullptr, 0u, &securityBytes);
    descriptor.resize(securityBytes);
    assert(GetKernelObjectSecurity(metadata, DACL_SECURITY_INFORMATION,
        descriptor.data(), securityBytes, &securityBytes));
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0u;
    assert(GetSecurityDescriptorControl(descriptor.data(), &control, &revision));
    assert((control & SE_DACL_PROTECTED) == (originalControl & SE_DACL_PROTECTED));
    CloseHandle(metadata);

    // An unsupported metadata stream is refused without losing it.
    Write(raceSourcePath, "with-stream");
    Write(raceSourcePath.wstring() + L":test-stream", "retained-stream");
    Write(raceStagePath, "edited");
    const auto streamIdentity = fasticc::QueryFileIdentity(raceSourcePath.wstring());
    const auto streams = fasticc::FileCommitTransaction::ReplaceSource(
        raceSourcePath.wstring(), raceStagePath.wstring(), &streamIdentity, false);
    assert(!streams.committed && Read(raceSourcePath) == "with-stream");
    assert(Read(raceSourcePath.wstring() + L":test-stream") == "retained-stream");
    // Root is constructed directly beneath this test's project artifact root.
    std::filesystem::remove_all(root);
}
