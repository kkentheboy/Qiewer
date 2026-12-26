#include "file_commit_transaction.h"
#include "file_identity.h"

#include <aclapi.h>
#include <sddl.h>
#include <windows.h>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cwchar>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

class ScopedEnvironmentVariable {
public:
    ScopedEnvironmentVariable(const wchar_t* name, const wchar_t* value) : name_(name) {
        const DWORD required = GetEnvironmentVariableW(name_.c_str(), nullptr, 0u);
        if (required > 0u) {
            std::vector<wchar_t> buffer(required, L'\0');
            const DWORD copied = GetEnvironmentVariableW(
                name_.c_str(), buffer.data(), required);
            if (copied > 0u && copied < required) {
                previous_.assign(buffer.data(), copied);
                hadPrevious_ = true;
            }
        }
        assert(SetEnvironmentVariableW(name_.c_str(), value) != FALSE);
    }

    ~ScopedEnvironmentVariable() {
        SetEnvironmentVariableW(
            name_.c_str(), hadPrevious_ ? previous_.c_str() : nullptr);
    }

private:
    std::wstring name_;
    std::wstring previous_;
    bool hadPrevious_ = false;
};

struct OwnerDaclSnapshot {
    std::vector<BYTE> bytes;
    std::vector<BYTE> ownerBytes;
    std::vector<BYTE> daclBytes;
    bool daclPresent = false;
    bool daclProtected = false;
};

OwnerDaclSnapshot CaptureOwnerAndDacl(const std::filesystem::path& path) {
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD status = GetNamedSecurityInfoW(
        const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
        &owner, nullptr, &dacl, nullptr, &descriptor);
    assert(status == ERROR_SUCCESS);
    assert(descriptor != nullptr);
    const DWORD length = GetSecurityDescriptorLength(descriptor);
    assert(length > 0u);
    OwnerDaclSnapshot snapshot;
    const auto* begin = reinterpret_cast<const BYTE*>(descriptor);
    snapshot.bytes.assign(begin, begin + length);
    DWORD revision = 0u;
    SECURITY_DESCRIPTOR_CONTROL control = 0u;
    assert(GetSecurityDescriptorControl(descriptor, &control, &revision) != FALSE);
    snapshot.daclProtected = (control & SE_DACL_PROTECTED) != 0u;
    assert(owner != nullptr && IsValidSid(owner) != FALSE);
    const DWORD ownerLength = GetLengthSid(owner);
    assert(ownerLength > 0u);
    const auto* ownerBegin = reinterpret_cast<const BYTE*>(owner);
    snapshot.ownerBytes.assign(ownerBegin, ownerBegin + ownerLength);
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    assert(GetSecurityDescriptorDacl(
        descriptor, &daclPresent, &dacl, &daclDefaulted) != FALSE);
    snapshot.daclPresent = daclPresent != FALSE;
    if (snapshot.daclPresent) {
        assert(dacl != nullptr && IsValidAcl(dacl) != FALSE);
        ACL_SIZE_INFORMATION aclSize{};
        assert(GetAclInformation(
            dacl, &aclSize, sizeof(aclSize), AclSizeInformation) != FALSE);
        assert(aclSize.AclBytesInUse > 0u);
        const auto* daclBegin = reinterpret_cast<const BYTE*>(dacl);
        snapshot.daclBytes.assign(daclBegin, daclBegin + aclSize.AclBytesInUse);
    }
    assert(LocalFree(descriptor) == nullptr);
    return snapshot;
}

void SetDifferentProjectOwnedDacl(const std::filesystem::path& path) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    // Make the fixture ACL inheritable so the independently created restore
    // stage actually receives a different DACL from the checkpoint source.
    // The previous non-inheritable ACE changed only the parent directory and
    // therefore left the child stage with the same inherited descriptor.
    assert(ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;OICI;FA;;;WD)", SDDL_REVISION_1, &descriptor, nullptr) != FALSE);
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    assert(GetSecurityDescriptorDacl(
        descriptor, &daclPresent, &dacl, &daclDefaulted) != FALSE);
    assert(daclPresent != FALSE && dacl != nullptr);
    const DWORD status = SetNamedSecurityInfoW(
        const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION, nullptr, nullptr, dacl, nullptr);
    assert(LocalFree(descriptor) == nullptr);
    assert(status == ERROR_SUCCESS);
}

void SetProtectedProjectOwnedDacl(const std::filesystem::path& path) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    assert(ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;;FA;;;WD)", SDDL_REVISION_1, &descriptor, nullptr) != FALSE);
    BOOL daclPresent = FALSE;
    BOOL daclDefaulted = FALSE;
    PACL dacl = nullptr;
    assert(GetSecurityDescriptorDacl(
        descriptor, &daclPresent, &dacl, &daclDefaulted) != FALSE);
    assert(daclPresent != FALSE && dacl != nullptr);
    const DWORD status = SetNamedSecurityInfoW(
        const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        nullptr, nullptr, dacl, nullptr);
    assert(LocalFree(descriptor) == nullptr);
    assert(status == ERROR_SUCCESS);
}

void WriteBytes(const std::filesystem::path& path, const std::string& value) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    assert(stream.good());
    stream.write(value.data(), static_cast<std::streamsize>(value.size()));
    stream.close();
    assert(stream.good());
}

void WriteWideBytes(const std::filesystem::path& path, const std::wstring& value) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    assert(stream.good());
    stream.write(reinterpret_cast<const char*>(value.data()),
        static_cast<std::streamsize>(value.size() * sizeof(wchar_t)));
    stream.close();
    assert(stream.good());
}

void AppendWideBytes(const std::filesystem::path& path, const std::wstring& value) {
    std::ofstream stream(path, std::ios::binary | std::ios::app);
    assert(stream.good());
    stream.write(reinterpret_cast<const char*>(value.data()),
        static_cast<std::streamsize>(value.size() * sizeof(wchar_t)));
    stream.close();
    assert(stream.good());
}

std::wstring JournalFrame(const std::wstring& payload) {
    return L"QIEWER_JOURNAL_FRAME_V1\nlength=" + std::to_wstring(payload.size()) +
        L"\n" + payload + L"\nQIEWER_JOURNAL_FRAME_END_V1\n";
}

void AppendPersistedIdentity(
    std::wstring& text,
    const wchar_t* prefix,
    const fasticc::FileIdentityRecord& identity) {
    const std::wstring name(prefix ? prefix : L"");
    text += name + L"_valid=" + (identity.valid ? L"1" : L"0") + L"\r\n";
    text += name + L"_stable=" + (identity.hasStableFileId ? L"1" : L"0") + L"\r\n";
    if (!identity.valid || !identity.hasStableFileId) return;
    text += name + L"_volume=" + std::to_wstring(identity.volumeSerialNumber) + L"\r\n";
    text += name + L"_fileid=" + std::to_wstring(identity.fileIndex) + L"\r\n";
    text += name + L"_size=" + std::to_wstring(identity.fileSize) + L"\r\n";
    text += name + L"_lastwrite_high=" +
        std::to_wstring(identity.lastWrite.dwHighDateTime) + L"\r\n";
    text += name + L"_lastwrite_low=" +
        std::to_wstring(identity.lastWrite.dwLowDateTime) + L"\r\n";
}

std::string ReadBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    assert(stream.good());
    return std::string(
        std::istreambuf_iterator<char>(stream),
        std::istreambuf_iterator<char>());
}

std::wstring QuoteCommandLineArg(const std::wstring& value) {
    // The test paths and event names are generated locally and cannot contain
    // quotes.  Keep the command line construction explicit so CreateProcessW
    // receives one argument for every path even when the checkout has spaces.
    return L"\"" + value + L"\"";
}

std::wstring TestExecutablePath() {
    std::vector<wchar_t> buffer(32768u, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0u || length >= buffer.size()) return {};
    return std::wstring(buffer.data(), length);
}

int RunReplaceChild(int argc, wchar_t** argv) {
    if (argc < 5) return 2;
    const std::wstring source = argv[2];
    const std::wstring staged = argv[3];
    const std::wstring eventName = argv[4];
    const bool preserveTimes = argc >= 6 &&
        std::wcscmp(argv[5], L"preserve-times") == 0;
    if (SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", L"1") == FALSE ||
        SetEnvironmentVariableW(
            L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT", eventName.c_str()) == FALSE ||
        SetEnvironmentVariableW(
            L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS", L"70000") == FALSE) {
        return 3;
    }
    const fasticc::FileIdentityRecord expected = fasticc::QueryFileIdentity(source);
    if (!expected.valid || !expected.hasStableFileId) return 4;
    const auto result = fasticc::FileCommitTransaction::ReplaceSource(
        source, staged, &expected, preserveTimes);
    return result.committed ? 0 : 5;
}

int RunRecycleChild(int argc, wchar_t** argv) {
    if (argc < 4) return 2;
    const std::wstring source = argv[2];
    const std::wstring eventName = argv[3];
    const fasticc::FileIdentityRecord expected = fasticc::QueryFileIdentity(source);
    if (!expected.valid || !expected.hasStableFileId) return 3;
    const auto result = fasticc::FileCommitTransaction::RecycleSource(
        source, &expected,
        [&](const std::wstring&) {
            HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName.c_str());
            if (event == nullptr) return false;
            const BOOL signaled = SetEvent(event);
            CloseHandle(event);
            if (signaled == FALSE) return false;
            Sleep(70000u);
            return false;
        });
    return result.recycled ? 0 : 5;
}

#if !defined(QIEWER_ENABLE_TEST_HOOKS)
bool CompleteChildWithoutSignal(
    const std::wstring& commandLine, HANDLE event, const std::wstring& workingDirectory) {
    std::vector<wchar_t> command(commandLine.begin(), commandLine.end());
    command.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT, nullptr, workingDirectory.c_str(), &startup, &process))
        return false;
    const bool finished = WaitForSingleObject(process.hProcess, 10000u) == WAIT_OBJECT_0;
    DWORD exitCode = STILL_ACTIVE;
    const bool gotExit = finished && GetExitCodeProcess(process.hProcess, &exitCode);
    if (!finished) {
        TerminateProcess(process.hProcess, 0xC000013Au);
        WaitForSingleObject(process.hProcess, 10000u);
    }
    const bool ignored = WaitForSingleObject(event, 0u) == WAIT_TIMEOUT;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return finished && gotExit && exitCode == 0u && ignored;
}
#endif

bool InterruptChildAtEvent(
    const std::wstring& commandLine,
    HANDLE event,
    const std::wstring& workingDirectory) {
    std::vector<wchar_t> command(commandLine.begin(), commandLine.end());
    command.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(
            nullptr, command.data(), nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT, nullptr, workingDirectory.c_str(),
            &startup, &process) == FALSE) {
        return false;
    }

    const bool eventObserved = WaitForSingleObject(event, 10000u) == WAIT_OBJECT_0;
    // The parent owns this PROCESS_INFORMATION and terminates only the child
    // created above.  No process lookup or broad process cleanup is involved.
    if (WaitForSingleObject(process.hProcess, 0u) != WAIT_OBJECT_0)
        TerminateProcess(process.hProcess, 0xC000013Au);
    const bool stopped = WaitForSingleObject(process.hProcess, 10000u) == WAIT_OBJECT_0;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return eventObserved && stopped;
}

} // namespace

