#include "ipc/media_worker_client_win.h"

#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool WriteValidTestPng(const fs::path& path, UINT width, UINT height) {
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &props);
    if (SUCCEEDED(hr)) hr = frame->Initialize(props);
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&fmt);
    if (SUCCEEDED(hr) && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA)) {
        const UINT stride = width * 4u;
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(stride) * height, 0u);
        for (UINT y = 0u; y < height; ++y) {
            for (UINT x = 0u; x < width; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * width + x) * 4u;
                pixels[idx + 0u] = static_cast<std::uint8_t>((x * 7u) & 255u);
                pixels[idx + 1u] = static_cast<std::uint8_t>((y * 11u) & 255u);
                pixels[idx + 2u] = static_cast<std::uint8_t>(((x + y) * 5u) & 255u);
                pixels[idx + 3u] = 255u;
            }
        }
        hr = frame->WritePixels(height, stride, static_cast<UINT>(pixels.size()), pixels.data());
    }
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (props) props->Release();
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (factory) factory->Release();
    return SUCCEEDED(hr);
}

bool WriteInvalidBytes(const fs::path& path, const char* text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file.write(text, static_cast<std::streamsize>(std::strlen(text)));
    return static_cast<bool>(file);
}

struct TempDirGuard final {
    fs::path root;
    TempDirGuard() {
        wchar_t exe[32768]{};
        const DWORD len = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
        fs::path base = len > 0u && len < std::size(exe)
            ? fs::path(exe, exe + len).parent_path()
            : fs::current_path();
        root = base / L"test_media_worker_tmp" /
            (L"run_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()));
        std::error_code ec;
        fs::create_directories(root, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

}  // namespace

int main() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    assert(SUCCEEDED(com) || com == RPC_E_CHANGED_MODE);

    using fasticc::ipc::mediaworker::CallStatus;
    using fasticc::ipc::mediaworker::MediaWorkerClient;

    auto& client = MediaWorkerClient::Shared();
    assert(MediaWorkerClient::WorkerExecutableAvailable());

    TempDirGuard temp;
    assert(fs::is_directory(temp.root));

    // 1. Valid PNG lossless reencode returns valid PR67 identity and launches foreground worker.
    const fs::path srcPng = temp.root / L"valid.png";
    const fs::path outPng = temp.root / L"valid_out.png";
    assert(WriteValidTestPng(srcPng, 64u, 48u));

    HRESULT opHr = E_FAIL;
    fasticc::FileIdentityRecord identity{};
    CallStatus st = client.ReencodePngLossless(srcPng.wstring(), outPng.wstring(), 30000, opHr, &identity);
    assert(st == CallStatus::Success);
    assert(SUCCEEDED(opHr));
    assert(identity.valid);
    assert(identity.hasStableFileId);
    assert(identity.fileIndex != 0u);
    assert(identity.fileSize > 0u);
    assert(fs::is_regular_file(outPng));
    const std::uint32_t fgPid1 = client.ForegroundProcessIdForTest();
    assert(fgPid1 != 0u);

    // 2. Collision refusal on pre-existing output must preserve existing sentinel and return domain error
    // without crashing/retiring the persistent worker.
    assert(WriteInvalidBytes(outPng, "collision-sentinel"));
    HRESULT collisionHr = S_OK;
    fasticc::FileIdentityRecord collisionId{};
    st = client.ReencodePngLossless(srcPng.wstring(), outPng.wstring(), 15000, collisionHr, &collisionId);
    assert(st == CallStatus::OperationFailed);
    assert(FAILED(collisionHr));
    assert(!collisionId.valid);
    assert(client.ForegroundProcessIdForTest() == fgPid1);

    // 3. Corrupt PNG is rejected cleanly without killing worker.
    const fs::path badPng = temp.root / L"corrupt.png";
    const fs::path badOut = temp.root / L"corrupt_out.png";
    assert(WriteInvalidBytes(badPng, "NOT_A_PNG"));
    HRESULT badHr = S_OK;
    st = client.ReencodePngLossless(badPng.wstring(), badOut.wstring(), 15000, badHr, nullptr);
    assert(st == CallStatus::OperationFailed);
    assert(FAILED(badHr));
    assert(!fs::exists(badOut));
    assert(client.ForegroundProcessIdForTest() == fgPid1);

    // 4. Crash recovery: forcibly terminate foreground worker PID; next request respawns a fresh worker.
    HANDLE fgHandle = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, fgPid1);
    assert(fgHandle != nullptr);
    assert(TerminateProcess(fgHandle, 0xC0000005u) != FALSE);
    WaitForSingleObject(fgHandle, 5000u);
    CloseHandle(fgHandle);

    const fs::path recoveredOut = temp.root / L"recovered_out.png";
    HRESULT recHr = E_FAIL;
    fasticc::FileIdentityRecord recId{};
    st = client.ReencodePngLossless(srcPng.wstring(), recoveredOut.wstring(), 30000, recHr, &recId);
    assert(st == CallStatus::Success);
    assert(SUCCEEDED(recHr));
    assert(recId.valid);
    const std::uint32_t fgPid2 = client.ForegroundProcessIdForTest();
    assert(fgPid2 != 0u);

    // 5. Background lane launches a separate process without touching foreground process.
    fasticc::RawWorkerResult bgRaw;
    const fs::path bogusRaw = temp.root / L"missing.cr3";
    st = client.DecodeRawPreview(bogusRaw.wstring(), 5000, false, 1280u, true, bgRaw);
    assert(st == CallStatus::OperationFailed);
    const std::uint32_t bgPid = client.BackgroundProcessIdForTest();
    assert(bgPid != 0u);
    assert(bgPid != fgPid2);

    // 6. Clean Shutdown retires both workers.
    client.Shutdown();
    assert(client.ForegroundProcessIdForTest() == 0u);
    assert(client.BackgroundProcessIdForTest() == 0u);

    if (SUCCEEDED(com)) CoUninitialize();
    std::cout << "PASS: QiewerMediaWorkerTests\n";
    return 0;
}
