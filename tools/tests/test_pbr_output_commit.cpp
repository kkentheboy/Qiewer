#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "advanced_preview_host.h"
#include "diagnostics.h"
#include "file_commit_transaction.h"
#include <qiewer_preview/pbr/pbr_export.h>

#include <algorithm>
#include <array>
#include <cmath>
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

struct DecodedWicImage {
    GUID container{};
    WICPixelFormatGUID nativeFormat{};
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<std::uint8_t> rgba;
    std::vector<std::uint8_t> gray;
};

bool DecodeWicBytes(const std::vector<std::uint8_t>& bytes, DecodedWicImage& out) {
    using Microsoft::WRL::ComPtr;
    out = {};
    if (bytes.empty()) return false;
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool ownCom = SUCCEEDED(comHr);
    struct ComGuard {
        bool own = false;
        ~ComGuard() { if (own) CoUninitialize(); }
    } guard{ownCom};
    if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) return false;

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream))) return false;
    if (FAILED(stream->InitializeFromMemory(
            const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size())))) return false;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) return false;
    if (FAILED(decoder->GetContainerFormat(&out.container))) return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0u, &frame))) return false;
    UINT w = 0u, h = 0u;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0u || h == 0u) return false;
    if (FAILED(frame->GetPixelFormat(&out.nativeFormat))) return false;
    out.width = w;
    out.height = h;

    ComPtr<IWICFormatConverter> rgbaConv;
    if (FAILED(factory->CreateFormatConverter(&rgbaConv))) return false;
    if (FAILED(rgbaConv->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return false;
    out.rgba.resize(static_cast<std::size_t>(w) * h * 4u);
    if (FAILED(rgbaConv->CopyPixels(
            nullptr, w * 4u, static_cast<UINT>(out.rgba.size()), out.rgba.data()))) return false;

    if (IsEqualGUID(out.nativeFormat, GUID_WICPixelFormat8bppGray)) {
        out.gray.resize(static_cast<std::size_t>(w) * h);
        if (FAILED(frame->CopyPixels(
                nullptr, w, static_cast<UINT>(out.gray.size()), out.gray.data()))) return false;
    }
    return true;
}

struct ZipEntryView {
    std::string path;
    std::vector<std::uint8_t> data;
};

bool ParseStoredZip(const std::vector<std::uint8_t>& zip, std::vector<ZipEntryView>& entries) {
    entries.clear();
    auto u16 = [&](std::size_t off) -> std::uint16_t {
        return static_cast<std::uint16_t>(zip[off] | (static_cast<std::uint16_t>(zip[off + 1u]) << 8u));
    };
    auto u32 = [&](std::size_t off) -> std::uint32_t {
        return static_cast<std::uint32_t>(u16(off)) |
               (static_cast<std::uint32_t>(u16(off + 2u)) << 16u);
    };
    std::size_t pos = 0u;
    while (pos + 4u <= zip.size()) {
        const std::uint32_t sig = u32(pos);
        if (sig == 0x02014b50u || sig == 0x06054b50u) break;
        if (sig != 0x04034b50u || pos + 30u > zip.size()) return false;
        const std::uint16_t method = u16(pos + 8u);
        const std::uint32_t compSize = u32(pos + 18u);
        const std::uint32_t uncompSize = u32(pos + 22u);
        const std::uint16_t nameLen = u16(pos + 26u);
        const std::uint16_t extraLen = u16(pos + 28u);
        if (method != 0u || compSize != uncompSize) return false;
        const std::size_t nameOff = pos + 30u;
        const std::size_t dataOff = nameOff + nameLen + extraLen;
        if (dataOff + compSize > zip.size()) return false;
        ZipEntryView entry;
        entry.path.assign(reinterpret_cast<const char*>(zip.data() + nameOff), nameLen);
        entry.data.assign(zip.begin() + static_cast<std::ptrdiff_t>(dataOff),
                          zip.begin() + static_cast<std::ptrdiff_t>(dataOff + compSize));
        entries.push_back(std::move(entry));
        pos = dataOff + compSize;
    }
    return !entries.empty();
}

qiewer::preview::pbr::Result MakeRichWicPbrResult(bool uniformMetallic) {
    constexpr std::uint32_t w = 32u;
    constexpr std::uint32_t h = 24u;
    qiewer::preview::pbr::Result r;
    r.diffuse.width = w; r.diffuse.height = h;
    r.diffuse.pixels.resize(static_cast<std::size_t>(w) * h * 4u);
    r.normal.width = w; r.normal.height = h;
    r.normal.pixels.resize(static_cast<std::size_t>(w) * h * 4u);
    r.height.width = w; r.height.height = h;
    r.height.pixels.resize(static_cast<std::size_t>(w) * h);
    r.roughness.width = w; r.roughness.height = h;
    r.roughness.pixels.resize(static_cast<std::size_t>(w) * h);
    r.ao.width = w; r.ao.height = h;
    r.ao.pixels.resize(static_cast<std::size_t>(w) * h);
    r.metallic.width = w; r.metallic.height = h;
    r.metallic.uniform = uniformMetallic;
    r.metallic.uniformValue = 0u;
    if (!uniformMetallic) r.metallic.pixels.resize(static_cast<std::size_t>(w) * h);

    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t gi = static_cast<std::size_t>(y) * w + x;
            const std::size_t pi = gi * 4u;
            // High-frequency color + distinct alpha values (64, 128, 255) and vivid red quadrant
            const bool redBlock = (x < w / 2u && y < h / 2u);
            const std::uint8_t checker = ((x ^ y) & 1u) ? 30u : 0u;
            r.diffuse.pixels[pi + 0u] = redBlock ? static_cast<std::uint8_t>(220u + checker) : static_cast<std::uint8_t>(30u + (x * 6u) % 200u);
            r.diffuse.pixels[pi + 1u] = redBlock ? static_cast<std::uint8_t>(20u + checker) : static_cast<std::uint8_t>(40u + (y * 8u) % 180u);
            r.diffuse.pixels[pi + 2u] = redBlock ? static_cast<std::uint8_t>(25u) : static_cast<std::uint8_t>(200u - (x * 4u) % 150u);
            r.diffuse.pixels[pi + 3u] = (x < w / 3u) ? 64u : ((x < (2u * w) / 3u) ? 128u : 255u);

            r.normal.pixels[pi + 0u] = static_cast<std::uint8_t>(110u + (x % 32u));
            r.normal.pixels[pi + 1u] = static_cast<std::uint8_t>(120u + (y % 24u));
            r.normal.pixels[pi + 2u] = 250u;
            r.normal.pixels[pi + 3u] = 255u;

            r.height.pixels[gi] = static_cast<std::uint8_t>((x * 7u + y * 5u) & 0xffu);
            r.roughness.pixels[gi] = static_cast<std::uint8_t>(40u + ((x * 5u + y * 3u) % 180u));
            r.ao.pixels[gi] = static_cast<std::uint8_t>(180u + ((x + y) % 75u));
            if (!uniformMetallic) {
                r.metallic.pixels[gi] = (x < w / 2u) ? 240u : 15u;
            }
        }
    }
    return r;
}