int RunTransactionParentTest() {
    // Native recycle admission must reject invalid input and an already
    // cancelled request before opening a path, initializing COM, or invoking
    // any Shell operation.  These checks are intentionally non-destructive;
    // the real native recycle round-trip remains an explicit manual probe.
    const auto invalidNativeRecycle = fasticc::FileCommitTransaction::RecycleNativeSource(
        L"", nullptr);
    assert(!invalidNativeRecycle.recycled);
    assert(invalidNativeRecycle.errorCode == ERROR_INVALID_PARAMETER);
    fasticc::FileIdentityRecord nativeCancelledIdentity{};
    nativeCancelledIdentity.valid = true;
    nativeCancelledIdentity.hasStableFileId = true;
    nativeCancelledIdentity.volumeSerialNumber = 1u;
    nativeCancelledIdentity.fileIndex = 1u;
    const auto cancelledNativeRecycle = fasticc::FileCommitTransaction::RecycleNativeSource(
        L"unused-native-recycle-admission-path.bin", &nativeCancelledIdentity, nullptr,
        []() { return true; });
    assert(!cancelledNativeRecycle.recycled);
    assert(cancelledNativeRecycle.errorCode == ERROR_CANCELLED);
    assert(cancelledNativeRecycle.recoveryPath.empty());
    {
        ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        bool cancellationChecked = false;
        const auto controlledNativeRecycle = fasticc::FileCommitTransaction::RecycleNativeSource(
            L"unused-native-recycle-controlled-path.bin", &nativeCancelledIdentity, nullptr,
            [&]() { cancellationChecked = true; return true; });
        assert(!controlledNativeRecycle.recycled);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        // Controlled builds reject the request before cancellation or Shell access.
        assert(controlledNativeRecycle.errorCode == ERROR_NOT_SUPPORTED);
        assert(!cancellationChecked);
#else
        // Production ignores the marker. Cancellation prevents any Shell access.
        assert(controlledNativeRecycle.errorCode == ERROR_CANCELLED);
        assert(cancellationChecked);
#endif
        assert(controlledNativeRecycle.recoveryPath.empty());
    }

    // Keep all test-created files under this checkout's ignored output tree.
    // CTest starts from build/, while direct execution commonly starts from
    // the project root; normalize both cases before creating the per-run leaf.
    std::filesystem::path sourceFile = std::filesystem::path(__FILE__);
    if (!sourceFile.is_absolute()) sourceFile = std::filesystem::absolute(sourceFile);
    std::filesystem::path projectRoot = sourceFile.parent_path().parent_path().parent_path();
    if (!std::filesystem::exists(projectRoot / L"src")) {
        projectRoot = std::filesystem::current_path();
        if (projectRoot.filename() == L"build") projectRoot = projectRoot.parent_path();
    }
    const std::filesystem::path root = projectRoot / L"out" /
        (L"qiewer_file_commit_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
         std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(root);

    // A first launch has no fallback Undo directory. Absence is an empty
    // recovery set, not a malformed record that produces a startup warning.
    const auto absentRecovery = root / L"not-created" / L"Undo";
    if (!fasticc::FileCommitTransaction::DiscoverRecovery(absentRecovery.wstring()).empty()) {
        std::fputs("FAIL: absent optional recovery directory produced a record\n", stderr);
        return 1;
    }
    assert(!std::filesystem::exists(absentRecovery));
    assert(fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring()).empty());
    const auto nonDirectoryRecovery = root / L"not-a-recovery-directory.bin";
    WriteBytes(nonDirectoryRecovery, "preserve");
    const auto nonDirectoryRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(nonDirectoryRecovery.wstring());
    assert(!nonDirectoryRecords.empty());
    assert(nonDirectoryRecords.front().state == fasticc::FileCommitRecoveryState::Malformed);
    assert(ReadBytes(nonDirectoryRecovery) == "preserve");

    // Ordinary photo/file counts must not exhaust the recovery-artifact limit
    // or stop discovery before a real journal in the same large folder.
    const auto largeFolder = root / L"large-photo-folder";
    std::filesystem::create_directories(largeFolder);
    for (unsigned i = 0u; i < 1100u; ++i)
        WriteBytes(largeFolder / (L"photo-" + std::to_wstring(i) + L".jpg"), "ordinary");
    if (!fasticc::FileCommitTransaction::DiscoverRecovery(largeFolder.wstring()).empty()) {
        std::fputs("FAIL: ordinary files exhausted recovery-artifact budget\n", stderr);
        return 1;
    }
    const auto largeJournal = largeFolder / L"retained.journal";
    WriteBytes(largeJournal, "unknown retained record");
    const auto largeRecords = fasticc::FileCommitTransaction::DiscoverRecovery(largeFolder.wstring());
    assert(largeRecords.size() == 1u && largeRecords.front().journalPath == largeJournal.wstring());
    assert(ReadBytes(largeJournal) == "unknown retained record");
    const auto largeUndo = largeFolder / L".qiewer_undo";
    std::filesystem::create_directories(largeUndo);
    WriteBytes(largeUndo / L"child.journal", "unknown child record");
    assert(fasticc::FileCommitTransaction::DiscoverRecovery(largeFolder.wstring()).size() == 2u);
    const auto overflowFolder = root / L"recovery-overflow";
    std::filesystem::create_directories(overflowFolder);
    for (unsigned i = 0u; i < 1100u; ++i)
        WriteBytes(overflowFolder / (std::to_wstring(i) + L".journal"), "retained");
    const auto overflowRecords = fasticc::FileCommitTransaction::DiscoverRecovery(overflowFolder.wstring());
    assert(overflowRecords.size() < 1100u && std::any_of(overflowRecords.begin(), overflowRecords.end(),
        [](const auto& record) { return record.diagnostic.find(L"条目超过上限") != std::wstring::npos; }));
    assert(std::filesystem::exists(overflowFolder / L"1099.journal"));

    const std::filesystem::path source = root / L"source.bin";
    {
        const auto closeRoot = root / L"normal-close";
        std::filesystem::create_directory(closeRoot);
        const auto closeSource = closeRoot / L"source.bin";
        const auto closeStage = closeRoot / L"stage.bin";
        WriteBytes(closeSource, "original-close-bytes");
        const auto before = fasticc::QueryFileIdentity(closeSource.wstring());
        const auto checkpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            closeSource.wstring(), L"", &before);
        assert(checkpoint.Succeeded());
        WriteBytes(closeStage, "accepted-close-output");
        const auto stageIdentity = fasticc::QueryFileIdentity(closeStage.wstring());
        const auto published = fasticc::FileCommitTransaction::ReplaceSource(
            closeSource.wstring(), closeStage.wstring(), &before, false, &stageIdentity);
        assert(published.committed && published.error.empty());
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity, closeSource.wstring(), before));
        assert(ReadBytes(checkpoint.backupPath) == "original-close-bytes");
        HANDLE writer = CreateFileW(closeSource.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(writer != INVALID_HANDLE_VALUE);
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity,
            closeSource.wstring(), published.committedIdentity));
        CloseHandle(writer);
        const auto heldMap = checkpoint.mappingPath + L".held";
        assert(MoveFileW(checkpoint.mappingPath.c_str(), heldMap.c_str()));
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity,
            closeSource.wstring(), published.committedIdentity));
        assert(std::filesystem::exists(checkpoint.backupPath));
        assert(MoveFileW(heldMap.c_str(), checkpoint.mappingPath.c_str()));
        const auto undoDirectory = std::filesystem::path(checkpoint.backupPath).parent_path();
        const auto foreign = undoDirectory / L"unrelated.txt";
        WriteBytes(foreign, "keep unrelated data");
        assert(fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity,
            closeSource.wstring(), published.committedIdentity));
        assert(!std::filesystem::exists(checkpoint.backupPath));
        assert(!std::filesystem::exists(checkpoint.mappingPath));
        assert(ReadBytes(foreign) == "keep unrelated data");
        assert(ReadBytes(closeSource) == "accepted-close-output");
        assert(DeleteFileW(foreign.c_str()));
        const auto lastCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            closeSource.wstring(), L"", &published.committedIdentity);
        assert(lastCheckpoint.Succeeded());
        assert(fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            lastCheckpoint.backupPath, lastCheckpoint.checkpointIdentity,
            closeSource.wstring(), published.committedIdentity));
        assert(!std::filesystem::exists(undoDirectory));
        const auto externalCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            closeSource.wstring(), L"", &published.committedIdentity);
        assert(externalCheckpoint.Succeeded());
        WriteBytes(closeSource, "external change must retain recovery");
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            externalCheckpoint.backupPath, externalCheckpoint.checkpointIdentity,
            closeSource.wstring(), published.committedIdentity));
        assert(std::filesystem::exists(externalCheckpoint.backupPath));
        assert(std::filesystem::exists(externalCheckpoint.mappingPath));
    }
    {
        const auto splitRoot = root / L"split-normal-close";
        std::filesystem::create_directory(splitRoot);
        const auto original = splitRoot / L"original.bin";
        const auto first = splitRoot / L"slice01.bin";
        const auto second = splitRoot / L"slice02.bin";
        WriteBytes(original, "original split bytes");
        const auto checkpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(original.wstring(), L"");
        assert(checkpoint.Succeeded());
        WriteBytes(first, "first published slice");
        WriteBytes(second, "second published slice");
        const std::vector<std::pair<std::wstring, fasticc::FileIdentityRecord>> outputs{
            {first.wstring(), fasticc::QueryFileIdentity(first.wstring())},
            {second.wstring(), fasticc::QueryFileIdentity(second.wstring())}};
        assert(fasticc::FileCommitTransaction::DeleteOwnedFile(original.wstring(), checkpoint.sourceIdentity));
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity,
            std::vector<std::pair<std::wstring, fasticc::FileIdentityRecord>>{}));
        auto wrongOutput = outputs;
        wrongOutput.back().second = outputs.front().second;
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity, wrongOutput));
        HANDLE writer = CreateFileW(second.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        assert(writer != INVALID_HANDLE_VALUE);
        assert(!fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity, outputs));
        assert(ReadBytes(checkpoint.backupPath) == "original split bytes");
        CloseHandle(writer);
        assert(fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
            checkpoint.backupPath, checkpoint.checkpointIdentity, outputs));
        assert(!std::filesystem::exists(std::filesystem::path(checkpoint.backupPath).parent_path()));
        assert(ReadBytes(first) == "first published slice" && ReadBytes(second) == "second published slice");
    }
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
    assert(backup.checkpointIdentity.valid && backup.checkpointIdentity.hasStableFileId);
    assert(fasticc::SameFileIdentity(backup.checkpointIdentity, backupIdentity));
    assert(sourceIdentity.valid && sourceIdentity.hasStableFileId);
    assert(backupIdentity.volumeSerialNumber != sourceIdentity.volumeSerialNumber ||
           backupIdentity.fileIndex != sourceIdentity.fileIndex);
    assert(!backup.mappingPath.empty());
    assert(std::filesystem::exists(backup.mappingPath));
    const auto mappingAfterCreate = fasticc::QueryFileIdentity(backup.mappingPath);
    assert(backup.mappingIdentity.valid && backup.mappingIdentity.hasStableFileId);
    assert(fasticc::SameFileIdentity(backup.mappingIdentity, mappingAfterCreate));

    // A checkpoint must preserve a source-owned protected DACL even when both
    // the source sibling root and the fallback root have different inherited
    // ACLs.  The expected success here is the regression reproduction: the
    // old byte-copy stage inherited each destination parent ACL and was then
    // rejected by the source/stage Owner+DACL comparison.
    const auto aclCheckpointSourceParent = root / L"acl-checkpoint-source-parent";
    const auto aclCheckpointSource = aclCheckpointSourceParent / L"source.bin";
    const auto aclCheckpointFallback = root / L"acl-checkpoint-fallback";
    const auto aclCheckpointRestoreParent = root / L"acl-checkpoint-restore-parent";
    const auto aclCheckpointRestoreDestination =
        aclCheckpointRestoreParent / L"restored.bin";
    std::filesystem::create_directories(aclCheckpointSourceParent);
    std::filesystem::create_directories(aclCheckpointFallback);
    std::filesystem::create_directories(aclCheckpointRestoreParent);
    WriteBytes(aclCheckpointSource, "protected-acl-checkpoint");
    const auto aclCheckpointSiblingOccupant = aclCheckpointSourceParent / L".qiewer_undo";
    WriteBytes(aclCheckpointSiblingOccupant, "sibling-path-is-not-a-directory");
    SetProtectedProjectOwnedDacl(aclCheckpointSource);
    SetDifferentProjectOwnedDacl(aclCheckpointFallback);
    SetDifferentProjectOwnedDacl(aclCheckpointRestoreParent);
    const auto aclCheckpointSourceIdentity =
        fasticc::QueryFileIdentity(aclCheckpointSource.wstring());
    const auto aclCheckpointSourceMetadata = CaptureOwnerAndDacl(aclCheckpointSource);
    const auto aclCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        aclCheckpointSource.wstring(), aclCheckpointFallback.wstring(),
        &aclCheckpointSourceIdentity);
    assert(aclCheckpoint.Succeeded());
    assert(aclCheckpoint.attempts.size() == 1u);
    assert(!aclCheckpoint.attempts.front().fallback &&
        aclCheckpoint.attempts.front().stage == L"sibling-directory");
    assert(ReadBytes(aclCheckpoint.backupPath) == "protected-acl-checkpoint");
    const auto aclCheckpointMetadata = CaptureOwnerAndDacl(aclCheckpoint.backupPath);
    assert(aclCheckpointMetadata.ownerBytes == aclCheckpointSourceMetadata.ownerBytes);
    assert(aclCheckpointMetadata.daclPresent == aclCheckpointSourceMetadata.daclPresent);
    assert(aclCheckpointMetadata.daclBytes == aclCheckpointSourceMetadata.daclBytes);
    assert(aclCheckpointMetadata.daclProtected == aclCheckpointSourceMetadata.daclProtected);
    const auto aclCheckpointRestore = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        aclCheckpoint.backupPath, aclCheckpointRestoreDestination.wstring(),
        aclCheckpoint.checkpointIdentity);
    assert(aclCheckpointRestore.committed);
    assert(ReadBytes(aclCheckpointRestoreDestination) == "protected-acl-checkpoint");
    const auto aclCheckpointRestoreMetadata =
        CaptureOwnerAndDacl(aclCheckpointRestoreDestination);
    assert(aclCheckpointRestoreMetadata.ownerBytes == aclCheckpointSourceMetadata.ownerBytes);
    assert(aclCheckpointRestoreMetadata.daclPresent == aclCheckpointSourceMetadata.daclPresent);
    assert(aclCheckpointRestoreMetadata.daclBytes == aclCheckpointSourceMetadata.daclBytes);
    assert(aclCheckpointRestoreMetadata.daclProtected == aclCheckpointSourceMetadata.daclProtected);
    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        aclCheckpoint.backupPath, aclCheckpoint.checkpointIdentity));
    assert(DeleteFileW(aclCheckpointRestoreDestination.c_str()) != FALSE);
    assert(DeleteFileW(aclCheckpointSiblingOccupant.c_str()) != FALSE);
    assert(DeleteFileW(aclCheckpointSource.c_str()) != FALSE);

    // A restart-style discovery is read-only.  The persisted mapping carries
    // both the source and checkpoint identities and is sufficient for the
    // explicit no-overwrite recovery API after the original name is absent.
    const auto recoverableSource = root / L"recoverable-source.bin";
    WriteBytes(recoverableSource, "recoverable-before");
    const auto recoverableIdentity = fasticc::QueryFileIdentity(recoverableSource.wstring());
    const auto recoverableBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        recoverableSource.wstring(), fallbackUndo.wstring(), &recoverableIdentity);
    assert(recoverableBackup.Succeeded());
    assert(DeleteFileW(recoverableSource.c_str()) != FALSE);
    const auto discoveredBeforeRestore =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto discoveredIt = std::find_if(
        discoveredBeforeRestore.begin(), discoveredBeforeRestore.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.mappingPath == recoverableBackup.mappingPath;
        });
    assert(discoveredIt != discoveredBeforeRestore.end());
    assert(discoveredIt->hasMapping && discoveredIt->hasJournal == false);
    assert(discoveredIt->state == fasticc::FileCommitRecoveryState::Prepared);
    assert(fasticc::SameFileIdentity(
        discoveredIt->checkpointIdentity, recoverableBackup.checkpointIdentity));
    const auto explicitRestore = fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
        *discoveredIt, recoverableBackup.checkpointIdentity);
    assert(explicitRestore.committed);
    assert(ReadBytes(recoverableSource) == "recoverable-before");
    assert(!std::filesystem::exists(recoverableBackup.mappingPath));
    const auto discoveredAfterRestore =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    for (const auto& record : discoveredAfterRestore)
        assert(record.mappingPath != recoverableBackup.mappingPath);
    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        recoverableBackup.backupPath, recoverableBackup.checkpointIdentity));

    // An existing target is diagnosed as an occupant and cannot be replaced
    // by an explicit restore.  The foreign object remains byte-for-byte intact.
    const auto occupiedRecoverySource = root / L"occupied-recovery-source.bin";
    WriteBytes(occupiedRecoverySource, "occupied-original");
    const auto occupiedRecoveryIdentity = fasticc::QueryFileIdentity(occupiedRecoverySource.wstring());
    const auto occupiedRecoveryBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        occupiedRecoverySource.wstring(), fallbackUndo.wstring(), &occupiedRecoveryIdentity);
    assert(occupiedRecoveryBackup.Succeeded());
    assert(DeleteFileW(occupiedRecoverySource.c_str()) != FALSE);
    WriteBytes(occupiedRecoverySource, "foreign-target");
    const auto occupiedRecords = fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto occupiedIt = std::find_if(
        occupiedRecords.begin(), occupiedRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.mappingPath == occupiedRecoveryBackup.mappingPath;
        });
    assert(occupiedIt != occupiedRecords.end());
    assert(occupiedIt->state == fasticc::FileCommitRecoveryState::TargetOccupied);
    const auto occupiedExplicitRestore = fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
        *occupiedIt, occupiedRecoveryBackup.checkpointIdentity);
    assert(!occupiedExplicitRestore.committed);
    assert(ReadBytes(occupiedRecoverySource) == "foreign-target");
    assert(DeleteFileW(occupiedRecoverySource.c_str()) != FALSE);
    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        occupiedRecoveryBackup.backupPath, occupiedRecoveryBackup.checkpointIdentity));

    // Unknown/legacy journals are surfaced as diagnostics and are never
    // removed as a side effect of discovery.
    const auto legacyJournal = root / L".qiewer_replace_legacy.journal";
    WriteWideBytes(legacyJournal,
        L"QIEWER_REPLACE_V1\r\nsource=" + source.wstring() +
        L"\r\nrecovery=" + (root / L"legacy.recovery").wstring() +
        L"\r\nstage=" + (root / L"legacy.stage").wstring() + L"\r\n");
    const auto sentinelJournal = root / L".qiewer_unknown.sentinel.journal";
    WriteWideBytes(sentinelJournal, L"QIEWER_UNKNOWN\r\nkeep=1\r\n");
    const auto legacyRecords = fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    bool sawLegacy = false;
    bool sawSentinel = false;
    for (const auto& record : legacyRecords) {
        sawLegacy = sawLegacy || record.journalPath == legacyJournal.wstring();
        sawSentinel = sawSentinel || record.journalPath == sentinelJournal.wstring();
        if (record.journalPath == legacyJournal.wstring()) {
            assert(record.legacy && record.version == 0u);
            assert(record.state == fasticc::FileCommitRecoveryState::Legacy);
        }
    }
    assert(sawLegacy && sawSentinel);
    assert(std::filesystem::exists(legacyJournal));
    assert(std::filesystem::exists(sentinelJournal));

    // A durable recycle intent can precede the source rename. Its absent
    // staging path is not a missing source when the original still matches.
    {
        const auto intentSource = root / L"prepared-intent-source.bin";
        const auto staging = root / L"prepared-intent.staging";
        const auto journal = root / L"prepared-intent.journal";
        WriteBytes(intentSource, "original-not-moved");
        const auto identity = fasticc::QueryFileIdentity(intentSource.wstring());
        std::wstring text = L"QIEWER_RECYCLE_V2\r\nversion=2\r\nstage=prepared\r\nsource=" +
            intentSource.wstring() + L"\r\nstaging=" + staging.wstring() + L"\r\n";
        AppendPersistedIdentity(text, L"original", identity);
        AppendPersistedIdentity(text, L"prepared", identity);
        WriteWideBytes(journal, text);
        const auto records = fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
        const auto found = std::find_if(records.begin(), records.end(), [&](const auto& record) {
            return record.journalPath == journal.wstring();
        });
        assert(found != records.end());
        assert(found->state == fasticc::FileCommitRecoveryState::Prepared);
        assert(!found->originalPathMissing);
        assert(!fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(*found, identity).committed);
        assert(ReadBytes(intentSource) == "original-not-moved");
        assert(std::filesystem::exists(journal));
    }

    // A coalesced map/journal needs both protected artifacts. A changed journal
    // must not be ignored merely because its map still validates.
    for (int mode : {0, 1, 2}) {
        const bool changeJournal = mode == 1;
        const bool reject = mode != 0;
        const std::wstring suffix = mode == 2 ? L"map-mismatch" : (changeJournal ? L"changed" : L"valid");
        const auto mergedSource = root / (L"merged-" + suffix + L".bin");
        const auto mergedRecovery = root / (L"merged-" + suffix + L".staging");
        const auto mergedJournal = root / (L"merged-" + suffix + L".journal");
        const auto mergedMap = std::filesystem::path(mergedRecovery.wstring() + L".map");
        WriteBytes(mergedSource, "merged-original");
        const auto mergedIdentity = fasticc::QueryFileIdentity(mergedSource.wstring());
        assert(MoveFileW(mergedSource.c_str(), mergedRecovery.c_str()));
        // Checkpoint identity is captured after the rename, which can advance
        // NTFS ChangeTime. The journal retains the pre-rename original version.
        const auto mergedCheckpointIdentity =
            fasticc::QueryFileIdentity(mergedRecovery.wstring());
        std::wstring journalText = L"QIEWER_RECYCLE_V2\r\nversion=2\r\nstage=source_moved\r\nsource=" +
            mergedSource.wstring() + L"\r\nstaging=" + mergedRecovery.wstring() + L"\r\n";
        AppendPersistedIdentity(journalText, L"original", mergedIdentity);
        AppendPersistedIdentity(journalText, L"prepared", mergedIdentity);
        WriteWideBytes(mergedJournal, journalText);
        std::wstring mapText = L"QIEWER_CHECKPOINT_MAP_V2\r\noriginal=" + mergedSource.wstring() +
            L"\r\ncheckpoint=" + mergedRecovery.wstring() + L"\r\n";
        auto mapSourceIdentity = mergedIdentity;
        if (mode == 2) ++mapSourceIdentity.fileIndex;
        AppendPersistedIdentity(mapText, L"source", mapSourceIdentity);
        AppendPersistedIdentity(mapText, L"checkpoint", mergedCheckpointIdentity);
        WriteWideBytes(mergedMap, mapText);
        const auto mergedRecords = fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
        const auto merged = std::find_if(mergedRecords.begin(), mergedRecords.end(), [&](const auto& record) {
            return record.journalPath == mergedJournal.wstring();
        });
        assert(merged != mergedRecords.end() && merged->hasMapping && merged->hasJournal);
        if (changeJournal) WriteWideBytes(mergedJournal, L"changed unknown content");
        const auto mergedResult = fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *merged, mergedCheckpointIdentity);
        if (mergedResult.committed != !reject) {
            std::fwprintf(stderr, L"Merged recovery mode=%d state=%d error=%lu: %ls\n",
                mode, static_cast<int>(merged->state), mergedResult.errorCode,
                mergedResult.error.c_str());
        }
        assert(mergedResult.committed == !reject);
        assert(std::filesystem::exists(mergedRecovery));
        assert(std::filesystem::exists(mergedJournal) == reject);
        assert(std::filesystem::exists(mergedMap) == reject);
        if (reject) assert(!std::filesystem::exists(mergedSource));
        else assert(ReadBytes(mergedSource) == "merged-original");
    }

    // A V2 replace journal is an explicit, restart-discovered recovery
    // candidate after the original has been moved but before publication.
    // Discovery never moves it; the explicit API copies the same object back
    // without consuming the recovery object and removes only its journal.
    const auto replaceJournalSource = root / L"journal-replace-source.bin";
    const auto replaceJournalRecovery = root / L"journal-replace.recovery";
    const auto replaceJournalPrepared = root / L"journal-replace.prepared";
    const auto replaceJournalPath = root / L"journal-replace.journal";
    WriteBytes(replaceJournalSource, "journal-replace-original");
    WriteBytes(replaceJournalPrepared, "journal-replace-prepared");
    const auto replaceJournalOriginalIdentity =
        fasticc::QueryFileIdentity(replaceJournalSource.wstring());
    const auto replaceJournalPreparedIdentity =
        fasticc::QueryFileIdentity(replaceJournalPrepared.wstring());
    assert(MoveFileExW(
        replaceJournalSource.c_str(), replaceJournalRecovery.c_str(), MOVEFILE_WRITE_THROUGH));
    std::wstring replaceJournalText =
        L"QIEWER_REPLACE_V2\r\nversion=2\r\nstage=original_moved\r\nsource=" +
        replaceJournalSource.wstring() + L"\r\nrecovery=" +
        replaceJournalRecovery.wstring() + L"\r\nprepared=" +
        replaceJournalPrepared.wstring() + L"\r\n";
    AppendPersistedIdentity(replaceJournalText, L"original", replaceJournalOriginalIdentity);
    AppendPersistedIdentity(replaceJournalText, L"prepared", replaceJournalPreparedIdentity);
    WriteWideBytes(replaceJournalPath, replaceJournalText);
    const auto replaceJournalRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto replaceJournalIt = std::find_if(
        replaceJournalRecords.begin(), replaceJournalRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.journalPath == replaceJournalPath.wstring();
        });
    assert(replaceJournalIt != replaceJournalRecords.end());
    assert(replaceJournalIt->version == 2u && !replaceJournalIt->legacy);
    assert(replaceJournalIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    assert(replaceJournalIt->originalPathMissing);
    const auto replaceJournalRestore =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *replaceJournalIt, replaceJournalIt->recoveryIdentity);
    assert(replaceJournalRestore.committed);
    assert(ReadBytes(replaceJournalSource) == "journal-replace-original");
    assert(std::filesystem::exists(replaceJournalRecovery));
    assert(!std::filesystem::exists(replaceJournalPath));
    assert(DeleteFileW(replaceJournalRecovery.c_str()) != FALSE);
    assert(DeleteFileW(replaceJournalPrepared.c_str()) != FALSE);
    assert(DeleteFileW(replaceJournalSource.c_str()) != FALSE);

    // Journal updates are append-only complete frames.  A partial tail after
    // a durable prepared frame must leave the earlier intent recoverable; the
    // parser must not expose the half-written stage as a new instruction.
    const auto framedPreparedSource = root / L"framed-prepared-source.bin";
    const auto framedPreparedRecovery = root / L"framed-prepared.recovery";
    const auto framedPreparedStage = root / L"framed-prepared.stage";
    const auto framedPreparedJournal = root / L".qiewer_replace-framed-prepared.journal";
    WriteBytes(framedPreparedSource, "framed-original");
    WriteBytes(framedPreparedStage, "framed-prepared");
    const auto framedOriginalIdentity =
        fasticc::QueryFileIdentity(framedPreparedSource.wstring());
    const auto framedStageIdentity =
        fasticc::QueryFileIdentity(framedPreparedStage.wstring());
    assert(MoveFileExW(
        framedPreparedSource.c_str(), framedPreparedRecovery.c_str(), MOVEFILE_WRITE_THROUGH));
    std::wstring framedPreparedText =
        L"QIEWER_REPLACE_V2\r\nversion=2\r\nstage=prepared\r\nsource=" +
        framedPreparedSource.wstring() + L"\r\nrecovery=" +
        framedPreparedRecovery.wstring() + L"\r\nprepared=" +
        framedPreparedStage.wstring() + L"\r\n";
    AppendPersistedIdentity(framedPreparedText, L"original", framedOriginalIdentity);
    AppendPersistedIdentity(framedPreparedText, L"prepared", framedStageIdentity);
    std::wstring framedMovedText = framedPreparedText;
    framedMovedText.replace(
        framedMovedText.find(L"stage=prepared"), std::wstring(L"stage=prepared").size(),
        L"stage=original_moved");
    WriteWideBytes(framedPreparedJournal, JournalFrame(framedPreparedText));
    const std::wstring partialFrame = JournalFrame(framedMovedText);
    AppendWideBytes(
        framedPreparedJournal, partialFrame.substr(0u, partialFrame.size() / 2u));
    const auto framedPreparedRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto framedPreparedIt = std::find_if(
        framedPreparedRecords.begin(), framedPreparedRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.journalPath == framedPreparedJournal.wstring();
        });
    assert(framedPreparedIt != framedPreparedRecords.end());
    assert(framedPreparedIt->stage == L"prepared");
    assert(framedPreparedIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    const auto framedPreparedRestore =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *framedPreparedIt, framedPreparedIt->recoveryIdentity);
    assert(framedPreparedRestore.committed);
    assert(ReadBytes(framedPreparedSource) == "framed-original");
    assert(ReadBytes(framedPreparedRecovery) == "framed-original");
    assert(!std::filesystem::exists(framedPreparedJournal));
    assert(DeleteFileW(framedPreparedRecovery.c_str()) != FALSE);
    assert(DeleteFileW(framedPreparedStage.c_str()) != FALSE);
    assert(DeleteFileW(framedPreparedSource.c_str()) != FALSE);

    // If publication completed after the last durable frame but before the
    // published marker, discovery must report Published and refuse a second
    // restore.  The prepared object remains at source and the recovery object
    // remains available for diagnosis.
    const auto unmarkedPublishedSource = root / L"unmarked-published-source.bin";
    const auto unmarkedPublishedRecovery = root / L"unmarked-published.recovery";
    const auto unmarkedPublishedStage = root / L"unmarked-published.stage";
    const auto unmarkedPublishedJournal = root / L".qiewer_replace-unmarked-published.journal";
    WriteBytes(unmarkedPublishedSource, "unmarked-original");
    WriteBytes(unmarkedPublishedStage, "unmarked-prepared");
    const auto unmarkedOriginalIdentity =
        fasticc::QueryFileIdentity(unmarkedPublishedSource.wstring());
    const auto unmarkedStageIdentity =
        fasticc::QueryFileIdentity(unmarkedPublishedStage.wstring());
    assert(MoveFileExW(
        unmarkedPublishedSource.c_str(), unmarkedPublishedRecovery.c_str(), MOVEFILE_WRITE_THROUGH));
    assert(MoveFileExW(
        unmarkedPublishedStage.c_str(), unmarkedPublishedSource.c_str(), MOVEFILE_WRITE_THROUGH));
    std::wstring unmarkedPublishedText =
        L"QIEWER_REPLACE_V2\r\nversion=2\r\nstage=original_moved\r\nsource=" +
        unmarkedPublishedSource.wstring() + L"\r\nrecovery=" +
        unmarkedPublishedRecovery.wstring() + L"\r\nprepared=" +
        unmarkedPublishedStage.wstring() + L"\r\n";
    AppendPersistedIdentity(unmarkedPublishedText, L"original", unmarkedOriginalIdentity);
    AppendPersistedIdentity(unmarkedPublishedText, L"prepared", unmarkedStageIdentity);
    WriteWideBytes(unmarkedPublishedJournal, JournalFrame(unmarkedPublishedText));
    const auto unmarkedPublishedRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto unmarkedPublishedIt = std::find_if(
        unmarkedPublishedRecords.begin(), unmarkedPublishedRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.journalPath == unmarkedPublishedJournal.wstring();
        });
    assert(unmarkedPublishedIt != unmarkedPublishedRecords.end());
    assert(unmarkedPublishedIt->state == fasticc::FileCommitRecoveryState::Published);
    const auto repeatedRestore =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *unmarkedPublishedIt, unmarkedPublishedIt->recoveryIdentity);
    assert(!repeatedRestore.committed);
    assert(ReadBytes(unmarkedPublishedSource) == "unmarked-prepared");
    assert(ReadBytes(unmarkedPublishedRecovery) == "unmarked-original");
    assert(std::filesystem::exists(unmarkedPublishedJournal));
    assert(DeleteFileW(unmarkedPublishedSource.c_str()) != FALSE);
    assert(DeleteFileW(unmarkedPublishedRecovery.c_str()) != FALSE);
    assert(DeleteFileW(unmarkedPublishedJournal.c_str()) != FALSE);

    // Recycle uses the same V2 identity protocol with a staging/recovery
    // path.  It must be restorable through the same API while retaining the
    // staging object for an explicit later cleanup decision.
    const auto recycleJournalSource = root / L"journal-recycle-source.bin";
    const auto recycleJournalStaging = root / L"journal-recycle.staging";
    const auto recycleJournalPath = root / L"journal-recycle.journal";
    WriteBytes(recycleJournalSource, "journal-recycle-original");
    const auto recycleJournalOriginalIdentity =
        fasticc::QueryFileIdentity(recycleJournalSource.wstring());
    assert(MoveFileExW(
        recycleJournalSource.c_str(), recycleJournalStaging.c_str(), MOVEFILE_WRITE_THROUGH));
    const auto recycleJournalStagedIdentity =
        fasticc::QueryFileIdentity(recycleJournalStaging.wstring());
    std::wstring recycleJournalText =
        L"QIEWER_RECYCLE_V2\r\nversion=2\r\nstage=source_moved\r\nsource=" +
        recycleJournalSource.wstring() + L"\r\nstaging=" +
        recycleJournalStaging.wstring() + L"\r\n";
    AppendPersistedIdentity(recycleJournalText, L"original", recycleJournalOriginalIdentity);
    AppendPersistedIdentity(recycleJournalText, L"staged", recycleJournalStagedIdentity);
    WriteWideBytes(recycleJournalPath, recycleJournalText);
    const auto recycleJournalRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto recycleJournalIt = std::find_if(
        recycleJournalRecords.begin(), recycleJournalRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.journalPath == recycleJournalPath.wstring();
        });
    assert(recycleJournalIt != recycleJournalRecords.end());
    assert(recycleJournalIt->version == 2u && !recycleJournalIt->legacy);
    assert(recycleJournalIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    const auto recycleJournalRestore =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *recycleJournalIt, recycleJournalIt->recoveryIdentity);
    assert(recycleJournalRestore.committed);
    assert(ReadBytes(recycleJournalSource) == "journal-recycle-original");
    assert(std::filesystem::exists(recycleJournalStaging));
    assert(!std::filesystem::exists(recycleJournalPath));
    assert(DeleteFileW(recycleJournalStaging.c_str()) != FALSE);
    assert(DeleteFileW(recycleJournalSource.c_str()) != FALSE);

    // Exercise restart discovery with a real child process.  The replace
    // child reaches the durable original_moved boundary, signals the named
    // event from the production hook, and is then terminated by this parent
    // through the PROCESS_INFORMATION returned by CreateProcessW.
    const std::wstring testExecutable = TestExecutablePath();
    assert(!testExecutable.empty());
    const auto childReplaceSource = root / L"child-replace-source.bin";
    const auto childReplaceStage = root / L"child-replace-stage.bin";
    WriteBytes(childReplaceSource, "child-replace-original");
    WriteBytes(childReplaceStage, "child-replace-prepared");
    const std::wstring childReplaceEventName =
        L"Local\\QiewerChildReplace_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64());
    HANDLE childReplaceEvent = CreateEventW(
        nullptr, TRUE, FALSE, childReplaceEventName.c_str());
    assert(childReplaceEvent != nullptr);
    const std::wstring childReplaceCommand =
        QuoteCommandLineArg(testExecutable) + L" --child-replace " +
        QuoteCommandLineArg(childReplaceSource.wstring()) + L" " +
        QuoteCommandLineArg(childReplaceStage.wstring()) + L" " +
        QuoteCommandLineArg(childReplaceEventName);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    assert(InterruptChildAtEvent(
        childReplaceCommand, childReplaceEvent, projectRoot.wstring()));
    CloseHandle(childReplaceEvent);

    const auto childReplaceRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto childReplaceIt = std::find_if(
        childReplaceRecords.begin(), childReplaceRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.hasJournal &&
                record.originalPath == childReplaceSource.wstring();
        });
    assert(childReplaceIt != childReplaceRecords.end());
    assert(childReplaceIt->version == 2u && !childReplaceIt->legacy);
    assert(childReplaceIt->stage == L"original_moved");
    assert(childReplaceIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    assert(childReplaceIt->originalPathMissing);
    assert(!childReplaceIt->recoveryPath.empty());
    const std::wstring childReplaceRecoveryPath = childReplaceIt->recoveryPath;
    const fasticc::FileIdentityRecord childReplaceRecoveryIdentity =
        childReplaceIt->recoveryIdentity;
    assert(childReplaceRecoveryIdentity.valid && childReplaceRecoveryIdentity.hasStableFileId);

    // A newly-created occupant is never overwritten by restart recovery.
    WriteBytes(childReplaceSource, "child-replace-sentinel");
    const auto childReplaceBlocked =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *childReplaceIt, childReplaceRecoveryIdentity);
    assert(!childReplaceBlocked.committed);
    assert(ReadBytes(childReplaceSource) == "child-replace-sentinel");
    assert(std::filesystem::exists(childReplaceIt->journalPath));
    assert(DeleteFileW(childReplaceSource.c_str()) != FALSE);

    // Re-discover after the sentinel is removed so the explicit restore uses
    // a fresh, read-only record whose state is again OriginalMoved.
    const auto childReplaceReadyRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto childReplaceReadyIt = std::find_if(
        childReplaceReadyRecords.begin(), childReplaceReadyRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.journalPath == childReplaceIt->journalPath;
        });
    assert(childReplaceReadyIt != childReplaceReadyRecords.end());
    assert(childReplaceReadyIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    assert(fasticc::SameFileIdentity(
        childReplaceReadyIt->recoveryIdentity, childReplaceRecoveryIdentity));
    const auto childReplaceRestored =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *childReplaceReadyIt, childReplaceRecoveryIdentity);
    assert(childReplaceRestored.committed);
    assert(ReadBytes(childReplaceSource) == "child-replace-original");
    assert(std::filesystem::exists(childReplaceRecoveryPath));
    assert(!std::filesystem::exists(childReplaceReadyIt->journalPath));
    assert(DeleteFileW(childReplaceRecoveryPath.c_str()) != FALSE);
    assert(DeleteFileW(childReplaceStage.c_str()) != FALSE);

