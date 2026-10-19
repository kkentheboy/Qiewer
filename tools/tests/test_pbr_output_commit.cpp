#include <windows.h>

#include "advanced_preview_host.h"
#include "diagnostics.h"
#include "file_commit_transaction.h"
#include <qiewer_preview/pbr/pbr_export.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace pbr_output_commit_test_fault {

enum class Mode : std::uint8_t {
    None,
    WriteFailure,
    PartialWrite,
    FlushFailure,
    CloseFailure,
    ReplaceStage,
};

Mode mode = Mode::None;
bool fired = false;
bool replacementReady = false;

void Arm(Mode next) {
    mode = next;
    fired = false;
    replacementReady = false;
}

void Reset() {
    mode = Mode::None;
    fired = false;
    replacementReady = false;
}

std::wstring FinalPath(HANDLE file) {
    std::vector<wchar_t> buffer(512u, L'\0');
    for (;;) {
        const DWORD length = GetFinalPathNameByHandleW(
            file, buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED);
        if (length == 0u) return {};
        if (length < buffer.size()) return std::wstring(buffer.data(), length);
        if (buffer.size() > std::numeric_limits<std::size_t>::max() / 2u) return {};
        buffer.resize(buffer.size() * 2u, L'\0');
    }
}

bool IsPbrStagePath(const std::wstring& path) noexcept {
    return path.find(L".qiewer-pbr-stage-") != std::wstring::npos;
}

void ReplaceStageObjectAfterClose(const std::wstring& path) {
    try {
        if (path.empty() || !IsPbrStagePath(path)) return;

        std::wstring moved = path + L".foreign";
        for (unsigned int attempt = 0u; attempt < 64u; ++attempt) {
            if (GetFileAttributesW(moved.c_str()) == INVALID_FILE_ATTRIBUTES) {
                const DWORD error = GetLastError();
                if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) break;
            }
            moved = path + L".foreign." + std::to_wstring(attempt + 1u);
        }
        if (!MoveFileExW(path.c_str(), moved.c_str(), MOVEFILE_WRITE_THROUGH)) return;

        HANDLE replacement = CreateFileW(
            path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ,
            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (replacement == INVALID_HANDLE_VALUE) return;
        const std::uint8_t bytes[] = {0xE1u, 0x7Au, 0x53u, 0x19u};
        DWORD written = 0u;
        const bool wrote = WriteFile(
            replacement, bytes, static_cast<DWORD>(sizeof(bytes)), &written, nullptr) != FALSE &&
            written == sizeof(bytes);
        const bool flushed = wrote && FlushFileBuffers(replacement) != FALSE;
        const bool closed = CloseHandle(replacement) != FALSE;
        replacementReady = wrote && flushed && closed;
    } catch (...) {
        replacementReady = false;
    }
}

} // namespace pbr_output_commit_test_fault

BOOL WINAPI QiewerPbrOutputCommitWriteFile(
    HANDLE file,
    LPCVOID buffer,
    DWORD bytesToWrite,
    LPDWORD bytesWritten,
    LPOVERLAPPED overlapped) {
    using namespace pbr_output_commit_test_fault;
    if (mode == Mode::WriteFailure && !fired) {
        fired = true;
        SetLastError(ERROR_WRITE_FAULT);
        if (bytesWritten) *bytesWritten = 0u;
        return FALSE;
    }
    if (mode == Mode::PartialWrite && !fired) {
        fired = true;
        const DWORD partial = bytesToWrite > 1u ? bytesToWrite - 1u : 0u;
        return ::WriteFile(file, buffer, partial, bytesWritten, overlapped);
    }
    return ::WriteFile(file, buffer, bytesToWrite, bytesWritten, overlapped);
}

BOOL WINAPI QiewerPbrOutputCommitFlushFileBuffers(HANDLE file) {
    using namespace pbr_output_commit_test_fault;
    if (mode == Mode::FlushFailure && !fired) {
        fired = true;
        SetLastError(ERROR_WRITE_FAULT);
        return FALSE;
    }
    return ::FlushFileBuffers(file);
}