bool WindowsWicPngAndJpegOutputMatchesDecodedPixels(const std::filesystem::path& runDirectory,
                                                    const std::filesystem::path& source) {
    using namespace qiewer::preview::pbr;
    const Result fullResult = MakeRichWicPbrResult(false);
    const Result noMetalResult = MakeRichWicPbrResult(true);
    std::wstring error;

    // 1. PNG RGBA (Diffuse with alpha) + PNG Grayscale (Height) via commit pipeline.
    {
        const auto pngDiffusePath = runDirectory / L"wic_diffuse.png";
        PbrExportAuthorization auth;
        if (!CaptureAuthorization(source, pngDiffusePath, auth)) return false;
        const bool ok = EncodeAndCommitPbrStage(
            auth,
            [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                EncodedFile f;
                if (!EncodeSingle(Map::Diffuse, fullResult, ExportFormat::Png, 90, f, &encErr)) return false;
                bytes = std::move(f.bytes);
                return true;
            },
            error);
        std::vector<std::uint8_t> diskBytes;
        DecodedWicImage decoded;
        if (!Expect(ok, "PNG RGBA commit failed") ||
            !Expect(ReadFileBytes(pngDiffusePath, diskBytes), "read PNG RGBA failed") ||
            !Expect(DecodeWicBytes(diskBytes, decoded), "WIC decode PNG RGBA failed") ||
            !Expect(IsEqualGUID(decoded.container, GUID_ContainerFormatPng), "PNG RGBA container mismatch") ||
            !Expect(decoded.width == fullResult.diffuse.width && decoded.height == fullResult.diffuse.height,
                    "PNG RGBA dimensions mismatch") ||
            !Expect(IsEqualGUID(decoded.nativeFormat, GUID_WICPixelFormat32bppBGRA),
                    "PNG RGBA native pixel format should preserve 32bppBGRA alpha") ||
            !Expect(decoded.rgba == fullResult.diffuse.pixels,
                    "PNG RGBA decoded pixels/alpha do not match lossless source")) {
            return false;
        }
    }
    {
        const auto pngHeightPath = runDirectory / L"wic_height.png";
        PbrExportAuthorization auth;
        if (!CaptureAuthorization(source, pngHeightPath, auth)) return false;
        const bool ok = EncodeAndCommitPbrStage(
            auth,
            [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                EncodedFile f;
                if (!EncodeSingle(Map::Height, fullResult, ExportFormat::Png, 90, f, &encErr)) return false;
                bytes = std::move(f.bytes);
                return true;
            },
            error);
        std::vector<std::uint8_t> diskBytes;
        DecodedWicImage decoded;
        if (!Expect(ok, "PNG Grayscale commit failed") ||
            !Expect(ReadFileBytes(pngHeightPath, diskBytes), "read PNG Grayscale failed") ||
            !Expect(DecodeWicBytes(diskBytes, decoded), "WIC decode PNG Grayscale failed") ||
            !Expect(IsEqualGUID(decoded.container, GUID_ContainerFormatPng), "PNG Gray container mismatch") ||
            !Expect(decoded.width == fullResult.height.width && decoded.height == fullResult.height.height,
                    "PNG Gray dimensions mismatch") ||
            !Expect(IsEqualGUID(decoded.nativeFormat, GUID_WICPixelFormat8bppGray),
                    "PNG Gray native format should be 8bppGray") ||
            !Expect(decoded.gray == fullResult.height.pixels,
                    "PNG Gray decoded pixels do not match lossless source")) {
            return false;
        }
    }

    // 2. JPEG Color (quality 95 vs 20, RGB channel order) + JPEG Grayscale (Height).
    {
        const auto jpgHighPath = runDirectory / L"wic_diffuse_q95.jpg";
        const auto jpgLowPath = runDirectory / L"wic_diffuse_q20.jpg";
        PbrExportAuthorization authHigh, authLow;
        if (!CaptureAuthorization(source, jpgHighPath, authHigh) ||
            !CaptureAuthorization(source, jpgLowPath, authLow)) return false;
        const bool okHigh = EncodeAndCommitPbrStage(
            authHigh,
            [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                EncodedFile f;
                if (!EncodeSingle(Map::Diffuse, fullResult, ExportFormat::Jpeg, 95, f, &encErr)) return false;
                bytes = std::move(f.bytes);
                return true;
            },
            error);
        const bool okLow = EncodeAndCommitPbrStage(
            authLow,
            [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                EncodedFile f;
                if (!EncodeSingle(Map::Diffuse, fullResult, ExportFormat::Jpeg, 20, f, &encErr)) return false;
                bytes = std::move(f.bytes);
                return true;
            },
            error);
        std::vector<std::uint8_t> highBytes, lowBytes;
        DecodedWicImage highDec, lowDec;
        if (!Expect(okHigh && okLow, "JPEG color commit failed") ||
            !Expect(ReadFileBytes(jpgHighPath, highBytes) && ReadFileBytes(jpgLowPath, lowBytes),
                    "read JPEG color failed") ||
            !Expect(DecodeWicBytes(highBytes, highDec) && DecodeWicBytes(lowBytes, lowDec),
                    "WIC decode JPEG color failed") ||
            !Expect(IsEqualGUID(highDec.container, GUID_ContainerFormatJpeg) &&
                    IsEqualGUID(lowDec.container, GUID_ContainerFormatJpeg),
                    "JPEG container mismatch") ||
            !Expect(highDec.width == fullResult.diffuse.width && highDec.height == fullResult.diffuse.height,
                    "JPEG color dimensions mismatch") ||
            !Expect(highBytes.size() > lowBytes.size(),
                    "JPEG quality 95 output should be larger than quality 20")) {
            return false;
        }
        auto rgbMae = [&](const DecodedWicImage& dec) -> double {
            double total = 0.0;
            const std::size_t pixels = static_cast<std::size_t>(dec.width) * dec.height;
            for (std::size_t i = 0; i < pixels; ++i) {
                total += std::abs(static_cast<int>(dec.rgba[i * 4u + 0u]) - static_cast<int>(fullResult.diffuse.pixels[i * 4u + 0u]));
                total += std::abs(static_cast<int>(dec.rgba[i * 4u + 1u]) - static_cast<int>(fullResult.diffuse.pixels[i * 4u + 1u]));
                total += std::abs(static_cast<int>(dec.rgba[i * 4u + 2u]) - static_cast<int>(fullResult.diffuse.pixels[i * 4u + 2u]));
            }
            return total / static_cast<double>(pixels * 3u);
        };
        const double maeHigh = rgbMae(highDec);
        const double maeLow = rgbMae(lowDec);
        // Verify R vs B channel order on the vivid red quadrant pixel (4, 4).
        const std::size_t probe = (4u * highDec.width + 4u) * 4u;
        if (!Expect(maeHigh < maeLow && maeHigh < 12.0,
                    "JPEG quality 95 should have lower reconstruction error than quality 20") ||
            !Expect(highDec.rgba[probe + 0u] > 190u && highDec.rgba[probe + 2u] < 70u,
                    "JPEG color channel order R/B appears swapped")) {
            return false;
        }
    }
    {
        const auto jpgGrayPath = runDirectory / L"wic_height.jpg";
        PbrExportAuthorization auth;
        if (!CaptureAuthorization(source, jpgGrayPath, auth)) return false;
        const bool ok = EncodeAndCommitPbrStage(
            auth,
            [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                EncodedFile f;
                if (!EncodeSingle(Map::Height, fullResult, ExportFormat::Jpeg, 92, f, &encErr)) return false;
                bytes = std::move(f.bytes);
                return true;
            },
            error);
        std::vector<std::uint8_t> diskBytes;
        DecodedWicImage decoded;
        if (!Expect(ok, "JPEG Grayscale commit failed") ||
            !Expect(ReadFileBytes(jpgGrayPath, diskBytes), "read JPEG Grayscale failed") ||
            !Expect(DecodeWicBytes(diskBytes, decoded), "WIC decode JPEG Grayscale failed") ||
            !Expect(IsEqualGUID(decoded.container, GUID_ContainerFormatJpeg), "JPEG Gray container mismatch") ||
            !Expect(decoded.width == fullResult.height.width && decoded.height == fullResult.height.height,
                    "JPEG Gray dimensions mismatch") ||
            !Expect(IsEqualGUID(decoded.nativeFormat, GUID_WICPixelFormat8bppGray),
                    "JPEG Gray native format should be 8bppGray")) {
            return false;
        }
        double grayMae = 0.0;
        for (std::size_t i = 0; i < decoded.gray.size(); ++i) {
            grayMae += std::abs(static_cast<int>(decoded.gray[i]) - static_cast<int>(fullResult.height.pixels[i]));
        }
        grayMae /= static_cast<double>(decoded.gray.size());
        if (!Expect(grayMae < 8.0, "JPEG Grayscale decoded values diverged too far from source")) return false;
    }

    // 3. PNG and JPEG ZIP bundles: 6 maps when metallic enabled, 5 maps when uniform metallic disabled.
    for (const ExportFormat fmt : {ExportFormat::Png, ExportFormat::Jpeg}) {
        const std::string ext = (fmt == ExportFormat::Png) ? "png" : "jpg";
        const GUID expectedContainer = (fmt == ExportFormat::Png)
            ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg;

        // 6-map ZIP (metallic enabled / non-uniform)
        {
            const auto zipPath = runDirectory / (fmt == ExportFormat::Png ? L"wic_bundle_6.png.zip" : L"wic_bundle_6.jpg.zip");
            PbrExportAuthorization auth;
            if (!CaptureAuthorization(source, zipPath, auth)) return false;
            ExportOptions opts;
            opts.projectName = "BrickMat";
            opts.format = fmt;
            opts.jpegQuality = 90;
            opts.include = AllMaps();
            opts.includeUniformMetallic = false;
            const bool ok = EncodeAndCommitPbrStage(
                auth,
                [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                    std::vector<EncodedFile> files;
                    return EncodeMapSet(fullResult, opts, files, &encErr) &&
                           BuildZipBundle(files, opts.projectName, bytes, &encErr);
                },
                error);
            std::vector<std::uint8_t> zipBytes;
            std::vector<ZipEntryView> entries;
            if (!Expect(ok, "6-map WIC ZIP commit failed") ||
                !Expect(ReadFileBytes(zipPath, zipBytes), "read 6-map WIC ZIP failed") ||
                !Expect(ParseStoredZip(zipBytes, entries), "parse 6-map WIC ZIP failed") ||
                !Expect(entries.size() == 6u, "6-map WIC ZIP should contain exactly 6 maps")) {
                return false;
            }
            const std::array<std::string, 6> expectedNames{{
                "BrickMat/BrickMat_Diffuse." + ext,
                "BrickMat/BrickMat_Normal." + ext,
                "BrickMat/BrickMat_Height." + ext,
                "BrickMat/BrickMat_Roughness." + ext,
                "BrickMat/BrickMat_AO." + ext,
                "BrickMat/BrickMat_Metallic." + ext
            }};
            for (std::size_t i = 0; i < 6u; ++i) {
                DecodedWicImage dec;
                if (!Expect(entries[i].path == expectedNames[i], "6-map ZIP entry naming mismatch") ||
                    !Expect(DecodeWicBytes(entries[i].data, dec), "6-map ZIP entry failed WIC decode") ||
                    !Expect(IsEqualGUID(dec.container, expectedContainer), "6-map ZIP entry container mismatch") ||
                    !Expect(dec.width == fullResult.diffuse.width && dec.height == fullResult.diffuse.height,
                            "6-map ZIP entry dimensions mismatch")) {
                    return false;
                }
            }
        }

        // 5-map ZIP (uniform metallic disabled -> follows existing convention)
        {
            const auto zipPath = runDirectory / (fmt == ExportFormat::Png ? L"wic_bundle_5.png.zip" : L"wic_bundle_5.jpg.zip");
            PbrExportAuthorization auth;
            if (!CaptureAuthorization(source, zipPath, auth)) return false;
            ExportOptions opts;
            opts.projectName = "BrickMat";
            opts.format = fmt;
            opts.jpegQuality = 90;
            opts.include = AllMaps();
            opts.includeUniformMetallic = false;
            const bool ok = EncodeAndCommitPbrStage(
                auth,
                [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                    std::vector<EncodedFile> files;
                    return EncodeMapSet(noMetalResult, opts, files, &encErr) &&
                           BuildZipBundle(files, opts.projectName, bytes, &encErr);
                },
                error);
            std::vector<std::uint8_t> zipBytes;
            std::vector<ZipEntryView> entries;
            if (!Expect(ok, "5-map WIC ZIP commit failed") ||
                !Expect(ReadFileBytes(zipPath, zipBytes), "read 5-map WIC ZIP failed") ||
                !Expect(ParseStoredZip(zipBytes, entries), "parse 5-map WIC ZIP failed") ||
                !Expect(entries.size() == 5u, "5-map WIC ZIP should omit uniform metallic map")) {
                return false;
            }
            for (const auto& entry : entries) {
                if (!Expect(entry.path.find("Metallic") == std::string::npos,
                            "5-map WIC ZIP unexpectedly included Metallic")) return false;
            }
        }
    }

    // 4. Encoder failure / cancellation must preserve existing target and leave no stage file.
    {
        const auto cleanDir = runDirectory / L"wic-cancel-check";
        if (!CreateDirectoryW(cleanDir.c_str(), nullptr)) return false;
        const auto target = cleanDir / L"wic_cancel_sentinel.png";
        const std::vector<std::uint8_t> sentinel = {0x89u, 'P', 'N', 'G', 0x51u, 0x57u};
        if (!WriteNewFile(target, sentinel)) return false;
        PbrExportAuthorization auth;
        if (!CaptureAuthorization(source, target, auth)) return false;
        const Result emptyResult;
        const bool committed = EncodeAndCommitPbrStage(
            auth,
            [&](std::vector<std::uint8_t>& bytes, std::string& encErr) {
                EncodedFile f;
                if (!EncodeSingle(Map::Diffuse, emptyResult, ExportFormat::Png, 90, f, &encErr)) return false;
                bytes = std::move(f.bytes);
                return true;
            },
            error);
        std::vector<std::uint8_t> actual;
        if (!Expect(!committed, "failed WIC encode unexpectedly committed") ||
            !Expect(ReadFileBytes(target, actual) && actual == sentinel,
                    "failed WIC encode modified existing sentinel")) {
            return false;
        }
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(cleanDir, ec)) {
            const auto name = entry.path().filename().wstring();
            if (!Expect(name.find(L".qiewer-pbr-stage-") == std::wstring::npos,
                        "leftover PBR stage file remained after failed WIC encode")) {
                return false;
            }
        }
    }

    return true;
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
    using fasticc::pbr_output_commit_test::WindowsWicPngAndJpegOutputMatchesDecodedPixels;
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
    ok = WindowsWicPngAndJpegOutputMatchesDecodedPixels(runDirectory, source) && ok;
    return ok ? 0 : 1;
}