#else
    // Without the injection hook the real child must finish the transaction.
    assert(CompleteChildWithoutSignal(
        childReplaceCommand, childReplaceEvent, projectRoot.wstring()));
    CloseHandle(childReplaceEvent);
    assert(ReadBytes(childReplaceSource) == "child-replace-prepared");
    assert(!std::filesystem::exists(childReplaceStage));
#endif

    // Repeat restart discovery through the real child process with
    // preserveTimes enabled.  SetFileTime changes the staged object's
    // version after its initial identity was captured; the durable journal
    // must carry the refreshed identity or discovery would misclassify this
    // exact recovery object as an identity mismatch.
    const auto childPreserveSource = root / L"child-preserve-source.bin";
    const auto childPreserveStage = root / L"child-preserve-stage.bin";
    WriteBytes(childPreserveSource, "child-preserve-original");
    WriteBytes(childPreserveStage, "child-preserve-prepared");
    HANDLE childPreserveTimeHandle = CreateFileW(
        childPreserveSource.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(childPreserveTimeHandle != INVALID_HANDLE_VALUE);
    const auto childPreserveBeforeTime =
        fasticc::QueryFileIdentity(childPreserveSource.wstring());
    assert(childPreserveBeforeTime.valid);
    FILETIME childPreserveWrite = childPreserveBeforeTime.lastWrite;
    ULARGE_INTEGER childPreserveTicks{};
    childPreserveTicks.HighPart = childPreserveWrite.dwHighDateTime;
    childPreserveTicks.LowPart = childPreserveWrite.dwLowDateTime;
    childPreserveTicks.QuadPart += 60ull * 1000ull * 1000ull;
    childPreserveWrite.dwHighDateTime = childPreserveTicks.HighPart;
    childPreserveWrite.dwLowDateTime = childPreserveTicks.LowPart;
    assert(SetFileTime(
        childPreserveTimeHandle, nullptr, nullptr, &childPreserveWrite) != FALSE);
    CloseHandle(childPreserveTimeHandle);
    const auto childPreserveSourceIdentity =
        fasticc::QueryFileIdentity(childPreserveSource.wstring());
    const auto childPreserveStageBefore =
        fasticc::QueryFileIdentity(childPreserveStage.wstring());
    assert(childPreserveSourceIdentity.valid && childPreserveSourceIdentity.hasStableFileId);
    assert(childPreserveStageBefore.valid && childPreserveStageBefore.hasStableFileId);
    assert(CompareFileTime(
        &childPreserveSourceIdentity.lastWrite,
        &childPreserveStageBefore.lastWrite) != 0);
    const std::wstring childPreserveEventName =
        L"Local\\QiewerChildPreserveTimes_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64());
    HANDLE childPreserveEvent = CreateEventW(
        nullptr, TRUE, FALSE, childPreserveEventName.c_str());
    assert(childPreserveEvent != nullptr);
    const std::wstring childPreserveCommand =
        QuoteCommandLineArg(testExecutable) + L" --child-replace " +
        QuoteCommandLineArg(childPreserveSource.wstring()) + L" " +
        QuoteCommandLineArg(childPreserveStage.wstring()) + L" " +
        QuoteCommandLineArg(childPreserveEventName) + L" preserve-times";
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    assert(InterruptChildAtEvent(
        childPreserveCommand, childPreserveEvent, projectRoot.wstring()));
    CloseHandle(childPreserveEvent);

    const auto childPreserveRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto childPreserveIt = std::find_if(
        childPreserveRecords.begin(), childPreserveRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.hasJournal &&
                record.originalPath == childPreserveSource.wstring();
        });
    assert(childPreserveIt != childPreserveRecords.end());
    assert(childPreserveIt->version == 2u && !childPreserveIt->legacy);
    assert(childPreserveIt->stage == L"original_moved");
    assert(childPreserveIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    const auto childPreserveActualStage =
        fasticc::QueryFileIdentity(childPreserveStage.wstring());
    assert(childPreserveActualStage.valid && childPreserveActualStage.hasStableFileId);
    assert(childPreserveIt->preparedIdentity.volumeSerialNumber ==
        childPreserveActualStage.volumeSerialNumber);
    assert(childPreserveIt->preparedIdentity.fileIndex ==
        childPreserveActualStage.fileIndex);
    assert(childPreserveIt->preparedIdentity.fileSize == childPreserveActualStage.fileSize);
    assert(CompareFileTime(
        &childPreserveIt->preparedIdentity.lastWrite,
        &childPreserveActualStage.lastWrite) == 0);

    const std::wstring childPreserveRecoveryPath = childPreserveIt->recoveryPath;
    const fasticc::FileIdentityRecord childPreserveRecoveryIdentity =
        childPreserveIt->recoveryIdentity;
    assert(childPreserveRecoveryIdentity.valid && childPreserveRecoveryIdentity.hasStableFileId);
    assert(!std::filesystem::exists(childPreserveSource));
    const auto childPreserveRestored =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *childPreserveIt, childPreserveRecoveryIdentity);
    assert(childPreserveRestored.committed);
    assert(ReadBytes(childPreserveSource) == "child-preserve-original");
    assert(std::filesystem::exists(childPreserveRecoveryPath));
    assert(!std::filesystem::exists(childPreserveIt->journalPath));
    assert(DeleteFileW(childPreserveRecoveryPath.c_str()) != FALSE);
    assert(DeleteFileW(childPreserveStage.c_str()) != FALSE);