BOOL WINAPI QiewerPbrOutputCommitCloseHandle(HANDLE file) {
    using namespace pbr_output_commit_test_fault;
    const std::wstring path =
        (mode == Mode::CloseFailure || mode == Mode::ReplaceStage) ? FinalPath(file) : std::wstring();
    const bool stage = IsPbrStagePath(path);
    const Mode requested = mode;
    const bool inject = stage && !fired &&
        (requested == Mode::CloseFailure || requested == Mode::ReplaceStage);
    const BOOL closed = ::CloseHandle(file);
    if (!inject) return closed;
    fired = true;
    if (requested == Mode::ReplaceStage) {
        // The real stage handle has been released. Leave that object at a
        // sibling and put a different object at the original stage path.
        ReplaceStageObjectAfterClose(path);
        return closed;
    }
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
}

#define WriteFile QiewerPbrOutputCommitWriteFile
#define FlushFileBuffers QiewerPbrOutputCommitFlushFileBuffers
#define CloseHandle QiewerPbrOutputCommitCloseHandle
#include "../../src/advanced_preview_host.cpp"
#undef CloseHandle
#undef FlushFileBuffers
#undef WriteFile

namespace fasticc::pbr_output_commit_test {

using pbr_output_commit_test_fault::Mode;

bool Expect(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "PBR output commit test: " << message << "\n";
    return false;
}

std::filesystem::path FindProjectRoot() {
    std::error_code error;
    auto current = std::filesystem::absolute(std::filesystem::current_path(), error);
    if (error) return std::filesystem::current_path();
    for (unsigned int depth = 0u; depth < 8u; ++depth) {
        if (std::filesystem::is_regular_file(current / L"CMakeLists.txt", error) &&
            std::filesystem::is_directory(current / L"src", error)) {
            return current;
        }
        const auto parent = current.parent_path();
        if (parent == current || parent.empty()) break;
        current = parent;
    }
    return std::filesystem::absolute(std::filesystem::current_path(), error);
}

bool CreateArtifactDirectory(std::filesystem::path& directory) {
    const auto artifacts = FindProjectRoot() / L"test_artifacts";
    if (!CreateDirectoryW(artifacts.c_str(), nullptr)) {
        const DWORD error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS ||
            GetFileAttributesW(artifacts.c_str()) == INVALID_FILE_ATTRIBUTES) {
            return false;
        }
    }
    const std::wstring prefix = L"pbr-output-commit-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64());
    for (unsigned int attempt = 0u; attempt < 128u; ++attempt) {
        directory = artifacts / (prefix + L"-" + std::to_wstring(attempt));
        if (CreateDirectoryW(directory.c_str(), nullptr)) return true;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    }
    return false;
}

bool WriteNewFile(const std::filesystem::path& path,
                 const std::vector<std::uint8_t>& bytes) {
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0u;
    const bool wrote = bytes.empty() ||
        (WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) != FALSE &&
         written == bytes.size());
    const bool flushed = wrote && FlushFileBuffers(file) != FALSE;
    const bool closed = CloseHandle(file) != FALSE;
    return wrote && flushed && closed;
}

bool ReadFileBytes(const std::filesystem::path& path,
                   std::vector<std::uint8_t>& bytes) {
    bytes.clear();
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 ||
        static_cast<unsigned long long>(size.QuadPart) >
            static_cast<unsigned long long>(std::numeric_limits<std::size_t>::max())) {
        CloseHandle(file);
        return false;
    }
    bytes.resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t offset = 0u;
    bool ok = true;
    while (offset < bytes.size()) {
        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(
            bytes.size() - offset, static_cast<std::size_t>(MAXDWORD)));
        DWORD got = 0u;
        if (!ReadFile(file, bytes.data() + offset, request, &got, nullptr) || got != request) {
            ok = false;
            break;
        }
        offset += got;
    }
    if (!CloseHandle(file)) ok = false;
    if (!ok) bytes.clear();
    return ok;
}

bool CaptureAuthorization(const std::filesystem::path& source,
                          const std::filesystem::path& target,
                          PbrExportAuthorization& authorization) {
    std::wstring error;
    if (CapturePbrExportAuthorization(
            target.wstring(), source.wstring(), authorization, error)) {
        return true;
    }
    std::wcerr << L"PBR output commit test: authorization failed: " << error << L"\n";
    return false;
}

