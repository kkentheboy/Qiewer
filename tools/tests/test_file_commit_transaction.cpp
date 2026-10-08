#include "file_commit_transaction.h"
#include "file_identity.h"

#include <windows.h>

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

    fasticc::FileCommitTransaction::DeleteUndoCheckpoint(backup.backupPath);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    return 0;
}