#else
    assert(CompleteChildWithoutSignal(
        childPreserveCommand, childPreserveEvent, projectRoot.wstring()));
    CloseHandle(childPreserveEvent);
    assert(ReadBytes(childPreserveSource) == "child-preserve-prepared");
    assert(!std::filesystem::exists(childPreserveStage));
    const auto childPreserveCommitted = fasticc::QueryFileIdentity(childPreserveSource.wstring());
    assert(childPreserveCommitted.valid && childPreserveCommitted.hasStableFileId);
    assert(CompareFileTime(&childPreserveCommitted.lastWrite, &childPreserveSourceIdentity.lastWrite) == 0);
#endif

    // Repeat the same real interruption at RecycleSource's durable
    // callback_pending boundary.  This uses no native Recycle Bin; the test
    // callback only signals the event and remains paused until the parent
    // terminates this self-created child.
    const auto childRecycleSource = root / L"child-recycle-source.bin";
    WriteBytes(childRecycleSource, "child-recycle-original");
    const std::wstring childRecycleEventName =
        L"Local\\QiewerChildRecycle_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64());
    HANDLE childRecycleEvent = CreateEventW(
        nullptr, TRUE, FALSE, childRecycleEventName.c_str());
    assert(childRecycleEvent != nullptr);
    const std::wstring childRecycleCommand =
        QuoteCommandLineArg(testExecutable) + L" --child-recycle " +
        QuoteCommandLineArg(childRecycleSource.wstring()) + L" " +
        QuoteCommandLineArg(childRecycleEventName);
    assert(InterruptChildAtEvent(
        childRecycleCommand, childRecycleEvent, projectRoot.wstring()));
    CloseHandle(childRecycleEvent);

    const auto childRecycleRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto childRecycleIt = std::find_if(
        childRecycleRecords.begin(), childRecycleRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.hasJournal &&
                record.originalPath == childRecycleSource.wstring();
        });
    assert(childRecycleIt != childRecycleRecords.end());
    assert(childRecycleIt->version == 2u && !childRecycleIt->legacy);
    assert(childRecycleIt->stage == L"callback_pending" ||
           childRecycleIt->stage == L"source_moved");
    assert(childRecycleIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    const std::wstring childRecycleRecoveryPath = childRecycleIt->recoveryPath;
    const fasticc::FileIdentityRecord childRecycleRecoveryIdentity =
        childRecycleIt->recoveryIdentity;
    assert(childRecycleRecoveryIdentity.valid && childRecycleRecoveryIdentity.hasStableFileId);

    WriteBytes(childRecycleSource, "child-recycle-sentinel");
    const auto childRecycleBlocked =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *childRecycleIt, childRecycleRecoveryIdentity);
    assert(!childRecycleBlocked.committed);
    assert(ReadBytes(childRecycleSource) == "child-recycle-sentinel");
    assert(std::filesystem::exists(childRecycleIt->journalPath));
    assert(DeleteFileW(childRecycleSource.c_str()) != FALSE);

    const auto childRecycleReadyRecords =
        fasticc::FileCommitTransaction::DiscoverRecovery(root.wstring());
    const auto childRecycleReadyIt = std::find_if(
        childRecycleReadyRecords.begin(), childRecycleReadyRecords.end(),
        [&](const fasticc::FileCommitRecoveryRecord& record) {
            return record.journalPath == childRecycleIt->journalPath;
        });
    assert(childRecycleReadyIt != childRecycleReadyRecords.end());
    assert(childRecycleReadyIt->state == fasticc::FileCommitRecoveryState::OriginalMoved);
    assert(fasticc::SameFileIdentity(
        childRecycleReadyIt->recoveryIdentity, childRecycleRecoveryIdentity));
    const auto childRecycleRestored =
        fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
            *childRecycleReadyIt, childRecycleRecoveryIdentity);
    assert(childRecycleRestored.committed);
    assert(ReadBytes(childRecycleSource) == "child-recycle-original");
    assert(std::filesystem::exists(childRecycleRecoveryPath));
    assert(!std::filesystem::exists(childRecycleReadyIt->journalPath));
    assert(DeleteFileW(childRecycleRecoveryPath.c_str()) != FALSE);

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
    assert(rejected.stage == L"source-open");
    assert(rejected.errorCode == ERROR_SHARING_VIOLATION);
    assert(rejected.attempts.size() == 1u);
    assert(!rejected.attempts.front().fallback &&
        rejected.attempts.front().stage == L"source-open" &&
        rejected.attempts.front().errorCode == ERROR_SHARING_VIOLATION);
    assert(ReadBytes(writerSource) == "protected-content");
    CloseHandle(writer);
    auto afterWriterClosed = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        writerSource.wstring(), fallbackUndo.wstring(), &writerIdentity);
    assert(afterWriterClosed.Succeeded());
    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        afterWriterClosed.backupPath, afterWriterClosed.checkpointIdentity));

    // A worker cancellation probe runs between read chunks while the same
    // protected source handle is held.  Cancellation owns no checkpoint and
    // must not fall through to a second root or write a mapping.
    const auto cancelledCheckpointSource = root / L"cancelled-checkpoint-source.bin";
    WriteBytes(cancelledCheckpointSource, std::string(2u * 1024u * 1024u, 'c'));
    const std::string cancelledBefore = ReadBytes(cancelledCheckpointSource);
    bool cancellationProbeCalled = false;
    const auto cancelledCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        cancelledCheckpointSource.wstring(), fallbackUndo.wstring(), nullptr,
        [&]() {
            cancellationProbeCalled = true;
            return true;
        });
    assert(cancellationProbeCalled && !cancelledCheckpoint.Succeeded());
    assert(cancelledCheckpoint.stage == L"cancel");
    assert(cancelledCheckpoint.errorCode == ERROR_CANCELLED);
    assert(cancelledCheckpoint.attempts.size() == 1u);
    assert(!cancelledCheckpoint.attempts.front().fallback &&
        cancelledCheckpoint.attempts.front().stage == L"cancel" &&
        cancelledCheckpoint.attempts.front().errorCode == ERROR_CANCELLED);
    assert(cancelledCheckpoint.backupPath.empty() && cancelledCheckpoint.mappingPath.empty());
    assert(ReadBytes(cancelledCheckpointSource) == cancelledBefore);
    assert(DeleteFileW(cancelledCheckpointSource.c_str()) != FALSE);


    // Recovery is a non-consuming copy from a held checkpoint handle and a
    // no-overwrite object publication; rollback never hardlinks the backup.
    const auto undoDestination = root / L"deleted-undo-new.bin";
    const auto recovery = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        backup.backupPath, undoDestination.wstring(), backup.checkpointIdentity);
    assert(recovery.committed && recovery.committedIdentity.hasStableFileId);
    assert(ReadBytes(undoDestination) == "before");
    assert(ReadBytes(backup.backupPath) == "before");
    const auto restoredIdentity = fasticc::QueryFileIdentity(undoDestination.wstring());
    assert(restoredIdentity.valid && restoredIdentity.hasStableFileId);
    assert(restoredIdentity.fileIndex != backupIdentity.fileIndex ||
           restoredIdentity.volumeSerialNumber != backupIdentity.volumeSerialNumber);

    // A source identity is not a checkpoint identity.  A restore must fail
    // closed when the checkpoint path is paired with the wrong captured
    // object/version, and must not create a destination.
    const auto rejectedUndoDestination = root / L"rejected-undo-new.bin";
    const auto rejectedRecovery = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        backup.backupPath, rejectedUndoDestination.wstring(), sourceIdentity);
    assert(!rejectedRecovery.committed);
    assert(!std::filesystem::exists(rejectedUndoDestination));

    // A checkpoint whose last-write version changes after creation is not a
    // valid restore source.  The original checkpoint bytes and the source
    // remain untouched; cleanup uses the checkpoint object's new identity.
    const auto checkpointVersionSource = root / L"checkpoint-version-source.bin";
    WriteBytes(checkpointVersionSource, "checkpoint-version-source");
    const auto checkpointVersionSourceIdentity =
        fasticc::QueryFileIdentity(checkpointVersionSource.wstring());
    const auto checkpointVersionBackup =
        fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            checkpointVersionSource.wstring(), fallbackUndo.wstring(),
            &checkpointVersionSourceIdentity);
    assert(checkpointVersionBackup.Succeeded());
    const auto checkpointVersionBefore =
        fasticc::QueryFileIdentity(checkpointVersionBackup.backupPath);
    assert(fasticc::SameFileIdentity(
        checkpointVersionBefore, checkpointVersionBackup.checkpointIdentity));
    HANDLE checkpointVersionHandle = CreateFileW(
        checkpointVersionBackup.backupPath.c_str(),
        FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(checkpointVersionHandle != INVALID_HANDLE_VALUE);
    FILETIME changedWrite = checkpointVersionBefore.lastWrite;
    ULARGE_INTEGER changedTicks{};
    changedTicks.HighPart = changedWrite.dwHighDateTime;
    changedTicks.LowPart = changedWrite.dwLowDateTime;
    changedTicks.QuadPart += 10ull * 1000ull * 1000ull;
    changedWrite.dwHighDateTime = changedTicks.HighPart;
    changedWrite.dwLowDateTime = changedTicks.LowPart;
    assert(SetFileTime(checkpointVersionHandle, nullptr, nullptr, &changedWrite) != FALSE);
    CloseHandle(checkpointVersionHandle);
    const auto checkpointVersionAfter =
        fasticc::QueryFileIdentity(checkpointVersionBackup.backupPath);
    assert(checkpointVersionAfter.lastWrite.dwHighDateTime !=
               checkpointVersionBefore.lastWrite.dwHighDateTime ||
           checkpointVersionAfter.lastWrite.dwLowDateTime !=
               checkpointVersionBefore.lastWrite.dwLowDateTime);
    const auto changedCheckpointDestination = root / L"changed-checkpoint.bin";
    const auto changedCheckpointRestore =
        fasticc::FileCommitTransaction::RestoreCheckpointNew(
            checkpointVersionBackup.backupPath,
            changedCheckpointDestination.wstring(),
            checkpointVersionBackup.checkpointIdentity);
    assert(!changedCheckpointRestore.committed);
    assert(!std::filesystem::exists(changedCheckpointDestination));
    assert(ReadBytes(checkpointVersionBackup.backupPath) == "checkpoint-version-source");
    assert(ReadBytes(checkpointVersionSource) == "checkpoint-version-source");
    assert(fasticc::FileCommitTransaction::DeleteOwnedFile(
        checkpointVersionBackup.backupPath, checkpointVersionAfter));
    const auto checkpointVersionMappingIdentity =
        fasticc::QueryFileIdentity(checkpointVersionBackup.mappingPath);
    assert(fasticc::FileCommitTransaction::DeleteOwnedFile(
        checkpointVersionBackup.mappingPath, checkpointVersionMappingIdentity));
    assert(DeleteFileW(checkpointVersionSource.c_str()) != FALSE);

    const auto occupiedRestore = root / L"occupied-undo-new.bin";
    WriteBytes(occupiedRestore, "third-party-occupant");
    const auto restoreCollision = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        backup.backupPath, occupiedRestore.wstring(), backup.checkpointIdentity);
    assert(!restoreCollision.committed);
    assert(ReadBytes(occupiedRestore) == "third-party-occupant");
    assert(ReadBytes(backup.backupPath) == "before");

    // Cleanup also requires the exact checkpoint identity; a mismatched
    // identity cannot remove the still-owned backup object.
    assert(!fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        backup.backupPath, sourceIdentity));
    assert(std::filesystem::exists(backup.backupPath));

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
    const std::wstring replaceMovedEventName =
        L"QiewerFileCommitAfterMoved_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64());
    HANDLE replaceMovedEvent = CreateEventW(
        nullptr, TRUE, FALSE, replaceMovedEventName.c_str());
    assert(replaceMovedEvent != nullptr);
    assert(SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", L"1") != FALSE);
    assert(SetEnvironmentVariableW(
        L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT",
        replaceMovedEventName.c_str()) != FALSE);
    assert(SetEnvironmentVariableW(
        L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS", L"1") != FALSE);
    auto replace = fasticc::FileCommitTransaction::ReplaceSource(
        source.wstring(), staged.wstring(), &backup.sourceIdentity, false);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    assert(WaitForSingleObject(replaceMovedEvent, 5000u) == WAIT_OBJECT_0);
#else
    assert(WaitForSingleObject(replaceMovedEvent, 0u) == WAIT_TIMEOUT);
#endif
    assert(SetEnvironmentVariableW(
        L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_EVENT", nullptr) != FALSE);
    assert(SetEnvironmentVariableW(
        L"QIEWER_TEST_REPLACE_AFTER_ORIGINAL_MOVED_DELAY_MS", nullptr) != FALSE);
    assert(SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", nullptr) != FALSE);
    CloseHandle(replaceMovedEvent);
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
    assert(stale.stage == L"source-version");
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
    assert(blockedReplace.stage == L"source-open");
    assert(ReadBytes(heldSource) == "protected-original");
    CloseHandle(heldReader);

    const auto successfulReplace = fasticc::FileCommitTransaction::ReplaceSource(
        heldSource.wstring(), heldStage.wstring(), &heldIdentity, false);
    assert(successfulReplace.committed);
    assert(successfulReplace.stage.empty());
    assert(ReadBytes(heldSource) == "prepared-version");
    assert(fasticc::SameFileIdentity(successfulReplace.committedIdentity,
        fasticc::QueryFileIdentity(heldSource.wstring())));

    // Replacement refuses source metadata that a byte-only staged copy would
    // silently discard, while leaving both objects untouched.
    const auto readonlySource = root / L"readonly-source.bin";
    const auto readonlyStage = root / L"readonly-stage.bin";
    WriteBytes(readonlySource, "readonly-original");
    WriteBytes(readonlyStage, "readonly-prepared");
    assert(SetFileAttributesW(readonlySource.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
    const auto readonlyIdentity = fasticc::QueryFileIdentity(readonlySource.wstring());
    const auto readonlyReplace = fasticc::FileCommitTransaction::ReplaceSource(
        readonlySource.wstring(), readonlyStage.wstring(), &readonlyIdentity, false);
    assert(!readonlyReplace.committed);
    assert(readonlyReplace.stage == L"stage-metadata");
    assert(readonlyReplace.errorCode == ERROR_NOT_SUPPORTED);
    assert(readonlyReplace.error.find(L"只读") != std::wstring::npos);
    assert(readonlyReplace.error.find(L"stage-metadata") != std::wstring::npos);
    assert(ReadBytes(readonlySource) == "readonly-original");
    assert(ReadBytes(readonlyStage) == "readonly-prepared");
    assert(SetFileAttributesW(readonlySource.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE);
    assert(DeleteFileW(readonlySource.c_str()) != FALSE);
    assert(DeleteFileW(readonlyStage.c_str()) != FALSE);

    // A project-owned staged file with a different DACL is rejected before
    // either object is moved.  Capture both descriptors after the fixture ACL
    // change and verify the owner/DACL bytes remain unchanged on refusal.
    const auto aclSource = root / L"acl-source.bin";
    const auto aclStage = root / L"acl-stage.bin";
    WriteBytes(aclSource, "acl-original");
    WriteBytes(aclStage, "acl-prepared");
    SetDifferentProjectOwnedDacl(aclStage);
    const auto aclSourceIdentity = fasticc::QueryFileIdentity(aclSource.wstring());
    const auto aclSourceMetadataBefore = CaptureOwnerAndDacl(aclSource);
    const auto aclStageMetadataBefore = CaptureOwnerAndDacl(aclStage);
    const auto aclReplace = fasticc::FileCommitTransaction::ReplaceSource(
        aclSource.wstring(), aclStage.wstring(), &aclSourceIdentity, false);
    assert(!aclReplace.committed);
    assert(aclReplace.stage == L"stage-metadata");
    assert(aclReplace.errorCode == ERROR_INVALID_DATA);
    assert(aclReplace.error.find(L"所有者/DACL") != std::wstring::npos);
    assert(ReadBytes(aclSource) == "acl-original");
    assert(ReadBytes(aclStage) == "acl-prepared");
    assert(CaptureOwnerAndDacl(aclSource).bytes == aclSourceMetadataBefore.bytes);
    assert(CaptureOwnerAndDacl(aclStage).bytes == aclStageMetadataBefore.bytes);
    assert(DeleteFileW(aclSource.c_str()) != FALSE);
    assert(DeleteFileW(aclStage.c_str()) != FALSE);

    // A newly encoded sibling has current directory inheritance, not necessarily
    // an older file's explicit/protected ACL. A creator-bound stage can preserve
    // that exact ACL while the unbound-stage mismatch above must still fail.
    const auto ownedAclSource = root / L"owned-acl-source.bin";
    const auto ownedAclStage = root / L"owned-acl-stage.bin";
    WriteBytes(ownedAclSource, "owned-acl-original");
    WriteBytes(ownedAclStage, "owned-acl-cropped");
    SetProtectedProjectOwnedDacl(ownedAclSource);
    const auto ownedAclBefore = CaptureOwnerAndDacl(ownedAclSource);
    const auto ownedAclStageBefore = CaptureOwnerAndDacl(ownedAclStage);
    assert(ownedAclBefore.ownerBytes == ownedAclStageBefore.ownerBytes);
    assert(ownedAclBefore.daclProtected && !ownedAclStageBefore.daclProtected);
    const auto ownedAclSourceIdentity = fasticc::QueryFileIdentity(ownedAclSource.wstring());
    const auto ownedAclStageIdentity = fasticc::QueryFileIdentity(ownedAclStage.wstring());
    const auto ownedAclReplace = fasticc::FileCommitTransaction::ReplaceSource(
        ownedAclSource.wstring(), ownedAclStage.wstring(), &ownedAclSourceIdentity, false,
        &ownedAclStageIdentity);
    assert(ownedAclReplace.committed);
    assert(ReadBytes(ownedAclSource) == "owned-acl-cropped");
    const auto ownedAclAfter = CaptureOwnerAndDacl(ownedAclSource);
    assert(ownedAclAfter.ownerBytes == ownedAclBefore.ownerBytes);
    assert(ownedAclAfter.daclBytes == ownedAclBefore.daclBytes);
    assert(ownedAclAfter.daclProtected == ownedAclBefore.daclProtected);
    assert(!std::filesystem::exists(ownedAclStage));
    assert(DeleteFileW(ownedAclSource.c_str()) != FALSE);

    const auto hardlinkSource = root / L"hardlink-source.bin";
    const auto hardlinkAlias = root / L"hardlink-alias.bin";
    const auto hardlinkStage = root / L"hardlink-stage.bin";
    WriteBytes(hardlinkSource, "hardlink-original");
    WriteBytes(hardlinkStage, "hardlink-prepared");
    assert(CreateHardLinkW(
        hardlinkAlias.c_str(), hardlinkSource.c_str(), nullptr) != FALSE);
    const auto hardlinkIdentity = fasticc::QueryFileIdentity(hardlinkSource.wstring());
    const auto hardlinkReplace = fasticc::FileCommitTransaction::ReplaceSource(
        hardlinkSource.wstring(), hardlinkStage.wstring(), &hardlinkIdentity, false);
    assert(!hardlinkReplace.committed);
    assert(hardlinkReplace.stage == L"stage-metadata");
    assert(hardlinkReplace.errorCode == ERROR_INVALID_DATA);
    assert(hardlinkReplace.error.find(L"多个硬链接") != std::wstring::npos);
    assert(ReadBytes(hardlinkSource) == "hardlink-original");
    assert(ReadBytes(hardlinkAlias) == "hardlink-original");
    assert(ReadBytes(hardlinkStage) == "hardlink-prepared");
    assert(DeleteFileW(hardlinkAlias.c_str()) != FALSE);
    assert(DeleteFileW(hardlinkSource.c_str()) != FALSE);
    assert(DeleteFileW(hardlinkStage.c_str()) != FALSE);

    const auto adsSource = root / L"ads-source.bin";
    const auto adsStage = root / L"ads-stage.bin";
    const auto adsPath = adsSource.wstring() + L":qiewer_test_stream";
    WriteBytes(adsSource, "ads-original");
    WriteBytes(adsStage, "ads-prepared");
    HANDLE ads = CreateFileW(
        adsPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(ads != INVALID_HANDLE_VALUE);
    const char adsBytes[] = "attached-data";
    const DWORD adsByteCount = static_cast<DWORD>(sizeof(adsBytes) - 1u);
    DWORD adsWritten = 0u;
    assert(WriteFile(ads, adsBytes, adsByteCount, &adsWritten, nullptr) != FALSE);
    assert(adsWritten == adsByteCount);
    CloseHandle(ads);
    const auto adsIdentity = fasticc::QueryFileIdentity(adsSource.wstring());
    const auto adsSourceMetadataBefore = CaptureOwnerAndDacl(adsSource);
    const std::string adsSourceBytesBefore = ReadBytes(adsSource);
    const std::string adsBytesBefore = ReadBytes(adsPath);
    const auto adsCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        adsSource.wstring(), fallbackUndo.wstring(), &adsIdentity);
    assert(!adsCheckpoint.Succeeded());
    assert(adsCheckpoint.stage == L"source-streams");
    assert(adsCheckpoint.errorCode == ERROR_INVALID_DATA);
    assert(adsCheckpoint.attempts.size() == 2u);
    assert(!adsCheckpoint.attempts[0].fallback &&
        adsCheckpoint.attempts[0].stage == L"source-streams" &&
        adsCheckpoint.attempts[0].errorCode == ERROR_INVALID_DATA);
    assert(adsCheckpoint.attempts[1].fallback &&
        adsCheckpoint.attempts[1].stage == L"source-streams" &&
        adsCheckpoint.attempts[1].errorCode == ERROR_INVALID_DATA);
    assert(adsCheckpoint.error.find(L"不支持") != std::wstring::npos);
    assert(ReadBytes(adsSource) == adsSourceBytesBefore);
    assert(ReadBytes(adsPath) == adsBytesBefore);
    assert(CaptureOwnerAndDacl(adsSource).bytes == adsSourceMetadataBefore.bytes);
    const auto adsRestoreDestination = root / L"ads-restore-destination.bin";
    const auto adsRestore = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        adsSource.wstring(), adsRestoreDestination.wstring(), adsIdentity);
    assert(!adsRestore.committed);
    assert(adsRestore.error.find(L"不支持") != std::wstring::npos);
    assert(!std::filesystem::exists(adsRestoreDestination));
    assert(ReadBytes(adsSource) == adsSourceBytesBefore);
    assert(ReadBytes(adsPath) == adsBytesBefore);
    assert(CaptureOwnerAndDacl(adsSource).bytes == adsSourceMetadataBefore.bytes);
    const auto adsReplace = fasticc::FileCommitTransaction::ReplaceSource(
        adsSource.wstring(), adsStage.wstring(), &adsIdentity, false);
    assert(!adsReplace.committed);
    assert(adsReplace.stage == L"source-streams");
    assert(adsReplace.errorCode == ERROR_INVALID_DATA);
    assert(ReadBytes(adsSource) == "ads-original");
    assert(ReadBytes(adsStage) == "ads-prepared");
    assert(DeleteFileW(adsPath.c_str()) != FALSE);
    assert(DeleteFileW(adsSource.c_str()) != FALSE);
    assert(DeleteFileW(adsStage.c_str()) != FALSE);

    // Downloaded JPEGs carry Mark-of-the-Web. Preserve its exact opaque bytes
    // through checkpoint, edited replacement and no-overwrite restoration.
    for (const auto& zoneBytes : std::vector<std::string>{
            "[ZoneTransfer]\r\nZoneId=3\r\nHostUrl=https://chatgpt.com/\r\n",
            std::string{}, std::string("zone\0binary\xff", 12),
            std::string(1024u * 1024u, 'z')}) {
        const auto zoneSource = root / L"zone-source.bin";
        const auto zoneStage = root / L"zone-stage.bin";
        const auto zoneRestore = root / L"zone-restore.bin";
        WriteBytes(zoneSource, "download-original");
        WriteBytes(zoneSource.wstring() + L":Zone.Identifier", zoneBytes);
        WriteBytes(zoneStage, "download-cropped");
        const auto zoneIdentity = fasticc::QueryFileIdentity(zoneSource.wstring());
        const auto zoneMetadata = CaptureOwnerAndDacl(zoneSource);
        const auto zoneBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            zoneSource.wstring(), fallbackUndo.wstring(), &zoneIdentity);
        assert(zoneBackup.Succeeded());
        assert(ReadBytes(zoneBackup.backupPath) == "download-original");
        assert(ReadBytes(zoneBackup.backupPath + L":Zone.Identifier") == zoneBytes);
        const auto zoneStageIdentity = fasticc::QueryFileIdentity(zoneStage.wstring());
        const auto zoneReplace = fasticc::FileCommitTransaction::ReplaceSource(
            zoneSource.wstring(), zoneStage.wstring(), &zoneIdentity, true, &zoneStageIdentity);
        assert(zoneReplace.committed);
        assert(fasticc::SameFileIdentity(zoneReplace.committedIdentity,
            fasticc::QueryFileIdentity(zoneSource.wstring())));
        assert(ReadBytes(zoneSource) == "download-cropped");
        assert(ReadBytes(zoneSource.wstring() + L":Zone.Identifier") == zoneBytes);
        assert(CaptureOwnerAndDacl(zoneSource).bytes == zoneMetadata.bytes);
        const auto restoredZone = fasticc::FileCommitTransaction::RestoreCheckpointNew(
            zoneBackup.backupPath, zoneRestore.wstring(), zoneBackup.checkpointIdentity);
        assert(restoredZone.committed);
        assert(fasticc::SameFileIdentity(restoredZone.committedIdentity,
            fasticc::QueryFileIdentity(zoneRestore.wstring())));
        assert(ReadBytes(zoneRestore) == "download-original");
        assert(ReadBytes(zoneRestore.wstring() + L":Zone.Identifier") == zoneBytes);
        assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
            zoneBackup.backupPath, zoneBackup.checkpointIdentity));
        assert(DeleteFileW(zoneSource.c_str()));
        assert(DeleteFileW(zoneRestore.c_str()));
    }
    const auto heldZoneSource = root / L"held-zone-source.bin";
    WriteBytes(heldZoneSource, "download");
    WriteBytes(heldZoneSource.wstring() + L":Zone.Identifier", "zone");
    HANDLE zoneWriter = CreateFileW((heldZoneSource.wstring() + L":Zone.Identifier").c_str(),
        GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, 0, nullptr);
    assert(zoneWriter != INVALID_HANDLE_VALUE);
    const auto heldZoneBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        heldZoneSource.wstring(), fallbackUndo.wstring());
    assert(!heldZoneBackup.Succeeded());
    assert(ReadBytes(heldZoneSource) == "download");
    assert(ReadBytes(heldZoneSource.wstring() + L":Zone.Identifier") == "zone");
    assert(CloseHandle(zoneWriter));
    assert(DeleteFileW(heldZoneSource.c_str()));
    // Fail after provenance preparation by denying new files in this owned
    // parent (the existing children retain write access). Cleanup must use
    // the metadata-updated handle identity returned by the transaction.
    const auto deniedParent = root / L"zone-journal-denied";
    std::filesystem::create_directories(deniedParent);
    const auto deniedSource = deniedParent / L"source.bin";
    const auto deniedStage = deniedParent / L"stage.bin";
    WriteBytes(deniedSource, "original");
    WriteBytes(deniedSource.wstring() + L":Zone.Identifier", "zone");
    WriteBytes(deniedStage, "prepared");
    PSECURITY_DESCRIPTOR deniedDescriptor = nullptr;
    assert(ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(D;;0x2;;;WD)(A;OICI;FA;;;WD)", SDDL_REVISION_1, &deniedDescriptor, nullptr));
    BOOL deniedPresent = FALSE, deniedDefaulted = FALSE;
    PACL deniedDacl = nullptr;
    assert(GetSecurityDescriptorDacl(deniedDescriptor, &deniedPresent, &deniedDacl, &deniedDefaulted));
    assert(SetNamedSecurityInfoW(const_cast<LPWSTR>(deniedParent.c_str()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        nullptr, nullptr, deniedDacl, nullptr) == ERROR_SUCCESS);
    LocalFree(deniedDescriptor);
    const auto deniedSourceIdentity = fasticc::QueryFileIdentity(deniedSource.wstring());
    const auto deniedStageIdentity = fasticc::QueryFileIdentity(deniedStage.wstring());
    const auto deniedReplace = fasticc::FileCommitTransaction::ReplaceSource(
        deniedSource.wstring(), deniedStage.wstring(), &deniedSourceIdentity, false, &deniedStageIdentity);
    assert(!deniedReplace.committed && deniedReplace.errorCode == ERROR_ACCESS_DENIED);
    assert(deniedReplace.stage == L"journal-create");
    assert(deniedReplace.recoveryPath.empty());
    assert(ReadBytes(deniedSource) == "original");
    assert(ReadBytes(deniedStage.wstring() + L":Zone.Identifier") == "zone");
    assert(deniedReplace.retainedStagedIdentity.valid);
    assert(fasticc::FileCommitTransaction::DeleteOwnedFile(
        deniedStage.wstring(), deniedReplace.retainedStagedIdentity));
    assert(DeleteFileW(deniedSource.c_str()));
    // Oversized provenance and mixed unknown ADS still refuse before moving
    // either file. A conflicting prepared provenance must never be overwritten.
    for (unsigned variant = 0; variant < 3u; ++variant) {
        const auto zoneSource = root / L"zone-refused-source.bin";
        const auto zoneStage = root / L"zone-refused-stage.bin";
        WriteBytes(zoneSource, "protected-original");
        WriteBytes(zoneStage, "prepared-output");
        WriteBytes(zoneSource.wstring() + L":Zone.Identifier",
            variant == 0u ? std::string(1024u * 1024u + 1u, 'z') : "source-zone");
        if (variant == 1u) WriteBytes(zoneSource.wstring() + L":unknown", "opaque");
        if (variant == 2u) WriteBytes(zoneStage.wstring() + L":Zone.Identifier", "other-zone");
        const auto identity = fasticc::QueryFileIdentity(zoneSource.wstring());
        if (variant != 2u) {
            const auto refusedBackup = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
                zoneSource.wstring(), fallbackUndo.wstring(), &identity);
            assert(!refusedBackup.Succeeded());
            assert(refusedBackup.backupPath.empty() && refusedBackup.mappingPath.empty());
        }
        const auto refusedReplace = fasticc::FileCommitTransaction::ReplaceSource(
            zoneSource.wstring(), zoneStage.wstring(), &identity, false);
        assert(!refusedReplace.committed);
        assert(refusedReplace.stage == (variant == 2u ? L"zone-copy" : L"source-streams"));
        assert(refusedReplace.errorCode == ERROR_INVALID_DATA);
        assert(ReadBytes(zoneSource) == "protected-original");
        assert(ReadBytes(zoneStage) == "prepared-output");
        if (variant == 2u) assert(ReadBytes(zoneStage.wstring() + L":Zone.Identifier") == "other-zone");
        assert(DeleteFileW(zoneSource.c_str()));
        assert(DeleteFileW(zoneStage.c_str()));
    }

    // A readonly checkpoint is conservatively unsupported by the byte-copy
    // path.  Preserve the source bytes and descriptor and expose the refusal
    // instead of returning a copy that silently loses the attribute.
    const auto readonlyCheckpointSource = root / L"readonly-checkpoint-source.bin";
    WriteBytes(readonlyCheckpointSource, "readonly-checkpoint");
    assert(SetFileAttributesW(
        readonlyCheckpointSource.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE);
    const auto readonlyCheckpointIdentity =
        fasticc::QueryFileIdentity(readonlyCheckpointSource.wstring());
    const auto readonlyCheckpointMetadata = CaptureOwnerAndDacl(readonlyCheckpointSource);
    const auto readonlyCheckpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
        readonlyCheckpointSource.wstring(), fallbackUndo.wstring(),
        &readonlyCheckpointIdentity);
    assert(!readonlyCheckpoint.Succeeded());
    assert(readonlyCheckpoint.error.find(L"不支持") != std::wstring::npos);
    assert(ReadBytes(readonlyCheckpointSource) == "readonly-checkpoint");
    assert(CaptureOwnerAndDacl(readonlyCheckpointSource).bytes == readonlyCheckpointMetadata.bytes);
    const auto readonlyCheckpointDestination = root / L"readonly-checkpoint-destination.bin";
    const auto readonlyRestore = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        readonlyCheckpointSource.wstring(), readonlyCheckpointDestination.wstring(),
        readonlyCheckpointIdentity);
    assert(!readonlyRestore.committed);
    assert(readonlyRestore.error.find(L"不支持") != std::wstring::npos);
    assert(!std::filesystem::exists(readonlyCheckpointDestination));
    assert(ReadBytes(readonlyCheckpointSource) == "readonly-checkpoint");
    assert(CaptureOwnerAndDacl(readonlyCheckpointSource).bytes == readonlyCheckpointMetadata.bytes);
    assert(SetFileAttributesW(
        readonlyCheckpointSource.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE);
    assert(DeleteFileW(readonlyCheckpointSource.c_str()) != FALSE);

    // A destination parent with a different inherited DACL still receives an
    // exact checkpoint descriptor.  Compare semantic Owner/DACL state rather
    // than the self-relative descriptor packing or auto-inherited control bit.
    const auto aclRestoreParent = root / L"acl-restore-parent";
    const auto aclRestoreDestination = aclRestoreParent / L"restored.bin";
    std::filesystem::create_directories(aclRestoreParent);
    SetDifferentProjectOwnedDacl(aclRestoreParent);
    const auto backupMetadataBeforeRestore = CaptureOwnerAndDacl(backup.backupPath);
    const auto aclRestore = fasticc::FileCommitTransaction::RestoreCheckpointNew(
        backup.backupPath, aclRestoreDestination.wstring(), backup.checkpointIdentity);
    assert(aclRestore.committed);
    assert(ReadBytes(aclRestoreDestination) == "before");
    const auto aclRestoreMetadata = CaptureOwnerAndDacl(aclRestoreDestination);
    assert(aclRestoreMetadata.ownerBytes == backupMetadataBeforeRestore.ownerBytes);
    assert(aclRestoreMetadata.daclPresent == backupMetadataBeforeRestore.daclPresent);
    assert(aclRestoreMetadata.daclBytes == backupMetadataBeforeRestore.daclBytes);
    assert(aclRestoreMetadata.daclProtected == backupMetadataBeforeRestore.daclProtected);
    assert(fasticc::SameFileIdentity(
        aclRestore.committedIdentity,
        fasticc::QueryFileIdentity(aclRestoreDestination.wstring())));
    assert(ReadBytes(backup.backupPath) == "before");
    const auto backupMetadataAfterRestore = CaptureOwnerAndDacl(backup.backupPath);
    assert(backupMetadataAfterRestore.ownerBytes == backupMetadataBeforeRestore.ownerBytes);
    assert(backupMetadataAfterRestore.daclPresent == backupMetadataBeforeRestore.daclPresent);
    assert(backupMetadataAfterRestore.daclBytes == backupMetadataBeforeRestore.daclBytes);
    assert(backupMetadataAfterRestore.daclProtected == backupMetadataBeforeRestore.daclProtected);
    assert(DeleteFileW(aclRestoreDestination.c_str()) != FALSE);

#if defined(QIEWER_ENABLE_TEST_HOOKS)
    // When a source file has an Owner SID that the current effective token
    // cannot assign (such as BUILTIN\Administrators under a UAC filtered token
    // or a foreign/previous-OS SID, causing CreateFileW with OWNER_SECURITY_INFORMATION
    // to return ERROR_INVALID_OWNER 1307), the independently created copy
    // can use the exact source DACL with the current token's default owner.
    // An edited replacement must still match the source owner.
    {
        ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironmentVariable unassignableOwner(
            L"QIEWER_TEST_UNASSIGNABLE_SOURCE_OWNER", L"1");
        const auto foreignOwnerSource = root / L"foreign-owner-source.bin";
        const auto foreignOwnerStage = root / L"foreign-owner-stage.bin";
        const auto foreignOwnerBadStage = root / L"foreign-owner-bad-stage.bin";
        const auto foreignOwnerRestore = root / L"foreign-owner-restored.bin";
        WriteBytes(foreignOwnerSource, "foreign-owner-original");
        WriteBytes(foreignOwnerSource.wstring() + L":Zone.Identifier", "[ZoneTransfer]\r\nZoneId=3\r\n");
        WriteBytes(foreignOwnerStage, "foreign-owner-cropped");
        WriteBytes(foreignOwnerBadStage, "foreign-owner-bad-dacl");
        SetDifferentProjectOwnedDacl(foreignOwnerBadStage);

        const auto foreignSourceIdentity =
            fasticc::QueryFileIdentity(foreignOwnerSource.wstring());
        const auto foreignSourceMetadata = CaptureOwnerAndDacl(foreignOwnerSource);
        const auto foreignStageMetadata = CaptureOwnerAndDacl(foreignOwnerStage);
        assert(foreignStageMetadata.daclBytes == foreignSourceMetadata.daclBytes);
        assert(foreignStageMetadata.daclProtected == foreignSourceMetadata.daclProtected);
        const auto foreignBadStageIdentity =
            fasticc::QueryFileIdentity(foreignOwnerBadStage.wstring());

        const auto foreignBadReplace = fasticc::FileCommitTransaction::ReplaceSource(
            foreignOwnerSource.wstring(), foreignOwnerBadStage.wstring(),
            &foreignSourceIdentity, true, &foreignBadStageIdentity);
        assert(!foreignBadReplace.committed);
        assert(foreignBadReplace.stage == L"stage-metadata");
        assert(foreignBadReplace.errorCode == ERROR_INVALID_DATA);
        assert(foreignBadReplace.error.find(L"所有者/DACL") != std::wstring::npos);
        assert(ReadBytes(foreignOwnerSource) == "foreign-owner-original");
        assert(DeleteFileW(foreignOwnerBadStage.c_str()) != FALSE);

        const auto foreignCheckpoint =
            fasticc::FileCommitTransaction::CreateUndoCheckpoint(
                foreignOwnerSource.wstring(), fallbackUndo.wstring(),
                &foreignSourceIdentity);
        assert(foreignCheckpoint.Succeeded());
        assert(foreignCheckpoint.errorCode == ERROR_SUCCESS);
        assert(ReadBytes(foreignCheckpoint.backupPath) == "foreign-owner-original");
        assert(ReadBytes(foreignCheckpoint.backupPath + L":Zone.Identifier") ==
            "[ZoneTransfer]\r\nZoneId=3\r\n");
        const auto foreignCheckpointMetadata =
            CaptureOwnerAndDacl(foreignCheckpoint.backupPath);
        assert(foreignCheckpointMetadata.daclPresent == foreignSourceMetadata.daclPresent);
        assert(foreignCheckpointMetadata.daclBytes == foreignSourceMetadata.daclBytes);
        assert(foreignCheckpointMetadata.daclProtected == foreignSourceMetadata.daclProtected);
        assert(foreignCheckpointMetadata.ownerBytes == foreignStageMetadata.ownerBytes);
        assert(CaptureOwnerAndDacl(foreignCheckpoint.mappingPath).ownerBytes == foreignStageMetadata.ownerBytes);

        const auto foreignStageIdentity =
            fasticc::QueryFileIdentity(foreignOwnerStage.wstring());
        const auto foreignReplace = fasticc::FileCommitTransaction::ReplaceSource(
            foreignOwnerSource.wstring(), foreignOwnerStage.wstring(),
            &foreignSourceIdentity, true, &foreignStageIdentity);
        assert(!foreignReplace.committed);
        assert(foreignReplace.stage == L"stage-metadata");
        assert(foreignReplace.errorCode == ERROR_INVALID_DATA);
        assert(foreignReplace.error.find(L"所有者/DACL") != std::wstring::npos);
        assert(fasticc::SameFileIdentity(foreignSourceIdentity,
            fasticc::QueryFileIdentity(foreignOwnerSource.wstring())));
        assert(ReadBytes(foreignOwnerSource) == "foreign-owner-original");
        assert(ReadBytes(foreignOwnerStage) == "foreign-owner-cropped");
        assert(ReadBytes(foreignOwnerSource.wstring() + L":Zone.Identifier") ==
            "[ZoneTransfer]\r\nZoneId=3\r\n");
        const auto foreignReplacedMetadata =
            CaptureOwnerAndDacl(foreignOwnerSource);
        assert(foreignReplacedMetadata.bytes == foreignSourceMetadata.bytes);

        const auto foreignRestored =
            fasticc::FileCommitTransaction::RestoreCheckpointNew(
                foreignCheckpoint.backupPath, foreignOwnerRestore.wstring(),
                foreignCheckpoint.checkpointIdentity);
        assert(foreignRestored.committed);
        assert(ReadBytes(foreignOwnerRestore) == "foreign-owner-original");
        assert(ReadBytes(foreignOwnerRestore.wstring() + L":Zone.Identifier") ==
            "[ZoneTransfer]\r\nZoneId=3\r\n");
        const auto foreignRestoredMetadata =
            CaptureOwnerAndDacl(foreignOwnerRestore);
        assert(foreignRestoredMetadata.daclPresent == foreignSourceMetadata.daclPresent);
        assert(foreignRestoredMetadata.daclBytes == foreignSourceMetadata.daclBytes);
        assert(foreignRestoredMetadata.daclProtected == foreignSourceMetadata.daclProtected);
        assert(foreignRestoredMetadata.ownerBytes == foreignStageMetadata.ownerBytes);

        assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
            foreignCheckpoint.backupPath, foreignCheckpoint.checkpointIdentity));
        assert(DeleteFileW(foreignOwnerSource.c_str()) != FALSE);
        assert(DeleteFileW(foreignOwnerStage.c_str()) != FALSE);
        assert(DeleteFileW(foreignOwnerRestore.c_str()) != FALSE);
    }

#else
    // The simulated owner failure is unavailable in production builds.
    // A real checkpoint still preserves the source and its security metadata.
    {
        ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironmentVariable failure(L"QIEWER_TEST_UNASSIGNABLE_SOURCE_OWNER", L"1");
        const auto sourceMetadata = CaptureOwnerAndDacl(source);
        const auto currentSourceIdentity = fasticc::QueryFileIdentity(source.wstring());
        const auto ordinary = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
            source.wstring(), fallbackUndo.wstring(), &currentSourceIdentity);
        assert(ordinary.Succeeded());
        const auto copiedMetadata = CaptureOwnerAndDacl(ordinary.backupPath);
        assert(copiedMetadata.ownerBytes == sourceMetadata.ownerBytes);
        assert(copiedMetadata.daclPresent == sourceMetadata.daclPresent);
        assert(copiedMetadata.daclBytes == sourceMetadata.daclBytes);
        assert(copiedMetadata.daclProtected == sourceMetadata.daclProtected);
        assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
            ordinary.backupPath, ordinary.checkpointIdentity));
    }