bool RunPayload(const PbrExportAuthorization& authorization,
                const std::vector<std::uint8_t>& payload,
                std::wstring& error) {
    return EncodeAndCommitPbrStage(
        authorization,
        [&payload](std::vector<std::uint8_t>& bytes, std::string&) {
            bytes = payload;
            return true;
        },
        error);
}

bool RenameObjectWithoutReplacement(const std::filesystem::path& source,
                                    const std::filesystem::path& destination) {
    HANDLE file = CreateFileW(
        source.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const std::size_t nameBytes = destination.wstring().size() * sizeof(wchar_t);
    if (nameBytes > static_cast<std::size_t>(MAXDWORD) - sizeof(FILE_RENAME_INFO)) {
        CloseHandle(file);
        return false;
    }
    std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename->ReplaceIfExists = FALSE;
    rename->RootDirectory = nullptr;
    rename->FileNameLength = static_cast<DWORD>(nameBytes);
    if (nameBytes != 0u) {
        std::memcpy(rename->FileName, destination.wstring().data(), nameBytes);
    }
    const bool renamed = SetFileInformationByHandle(
        file, FileRenameInfo, rename, static_cast<DWORD>(buffer.size())) != FALSE;
    const bool closed = CloseHandle(file) != FALSE;
    return renamed && closed;
}

bool FailurePreservesSentinel(const std::filesystem::path& runDirectory,
                              const std::filesystem::path& source,
                              Mode mode,
                              const wchar_t* label) {
    const auto target = runDirectory / (std::wstring(label) + L"-target.bin");
    const std::vector<std::uint8_t> sentinel = {0x51u, 0x45u, 0x57u, 0x52u, 0x01u};
    const std::vector<std::uint8_t> payload = {0xA1u, 0xA2u, 0xA3u, 0xA4u, 0xA5u, 0xA6u};
    if (!WriteNewFile(target, sentinel)) return false;

    PbrExportAuthorization authorization;
    if (!CaptureAuthorization(source, target, authorization)) return false;
    pbr_output_commit_test_fault::Arm(mode);
    std::wstring error;
    const bool committed = RunPayload(authorization, payload, error);
    pbr_output_commit_test_fault::Reset();

    std::vector<std::uint8_t> actual;
    return Expect(!committed, "fault-injected PBR export unexpectedly committed") &&
        Expect(ReadFileBytes(target, actual), "failed to read sentinel after PBR failure") &&
        Expect(actual == sentinel, "PBR failure changed the existing sentinel");
}

bool TargetReplacementPreservesNewObject(const std::filesystem::path& runDirectory,
                                         const std::filesystem::path& source) {
    const auto target = runDirectory / L"target-replaced.bin";
    const auto oldPath = runDirectory / L"target-replaced.old-object.bin";
    const std::vector<std::uint8_t> oldBytes = {0x10u, 0x11u, 0x12u};
    const std::vector<std::uint8_t> newBytes = {0x90u, 0x91u, 0x92u, 0x93u};
    if (!WriteNewFile(target, oldBytes)) return false;

    PbrExportAuthorization authorization;
    if (!CaptureAuthorization(source, target, authorization) ||
        !RenameObjectWithoutReplacement(target, oldPath) ||
        !WriteNewFile(target, newBytes)) {
        return false;
    }
    std::wstring error;
    const bool committed = RunPayload(authorization, {0x31u, 0x32u, 0x33u}, error);

    std::vector<std::uint8_t> actualTarget;
    std::vector<std::uint8_t> actualOld;
    return Expect(!committed, "authorized target replacement was overwritten") &&
        Expect(ReadFileBytes(target, actualTarget), "failed to read replaced target") &&
        Expect(actualTarget == newBytes, "new target object changed after authorization") &&
        Expect(ReadFileBytes(oldPath, actualOld), "failed to read original renamed object") &&
        Expect(actualOld == oldBytes, "original target object was modified");
}

bool NewTargetRacePreservesClaimant(const std::filesystem::path& runDirectory,
                                    const std::filesystem::path& source) {
    const auto target = runDirectory / L"new-target-race.bin";
    const std::vector<std::uint8_t> claimant = {0xC1u, 0xC2u, 0xC3u};
    PbrExportAuthorization authorization;
    if (!CaptureAuthorization(source, target, authorization) || authorization.targetExists ||
        !WriteNewFile(target, claimant)) {
        return false;
    }
    std::wstring error;
    const bool committed = RunPayload(authorization, {0x41u, 0x42u, 0x43u}, error);
    std::vector<std::uint8_t> actual;
    return Expect(!committed, "new target race unexpectedly replaced the claimant") &&
        Expect(ReadFileBytes(target, actual), "failed to read new target claimant") &&
        Expect(actual == claimant, "new target claimant changed after failed publish");
}

bool StageReplacementIsRejected(const std::filesystem::path& runDirectory,
                                const std::filesystem::path& source) {
    const auto target = runDirectory / L"stage-replacement-target.bin";
    const std::vector<std::uint8_t> sentinel = {0x71u, 0x72u, 0x73u};
    if (!WriteNewFile(target, sentinel)) return false;
    PbrExportAuthorization authorization;
    if (!CaptureAuthorization(source, target, authorization)) return false;

    pbr_output_commit_test_fault::Arm(Mode::ReplaceStage);
    std::wstring error;
    const bool committed = RunPayload(authorization, {0x61u, 0x62u, 0x63u}, error);
    const bool replacementReady = pbr_output_commit_test_fault::replacementReady;
    pbr_output_commit_test_fault::Reset();

    std::vector<std::uint8_t> actual;
    return Expect(replacementReady, "stage replacement fault was not installed") &&
        Expect(!committed, "replaced stage object was published") &&
        Expect(ReadFileBytes(target, actual), "failed to read sentinel after stage replacement") &&
        Expect(actual == sentinel, "stage replacement changed the existing target");
}

qiewer::preview::pbr::Result MakePbrResult() {
    qiewer::preview::pbr::Result result;
    result.diffuse.width = 2u;
    result.diffuse.height = 1u;
    result.diffuse.pixels = {0x10u, 0x20u, 0x30u, 0xFFu, 0x90u, 0x80u, 0x70u, 0xFFu};
    result.height.width = 2u;
    result.height.height = 1u;
    result.height.pixels = {0x22u, 0xEEu};
    result.normal.width = 2u;
    result.normal.height = 1u;
    result.normal.pixels = {0x80u, 0x80u, 0xFFu, 0xFFu, 0x40u, 0x90u, 0xE0u, 0xFFu};
    result.roughness.width = 2u;
    result.roughness.height = 1u;
    result.roughness.pixels = {0x33u, 0xCCu};
    result.ao.width = 2u;
    result.ao.height = 1u;
    result.ao.pixels = {0x44u, 0xBBu};
    result.metallic.uniform = true;
    result.metallic.uniformValue = 0u;
    return result;
}

bool SuccessfulZipAndSingleMatchBytes(const std::filesystem::path& runDirectory,
                                      const std::filesystem::path& source) {
    const auto result = MakePbrResult();
    qiewer::preview::pbr::ExportOptions options;
    options.projectName = "PBRCommitTest";
    options.format = qiewer::preview::pbr::ExportFormat::Tga;
    options.include = qiewer::preview::pbr::Map::Diffuse |
        qiewer::preview::pbr::Map::Height;

    std::vector<qiewer::preview::pbr::EncodedFile> expectedFiles;
    std::string encodeError;
    if (!qiewer::preview::pbr::EncodeMapSet(result, options, expectedFiles, &encodeError)) {
        return false;
    }
    std::vector<std::uint8_t> expectedZip;
    if (!qiewer::preview::pbr::BuildZipBundle(
            expectedFiles, options.projectName, expectedZip, &encodeError)) {
        return false;
    }

    const auto zipPath = runDirectory / L"successful.zip";
    PbrExportAuthorization zipAuthorization;
    if (!CaptureAuthorization(source, zipPath, zipAuthorization)) return false;
    std::wstring error;
    const bool zipCommitted = EncodeAndCommitPbrStage(
        zipAuthorization,
        [&result, options](std::vector<std::uint8_t>& bytes, std::string& encoderError) {
            std::vector<qiewer::preview::pbr::EncodedFile> files;
            if (!qiewer::preview::pbr::EncodeMapSet(result, options, files, &encoderError) ||
                !qiewer::preview::pbr::BuildZipBundle(
                    files, options.projectName, bytes, &encoderError)) {
                return false;
            }
            return true;
        },
        error);
    std::vector<std::uint8_t> actualZip;
    if (!Expect(zipCommitted, "successful ZIP export did not commit") ||
        !Expect(ReadFileBytes(zipPath, actualZip), "failed to read successful ZIP export") ||
        !Expect(actualZip == expectedZip, "successful ZIP bytes differ from encoder output")) {
        return false;
    }

    qiewer::preview::pbr::EncodedFile expectedSingle;
    if (!qiewer::preview::pbr::EncodeSingle(
            qiewer::preview::pbr::Map::Diffuse, result,
            qiewer::preview::pbr::ExportFormat::Tga, 90, expectedSingle, &encodeError)) {
        return false;
    }
    const auto singlePath = runDirectory / L"successful.tga";
    PbrExportAuthorization singleAuthorization;
    if (!CaptureAuthorization(source, singlePath, singleAuthorization)) return false;
    const bool singleCommitted = EncodeAndCommitPbrStage(
        singleAuthorization,
        [&result](std::vector<std::uint8_t>& bytes, std::string& encoderError) {
            qiewer::preview::pbr::EncodedFile encoded;
            if (!qiewer::preview::pbr::EncodeSingle(
                    qiewer::preview::pbr::Map::Diffuse, result,
                    qiewer::preview::pbr::ExportFormat::Tga, 90, encoded, &encoderError)) {
                return false;
            }
            bytes = std::move(encoded.bytes);
            return true;
        },
        error);
    std::vector<std::uint8_t> actualSingle;
    return Expect(singleCommitted, "successful single-map export did not commit") &&
        Expect(ReadFileBytes(singlePath, actualSingle), "failed to read successful single export") &&
        Expect(actualSingle == expectedSingle.bytes,
            "successful single-map bytes differ from encoder output");
}

} // namespace fasticc::pbr_output_commit_test

int main() {
    std::filesystem::path runDirectory;
    if (!fasticc::pbr_output_commit_test::CreateArtifactDirectory(runDirectory)) {
        std::cerr << "PBR output commit test: cannot create test_artifacts directory\n";
        return 1;
    }
    const auto source = runDirectory / L"source.bin";
    if (!fasticc::pbr_output_commit_test::WriteNewFile(
            source, {0x01u, 0x02u, 0x03u, 0x04u})) {
        std::cerr << "PBR output commit test: cannot create source fixture\n";
        return 1;
    }

    using fasticc::pbr_output_commit_test::FailurePreservesSentinel;
    using fasticc::pbr_output_commit_test::NewTargetRacePreservesClaimant;
    using fasticc::pbr_output_commit_test::StageReplacementIsRejected;
    using fasticc::pbr_output_commit_test::SuccessfulZipAndSingleMatchBytes;
    using fasticc::pbr_output_commit_test::TargetReplacementPreservesNewObject;
    using pbr_output_commit_test_fault::Mode;

    bool ok = true;
    ok = FailurePreservesSentinel(runDirectory, source, Mode::WriteFailure, L"write-failure") && ok;
    ok = FailurePreservesSentinel(runDirectory, source, Mode::PartialWrite, L"partial-write") && ok;
    ok = FailurePreservesSentinel(runDirectory, source, Mode::FlushFailure, L"flush-failure") && ok;
    ok = FailurePreservesSentinel(runDirectory, source, Mode::CloseFailure, L"close-failure") && ok;
    ok = TargetReplacementPreservesNewObject(runDirectory, source) && ok;
    ok = NewTargetRacePreservesClaimant(runDirectory, source) && ok;
    ok = StageReplacementIsRejected(runDirectory, source) && ok;
    ok = SuccessfulZipAndSingleMatchBytes(runDirectory, source) && ok;
    return ok ? 0 : 1;
}