#endif

    const std::filesystem::path newStage = root / L"new-stage.bin";
    const std::filesystem::path destination = root / L"published.bin";
    WriteBytes(newStage, "published");
    auto published = fasticc::FileCommitTransaction::PublishNew(
        newStage.wstring(), destination.wstring());
    assert(published.committed);
    assert(fasticc::SameFileIdentity(published.committedIdentity,
        fasticc::QueryFileIdentity(destination.wstring())));
    assert(ReadBytes(destination) == "published");

    // A successful physical rename followed by failed confirmation is neither
    // an absent output nor permission to clean/replay its final pathname.
    const auto unknownStage = root / L"unknown-stage.bin";
    const auto unknownDestination = root / L"unknown-published.bin";
    WriteBytes(unknownStage, "publication-completed");
    const auto unknownStageIdentity = fasticc::QueryFileIdentity(unknownStage.wstring(), false);
    {
        ScopedEnvironmentVariable controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironmentVariable failure(L"QIEWER_TEST_PUBLISH_NEW_POST_IDENTITY_FAILURE", L"1");
        const auto unknown = fasticc::FileCommitTransaction::PublishNew(
            unknownStage.wstring(), unknownDestination.wstring(), &unknownStageIdentity);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        assert(!unknown.committed && unknown.publicationUnknown);
        assert(unknown.recoveryPath.empty() && !unknown.committedIdentity.valid);
#else
        assert(unknown.committed && !unknown.publicationUnknown);
        assert(fasticc::SameFileIdentity(unknown.committedIdentity,
            fasticc::QueryFileIdentity(unknownDestination.wstring(), false)));
        assert(unknown.recoveryPath.empty());
#endif
        assert(unknown.committedPath == unknownDestination.wstring());
        assert(!std::filesystem::exists(unknownStage));
        assert(ReadBytes(unknownDestination) == "publication-completed");
    }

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

    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        batchFirstBackup.backupPath, batchFirstBackup.checkpointIdentity));
    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        batchSecondBackup.backupPath, batchSecondBackup.checkpointIdentity));
    std::error_code batchRecoveryError;
    std::filesystem::remove(batchSecondResult.recoveryPath + L".journal", batchRecoveryError);
    std::filesystem::remove(batchSecondResult.recoveryPath, batchRecoveryError);

    assert(fasticc::FileCommitTransaction::DeleteUndoCheckpoint(
        backup.backupPath, backup.checkpointIdentity));

    // Native Recycle Bin restore safety & controlled pipeline matrix.
    {
        fasticc::FileCommitNativeRecycleItem invalidItem{};
        const auto invalidRes = fasticc::FileCommitTransaction::RestoreNativeRecycledSource(invalidItem);
        assert(!invalidRes.restored && invalidRes.errorCode == ERROR_INVALID_PARAMETER);

        const auto simFolder = root / L"native-restore-sim";
        const auto simBinFolder = root / L"native-restore-bin";
        std::filesystem::create_directories(simFolder);
        std::filesystem::create_directories(simBinFolder);

        const auto simOriginal = simFolder / L"photo.jpg";
        WriteBytes(simOriginal, "native-recycle-restore-payload");
        const auto simOrigIdentity = fasticc::QueryFileIdentity(simOriginal.wstring());
        const auto simBinFile = simBinFolder / L"$RTEST01.jpg";
        assert(MoveFileExW(simOriginal.c_str(), simBinFile.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE);
        const auto simBinIdentity = fasticc::QueryFileIdentity(simBinFile.wstring());
        assert(fasticc::SameFileIdentityIgnoringChangeTime(simOrigIdentity, simBinIdentity));

        fasticc::FileCommitNativeRecycleItem simItem{};
        simItem.originalPath = simOriginal.wstring();
        simItem.originalIdentity = simOrigIdentity;
        simItem.recycleFilePath = simBinFile.wstring();
        simItem.recycleIdentity = simBinIdentity;
        simItem.recycleDisplayName = simBinFile.wstring();

#if defined(QIEWER_ENABLE_TEST_HOOKS)
        // Non-controlled mode rejects the controlled test seam.
        assert(!fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
            simItem,
            [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                return ERROR_SUCCESS;
            }).restored);

        ScopedEnvironmentVariable controlledEnv(L"QIEWER_CONTROLLED_GUI_TEST", L"1");

        // Controlled context refuses live Shell restore.
        const auto liveRefused =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSource(simItem);
        assert(!liveRefused.restored && liveRefused.errorCode == ERROR_NOT_SUPPORTED);

        // Pre-cancelled restore never calls hook.
        bool cancelHookCalled = false;
        const auto preCancelled =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                simItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    cancelHookCalled = true;
                    return ERROR_SUCCESS;
                },
                []() { return true; });
        assert(!preCancelled.restored && preCancelled.cancelled &&
               preCancelled.errorCode == ERROR_CANCELLED && !cancelHookCalled);

        // Occupied original slot is refused with ERROR_ALREADY_EXISTS and preserves occupant.
        WriteBytes(simOriginal, "third-party-occupant");
        bool occupiedHookCalled = false;
        const auto occupiedRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                simItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    occupiedHookCalled = true;
                    return ERROR_SUCCESS;
                });
        assert(!occupiedRes.restored && occupiedRes.errorCode == ERROR_ALREADY_EXISTS && !occupiedHookCalled);
        assert(ReadBytes(simOriginal) == "third-party-occupant");
        assert(ReadBytes(simBinFile) == "native-recycle-restore-payload");
        assert(DeleteFileW(simOriginal.c_str()) != FALSE);

        // Missing parent folder returns ERROR_PATH_NOT_FOUND cleanly.
        fasticc::FileCommitNativeRecycleItem missingParentItem = simItem;
        missingParentItem.originalPath = (root / L"gone-folder" / L"photo.jpg").wstring();
        const auto missingParentRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                missingParentItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    return ERROR_SUCCESS;
                });
        assert(!missingParentRes.restored && missingParentRes.errorCode == ERROR_PATH_NOT_FOUND);

        // Missing recycle bin file returns ERROR_FILE_NOT_FOUND cleanly.
        fasticc::FileCommitNativeRecycleItem missingBinItem = simItem;
        missingBinItem.recycleFilePath = (simBinFolder / L"$RMISSING.jpg").wstring();
        const auto missingBinRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                missingBinItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    return ERROR_SUCCESS;
                });
        assert(!missingBinRes.restored && missingBinRes.errorCode == ERROR_FILE_NOT_FOUND);

        // Mismatched recycle identity is refused with ERROR_INVALID_DATA.
        const auto wrongBin = simBinFolder / L"$RWRONG.jpg";
        WriteBytes(wrongBin, "wrong-bin-object");
        fasticc::FileCommitNativeRecycleItem mismatchItem = simItem;
        mismatchItem.recycleFilePath = wrongBin.wstring();
        const auto mismatchRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                mismatchItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    return ERROR_SUCCESS;
                });
        assert(!mismatchRes.restored && mismatchRes.errorCode == ERROR_INVALID_DATA);
        assert(!std::filesystem::exists(simOriginal));
        assert(DeleteFileW(wrongBin.c_str()) != FALSE);

        // Race occupant written during invoke returns ERROR_ALREADY_EXISTS and preserves occupant.
        const auto raceRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                simItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    WriteBytes(simOriginal, "race-occupant");
                    return ERROR_SUCCESS;
                });
        assert(!raceRes.restored && raceRes.errorCode == ERROR_ALREADY_EXISTS);
        assert(ReadBytes(simOriginal) == "race-occupant");
        assert(DeleteFileW(simOriginal.c_str()) != FALSE);

        // Cancellation while waiting for delayed restore appearance returns cancelled + unconfirmed.
        bool cancelWait = false;
        const auto cancelWaitRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                simItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    cancelWait = true;
                    return ERROR_SUCCESS;
                },
                [&]() { return cancelWait; });
        assert(!cancelWaitRes.restored && cancelWaitRes.cancelled &&
               cancelWaitRes.unconfirmed && cancelWaitRes.errorCode == ERROR_CANCELLED);

        // Delayed async appearance succeeds once Shell move completes within poll window.
        std::thread delayedMover;
        const auto delayedRes =
            fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                simItem,
                [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                    delayedMover = std::thread([&]() {
                        Sleep(60u);
                        MoveFileExW(simBinFile.c_str(), simOriginal.c_str(), MOVEFILE_WRITE_THROUGH);
                    });
                    return ERROR_SUCCESS;
                });
        if (delayedMover.joinable()) delayedMover.join();
        assert(delayedRes.restored && delayedRes.errorCode == ERROR_SUCCESS);
        assert(fasticc::SameFileIdentityIgnoringChangeTime(simOrigIdentity, delayedRes.restoredIdentity));
        assert(ReadBytes(simOriginal) == "native-recycle-restore-payload");
        assert(!std::filesystem::exists(simBinFile));
#else
        // Controlled restore hooks are unavailable. Never enter the Shell:
        // cancellation must reject the real request before COM or file access.
        ScopedEnvironmentVariable controlledEnv(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        bool hookCalled = false;
        const auto seam = fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
            simItem, [&](const fasticc::FileCommitNativeRecycleItem&, const std::function<bool()>&) -> unsigned long {
                hookCalled = true;
                return ERROR_SUCCESS;
            });
        assert(!seam.restored && seam.errorCode == ERROR_NOT_SUPPORTED && !hookCalled);
        bool cancellationChecked = false;
        const auto cancelled = fasticc::FileCommitTransaction::RestoreNativeRecycledSource(
            simItem, nullptr, [&]() { cancellationChecked = true; return true; });
        assert(!cancelled.restored && cancelled.cancelled &&
            cancelled.errorCode == ERROR_CANCELLED && cancellationChecked);
        assert(!std::filesystem::exists(simOriginal));
        assert(ReadBytes(simBinFile) == "native-recycle-restore-payload");
        assert(fasticc::SameFileIdentity(simBinIdentity, fasticc::QueryFileIdentity(simBinFile.wstring())));
#endif
    }

    std::error_code error;
    std::filesystem::remove_all(root, error);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (argc >= 2 && std::wcscmp(argv[1], L"--child-replace") == 0)
        return RunReplaceChild(argc, argv);
    if (argc >= 2 && std::wcscmp(argv[1], L"--child-recycle") == 0)
        return RunRecycleChild(argc, argv);
    return RunTransactionParentTest();
}
