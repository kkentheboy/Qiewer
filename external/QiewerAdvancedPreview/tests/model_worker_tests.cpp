#include <Windows.h>
#include <winioctl.h>
#include <array>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "ipc/model_worker_protocol.h"
#include "ipc/shared_surface_win.h"
#define private public
#include "ipc/model_worker_client_win.h"
#undef private

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using fasticc::ipc::ErrorCode;
using fasticc::ipc::MessageHeader;
using fasticc::ipc::model3d::MessageType;
using fasticc::ipc::model3d::ModelWorkerClient;
using fasticc::ipc::model3d::ResizePayload;
using fasticc::ipc::model3d::SurfaceReply;

namespace {

bool OpenAndConsumeSharedSurface(const SurfaceReply& reply, bool checkNeutralGradient = false,
                                 RECT* modelBounds = nullptr,
                                 std::vector<std::uint8_t>* redPixels = nullptr);

bool Check(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

std::string ToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int chars = static_cast<int>(value.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, value.data(), chars, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return "<wide diagnostic conversion failed>";
    std::string result(static_cast<std::size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, value.data(), chars, result.data(), bytes, nullptr, nullptr) != bytes) {
        return "<wide diagnostic conversion failed>";
    }
    return result;
}

void PrintError(const std::wstring& error) {
    std::cerr << "  " << (error.empty() ? "<empty>" : ToUtf8(error)) << '\n';
}

struct TempTree final {
    fs::path projectRoot;
    fs::path root;
    TempTree() {
        wchar_t modulePath[32768]{};
        const DWORD count = GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
        fs::path cursor = count == 0u || count >= std::size(modulePath)
            ? fs::current_path()
            : fs::path(modulePath, modulePath + count).parent_path();
        for (int depth = 0; depth != 8 && !cursor.empty(); ++depth) {
            std::error_code ec;
            if (fs::is_regular_file(cursor / L"CMakeLists.txt", ec) &&
                fs::is_directory(cursor / L"src", ec)) {
                break;
            }
            const fs::path parent = cursor.parent_path();
            if (parent == cursor) break;
            cursor = parent;
        }
        projectRoot = cursor;
        const fs::path base = cursor / L"out" / L"temp" / L"QiewerModelWorkerTests";
        std::error_code ec;
        fs::create_directories(base, ec);
        if (ec) return;
        const std::wstring baseString = base.wstring();
        if (!SetEnvironmentVariableW(L"TEMP", baseString.c_str()) ||
            !SetEnvironmentVariableW(L"TMP", baseString.c_str())) return;
        root = base /
            (L"QiewerModelWorkerTests_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
             std::to_wstring(GetTickCount64()));
        fs::create_directories(root, ec);
    }
    ~TempTree() {
        if (root.empty()) return;
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

struct FakeClientChannel final {
    ModelWorkerClient client;
    fasticc::ipc::UniqueWinHandle peerPipe{};

    bool Start() {
        const std::wstring pipeName = fasticc::ipc::pipe::MakeUniquePipeName(L"fake_model_test");
        fasticc::ipc::UniqueWinHandle serverPipe;
        if (!fasticc::ipc::pipe::CreateServerPipe(pipeName, serverPipe)) return false;

        fasticc::ipc::UniqueWinHandle connectEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!connectEvent) return false;
        OVERLAPPED connectOv{};
        connectOv.hEvent = connectEvent.Get();
        bool pending = false;
        if (!fasticc::ipc::pipe::StartServerConnect(serverPipe.Get(), connectOv, pending)) return false;

        fasticc::ipc::UniqueWinHandle clientEnd;
        if (!fasticc::ipc::pipe::ConnectClientPipe(pipeName, clientEnd, 5000u)) {
            if (pending) fasticc::ipc::pipe::CancelAndDrainOverlapped(serverPipe.Get(), connectOv);
            return false;
        }
        if (pending &&
            fasticc::ipc::pipe::WaitServerConnect(serverPipe.Get(), connectOv, 5000u) !=
                fasticc::ipc::pipe::IoStatus::Ok) {
            return false;
        }

        wchar_t modulePath[32768]{};
        const DWORD count = GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
        if (count == 0u || count >= std::size(modulePath)) return false;
        std::wstring commandLine = L"\"" + std::wstring(modulePath, count) + L"\" --qiewer-fake-worker";
        std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
        mutableCommand.push_back(L'\0');
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        PROCESS_INFORMATION processInfo{};
        const BOOL created = CreateProcessW(
            modulePath, mutableCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, nullptr, &startup.StartupInfo, &processInfo);
        if (!created) return false;
        CloseHandle(processInfo.hThread);
        peerPipe = std::move(clientEnd);
        client.pipe_ = std::move(serverPipe);
        client.process_.Reset(processInfo.hProcess);
        client.processId_ = processInfo.dwProcessId;
        return true;
    }

    bool WriteResponse(const void* data, std::size_t size) {
        if (size > std::numeric_limits<DWORD>::max()) return false;
        return fasticc::ipc::pipe::WriteExactOverlapped(
                   peerPipe.Get(), data, static_cast<DWORD>(size), 5000u) ==
               fasticc::ipc::pipe::IoStatus::Ok;
    }

    void CloseResponse() noexcept { peerPipe.Reset(); }

    void CloseAfterReadingRequest() {
        if (!peerPipe) return;
        HANDLE raw = peerPipe.Release();
        std::thread([raw]() {
            fasticc::ipc::UniqueWinHandle pipe(raw);
            std::byte sink[256]{};
            // Drain at least one request header so the client's write succeeds
            // before observing the truncated response EOF on the duplex pipe.
            (void)fasticc::ipc::pipe::ReadExactOverlapped(
                pipe.Get(), sink, sizeof(MessageHeader), 2000u);
        }).detach();
    }
};

std::vector<std::uint8_t> TextResponse(
    MessageType type,
    fasticc::ipc::model3d::Status status,
    std::uint64_t generation,
    fasticc::ipc::RequestId requestId,
    const std::wstring& message) {
    using fasticc::ipc::model3d::ResultPayload;
    MessageHeader header{};
    header.version = fasticc::ipc::model3d::kModelProtocolVersion;
    header.type = fasticc::ipc::model3d::WireType(type);
    header.requestId = requestId;
    header.generation = fasticc::GenerationTag(generation);
    ResultPayload payload{};
    payload.status = status;
    payload.messageChars = static_cast<std::uint32_t>(message.size());
    header.payloadSize = static_cast<std::uint32_t>(sizeof(payload) + message.size() * sizeof(wchar_t));
    std::vector<std::uint8_t> bytes(sizeof(header) + header.payloadSize);
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), &payload, sizeof(payload));
    if (!message.empty()) {
        std::memcpy(bytes.data() + sizeof(header) + sizeof(payload), message.data(),
                    message.size() * sizeof(wchar_t));
    }
    return bytes;
}

std::vector<std::uint8_t> MalformedSurfaceResponse(
    std::uint64_t generation,
    fasticc::ipc::RequestId requestId) {
    using fasticc::ipc::HandleType;
    using fasticc::ipc::SurfaceTransport;
    using fasticc::ipc::WirePixelFormat;
    using fasticc::ipc::model3d::SurfaceReadyPayload;
    HANDLE staleHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (staleHandle != nullptr && staleHandle != INVALID_HANDLE_VALUE) CloseHandle(staleHandle);

    MessageHeader header{};
    header.version = fasticc::ipc::model3d::kModelProtocolVersion;
    header.type = fasticc::ipc::model3d::WireType(MessageType::SurfaceReady);
    header.requestId = requestId;
    header.generation = fasticc::GenerationTag(generation);
    header.resourceId = 1u;
    header.payloadSize = sizeof(SurfaceReadyPayload);
    SurfaceReadyPayload payload{};
    payload.surface.width = 1u;
    payload.surface.height = 1u;
    payload.surface.rowStrideBytes = 4u;
    payload.surface.byteSize = 4u;
    payload.surface.pixelFormat = WirePixelFormat::Rgba8Unorm;
    payload.surface.transport = SurfaceTransport::DxgiSharedNtHandle;
    payload.surface.handleType = HandleType::DxgiNtHandle;
    payload.lease.resourceId = 1u;
    payload.lease.leaseId = 1u;
    payload.lease.byteSize = 4u;
    payload.lease.handleValue = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(staleHandle));
    payload.lease.handleType = HandleType::DxgiNtHandle;
    std::vector<std::uint8_t> bytes(sizeof(header) + header.payloadSize);
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), &payload, sizeof(payload));
    return bytes;
}

bool TestResponseCorrelationAndReset(const fs::path& recoveryModel, const fs::path& environmentHdr) {
    constexpr std::uint64_t generation = 41u;

    // A complete, correlated domain error is consumed and leaves the worker
    // usable for the next request.
    {
        std::cerr << "PHASE fake domain error\n";
        FakeClientChannel channel;
        if (!Check(channel.Start(), "could not start fake worker for domain error")) return false;
        const std::vector<std::uint8_t> errorResponse = TextResponse(
            MessageType::Error, fasticc::ipc::model3d::Status::LoadFailed,
            generation, 1u, L"domain failure");
        const std::vector<std::uint8_t> successResponse = TextResponse(
            MessageType::Result, fasticc::ipc::model3d::Status::Ok,
            generation, 2u, {});
        std::vector<std::uint8_t> response;
        response.reserve(errorResponse.size() + successResponse.size());
        response.insert(response.end(), errorResponse.begin(), errorResponse.end());
        response.insert(response.end(), successResponse.begin(), successResponse.end());
        if (!Check(channel.WriteResponse(response.data(), response.size()),
                   "could not write complete fake domain error")) return false;
        SurfaceReply surface;
        std::wstring error;
        if (!Check(!channel.client.ActivateStagedModel(generation, surface, error),
                   "domain error unexpectedly succeeded")) return false;
        if (!Check(error == L"domain failure", "domain error text was not preserved")) return false;
        error.clear();
        if (!Check(channel.client.SetEnvironment(environmentHdr.wstring(), generation, true, error),
                   "domain error incorrectly poisoned the next valid response")) {
            PrintError(error);
            return false;
        }
        if (!Check(channel.client.WorkerAlive(), "complete domain error retired the worker")) return false;
        channel.CloseResponse();
        channel.client.ResetForNavigation();
    }

    // A response for another request is a protocol fault.  The unread channel
    // is retired immediately so it cannot desynchronise the next request.
    {
        std::cerr << "PHASE fake correlation fault\n";
        FakeClientChannel channel;
        if (!Check(channel.Start(), "could not start fake worker for correlation fault")) return false;
        const std::vector<std::uint8_t> response = TextResponse(
            MessageType::Error, fasticc::ipc::model3d::Status::LoadFailed,
            generation, 2u, L"wrong request");
        if (!Check(channel.WriteResponse(response.data(), response.size()),
                   "could not write mismatched fake response")) return false;
        SurfaceReply surface;
        std::wstring error;
        if (!Check(!channel.client.ActivateStagedModel(generation, surface, error),
                   "mismatched request unexpectedly succeeded")) return false;
        channel.CloseResponse();
        if (!Check(!channel.client.WorkerAlive(), "mismatched request left worker alive")) return false;
        error.clear();
        SurfaceReply recoveredSurface;
        if (!Check(channel.client.LoadModel(recoveryModel.wstring(), generation + 1u, 320u, 240u, false,
                                            &recoveredSurface, error),
                   "client did not relaunch after protocol reset")) {
            PrintError(error);
            return false;
        }
        std::cerr << "PHASE consume recovered surface\n";
        if (!Check(OpenAndConsumeSharedSurface(recoveredSurface),
                   "recovered surface was not consumed after protocol reset")) return false;
        error.clear();
        if (!Check(channel.client.SetEnvironment(environmentHdr.wstring(), generation + 1u, true, error),
                   "environment recovery failed after protocol reset")) {
            PrintError(error);
            return false;
        }
        channel.client.ResetForNavigation();
    }

    // A malformed result is a protocol fault and must retire the channel. The
    // next request proves the client can launch a fresh worker after reset.
    {
        std::cerr << "PHASE fake malformed result\n";
        FakeClientChannel channel;
        if (!Check(channel.Start(), "could not start fake worker for malformed result")) return false;
        const std::vector<std::uint8_t> response = TextResponse(
            MessageType::Result, static_cast<fasticc::ipc::model3d::Status>(0x7fffffffu),
            generation, 1u, {});
        if (!Check(channel.WriteResponse(response.data(), response.size()),
                   "could not write malformed fake result")) return false;
        std::wstring error;
        if (!Check(!channel.client.SetEnvironment(L"environment.hdr", generation, true, error),
                   "malformed result unexpectedly succeeded")) return false;
        channel.CloseResponse();
        if (!Check(!channel.client.WorkerAlive(), "malformed result left worker alive")) return false;
        error.clear();
        SurfaceReply recoveredSurface;
        if (!Check(channel.client.LoadModel(recoveryModel.wstring(), generation + 1u, 320u, 240u, false,
                                            &recoveredSurface, error),
                   "client did not recover after malformed result")) {
            PrintError(error);
            return false;
        }
        std::cerr << "PHASE consume recovered surface\n";
        if (!Check(OpenAndConsumeSharedSurface(recoveredSurface),
                   "recovered surface was not consumed after malformed result")) return false;
        error.clear();
        if (!Check(channel.client.SetEnvironment(environmentHdr.wstring(), generation + 1u, true, error),
                   "environment recovery failed after malformed result")) {
            PrintError(error);
            return false;
        }
        channel.client.ResetForNavigation();
    }

    // A malformed surface descriptor follows the same retirement path and is
    // followed by a real worker request to prove recovery is functional.
    {
        std::cerr << "PHASE fake malformed surface\n";
        FakeClientChannel channel;
        if (!Check(channel.Start(), "could not start fake worker for malformed surface")) return false;
        const std::vector<std::uint8_t> response = MalformedSurfaceResponse(generation, 1u);
        if (!Check(channel.WriteResponse(response.data(), response.size()),
                   "could not write malformed fake surface")) return false;
        std::cerr << "PHASE malformed written\n";
        SurfaceReply surface;
        std::wstring error;
        if (!Check(!channel.client.ActivateStagedModel(generation, surface, error),
                   "malformed surface unexpectedly succeeded")) return false;
        channel.CloseResponse();
        std::cerr << "PHASE malformed rejected\n";
        if (!Check(!channel.client.WorkerAlive(), "malformed surface left worker alive")) return false;
        error.clear();
        std::cerr << "PHASE malformed relaunch\n";
        SurfaceReply recoveredSurface;
        if (!Check(channel.client.LoadModel(recoveryModel.wstring(), generation + 1u, 320u, 240u, false,
                                            &recoveredSurface, error),
                   "client did not recover after malformed surface")) {
            PrintError(error);
            return false;
        }
        std::cerr << "PHASE consume recovered surface\n";
        if (!Check(OpenAndConsumeSharedSurface(recoveredSurface),
                   "recovered surface was not consumed after malformed surface")) return false;
        error.clear();
        if (!Check(channel.client.SetEnvironment(environmentHdr.wstring(), generation + 1u, true, error),
                   "environment recovery failed after malformed surface")) {
            PrintError(error);
            return false;
        }
        channel.client.ResetForNavigation();
    }

    // The result reader has the same transport boundary: an incomplete
    // response is not a domain error and forces a clean reset.
    {
        std::cerr << "PHASE fake truncated result\n";
        FakeClientChannel channel;
        if (!Check(channel.Start(), "could not start fake worker for truncated result")) return false;
        MessageHeader partial{};
        partial.version = fasticc::ipc::model3d::kModelProtocolVersion;
        partial.type = fasticc::ipc::model3d::WireType(MessageType::Result);
        partial.requestId = 1u;
        partial.generation = fasticc::GenerationTag(generation);
        if (!Check(channel.WriteResponse(&partial, sizeof(partial) / 2u),
                   "could not write truncated fake result")) return false;
        channel.CloseAfterReadingRequest();
        std::wstring error;
        if (!Check(!channel.client.SetEnvironment(L"environment.hdr", generation, true, error),
                   "truncated result unexpectedly succeeded")) return false;
        if (!Check(!channel.client.WorkerAlive(), "truncated result left worker alive")) return false;
        error.clear();
        SurfaceReply recoveredSurface;
        if (!Check(channel.client.LoadModel(recoveryModel.wstring(), generation + 1u, 320u, 240u, false,
                                            &recoveredSurface, error),
                   "client did not recover after truncated result")) {
            PrintError(error);
            return false;
        }
        std::cerr << "PHASE consume recovered surface\n";
        if (!Check(OpenAndConsumeSharedSurface(recoveredSurface),
                   "recovered surface was not consumed after truncated result")) return false;
        error.clear();
        if (!Check(channel.client.SetEnvironment(environmentHdr.wstring(), generation + 1u, true, error),
                   "environment recovery failed after truncated result")) {
            PrintError(error);
            return false;
        }
        channel.client.ResetForNavigation();
    }
    return true;
}

bool WriteText(const fs::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(file);
}

bool WriteBytes(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!bytes.empty()) {
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(file);
}

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
}

std::vector<std::uint8_t> TriangleBin() {
    const std::array<float, 9> positions{
        0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f};
    const std::array<std::uint16_t, 3> indices{0u, 1u, 2u};
    std::vector<std::uint8_t> bytes(sizeof(positions) + sizeof(indices));
    std::memcpy(bytes.data(), positions.data(), sizeof(positions));
    std::memcpy(bytes.data() + sizeof(positions), indices.data(), sizeof(indices));
    return bytes;
}

std::string TriangleGltfJson(const char* uri) {
    return std::string(
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"uri\":\"") + uri +
        "\",\"byteLength\":42}],"
        "\"bufferViews\":["
        "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
        "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
        "\"min\":[0,0,0],\"max\":[1,1,0]},"
        "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
        "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
}

std::vector<std::uint8_t> TriangleGlb() {
    std::string json =
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":42}],"
        "\"bufferViews\":["
        "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36,\"target\":34962},"
        "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6,\"target\":34963}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
        "\"min\":[0,0,0],\"max\":[1,1,0]},"
        "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"indices\":1}]}],"
        "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
    while ((json.size() & 3u) != 0u) json.push_back(' ');
    std::vector<std::uint8_t> bin = TriangleBin();
    while ((bin.size() & 3u) != 0u) bin.push_back(0u);

    std::vector<std::uint8_t> glb;
    glb.reserve(12u + 8u + json.size() + 8u + bin.size());
    AppendU32(glb, 0x46546c67u);
    AppendU32(glb, 2u);
    AppendU32(glb, static_cast<std::uint32_t>(12u + 8u + json.size() + 8u + bin.size()));
    AppendU32(glb, static_cast<std::uint32_t>(json.size()));
    AppendU32(glb, 0x4e4f534au);
    glb.insert(glb.end(), json.begin(), json.end());
    AppendU32(glb, static_cast<std::uint32_t>(bin.size()));
    AppendU32(glb, 0x004e4942u);
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

bool CreateSparseOversizedFile(const fs::path& path) {
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_WRITE, 0u, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD ignored = 0u;
    (void)DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0u, nullptr, 0u, &ignored, nullptr);
    LARGE_INTEGER size{};
    size.QuadPart = 513ll * 1024ll * 1024ll;
    const bool ok = SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && SetEndOfFile(file);
    CloseHandle(file);
    return ok;
}

bool WaitForProcessExit(HANDLE process, DWORD timeoutMs = 5000u) {
    return process && WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0;
}

bool OpenAndConsumeSharedSurface(const SurfaceReply& reply, bool checkNeutralGradient,
                                 RECT* modelBounds, std::vector<std::uint8_t>* redPixels) {
    D3D_FEATURE_LEVEL featureLevel{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0u, D3D11_SDK_VERSION, &device, &featureLevel, &context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0u, D3D11_SDK_VERSION, &device, &featureLevel, &context);
    }
    if (FAILED(hr) || !device) return false;

    ComPtr<ID3D11Device1> device1;
    if (FAILED(device.As(&device1)) || !device1) return false;
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device1->OpenSharedResource1(
            reply.transferredHandle.Get(), __uuidof(ID3D11Texture2D),
            reinterpret_cast<void**>(texture.GetAddressOf()))) || !texture) {
        return false;
    }
    ComPtr<IDXGIKeyedMutex> keyed;
    if (FAILED(texture.As(&keyed)) || !keyed) return false;
    if (keyed->AcquireSync(1u, 3000u) != S_OK) return false;
    bool pixelsOk = true;
    if (checkNeutralGradient || modelBounds || redPixels) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        pixelsOk = desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS && desc.Width >= 320u && desc.Height >= 240u;
        if (pixelsOk) {
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0u;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0u;
            ComPtr<ID3D11Texture2D> staging;
            pixelsOk = SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging));
            if (pixelsOk) {
                context->CopyResource(staging.Get(), texture.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                pixelsOk = SUCCEEDED(context->Map(staging.Get(), 0u, D3D11_MAP_READ, 0u, &mapped));
                if (pixelsOk) {
                    // The triangle fixture is centered, leaving the left edge as
                    // background. Count rows containing both neighboring 8-bit
                    // levels; the old undithered gradient has none.
                    unsigned variedRows = 0u;
                    unsigned top = 0u, bottom = 0u;
                    for (unsigned y = 30u; y < 210u; ++y) {
                        const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch;
                        unsigned low = 255u, high = 0u, sum = 0u;
                        for (unsigned x = 0u; x < 48u; ++x) {
                            const unsigned value = row[x * 4u];
                            low = std::min(low, value);
                            high = std::max(high, value);
                            sum += value;
                        }
                        if (high == low + 1u) ++variedRows;
                        if (y == 30u) top = sum;
                        if (y == 209u) bottom = sum;
                    }
                    if (checkNeutralGradient) {
                        pixelsOk = variedRows >= 100u && top > bottom + 48u * 8u;
                        if (!pixelsOk) {
                            std::cerr << "Neutral gradient: varied rows=" << variedRows
                                      << ", top sum=" << top << ", bottom sum=" << bottom << '\n';
                        }
                    }
                    if (modelBounds) {
                        RECT bounds{static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height), 0, 0};
                        for (unsigned y = 0; y < desc.Height; ++y) {
                            const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch;
                            for (unsigned x = 0; x < desc.Width; ++x) {
                                // The neutral background peaks below this
                                // threshold and the fixture is light gray.
                                if (row[x * 4u] <= 64u) continue;
                                bounds.left = std::min(bounds.left, static_cast<LONG>(x));
                                bounds.right = std::max(bounds.right, static_cast<LONG>(x + 1u));
                                bounds.top = std::min(bounds.top, static_cast<LONG>(y));
                                bounds.bottom = std::max(bounds.bottom, static_cast<LONG>(y + 1u));
                            }
                        }
                        pixelsOk = pixelsOk && bounds.left < bounds.right && bounds.top < bounds.bottom;
                        if (bounds.left >= bounds.right || bounds.top >= bounds.bottom) {
                            std::cerr << "No visible model pixels in the shared frame\n";
                        }
                        *modelBounds = bounds;
                    }
                    if (redPixels) {
                        redPixels->clear();
                        for (unsigned y = 0; y < desc.Height; ++y) {
                            const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch;
                            for (unsigned x = 0; x < desc.Width; ++x) redPixels->push_back(row[x * 4u]);
                        }
                    }
                    context->Unmap(staging.Get(), 0u);
                }
            }
        }
    }
    const bool released = SUCCEEDED(keyed->ReleaseSync(0u));
    return pixelsOk && released;
}

bool WriteEnvironmentHdr(const fs::path& path) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    constexpr int width = 16;
    constexpr int height = 8;
    file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n";
    for (int y = 0; y < height; ++y) {
        const char header[] = {2, 2, 0, width};
        file.write(header, sizeof(header));
        for (int channel = 0; channel < 4; ++channel) {
            file.put(static_cast<char>(width));
            for (int x = 0; x < width; ++x) {
                file.put(static_cast<char>(channel == 3 ? 128 : 32 + x + y));
            }
        }
    }
    return static_cast<bool>(file);
}

bool BuildFixtures(TempTree& temp, std::vector<fs::path>& models, fs::path& texturedObj, fs::path& badObj,
                   fs::path& hugeGltf, fs::path& environmentHdr) {
    if (temp.root.empty()) return false;

    const fs::path obj = temp.root / L"triangle.obj";
    const std::string objText =
        "o Triangle\n"
        "v 0 0 0\n"
        "v 1 0 0\n"
        "v 0 1 0\n"
        "vt 0 0\nvt 1 0\nvt 0 1\n"
        "vn 0 0 1\n"
        "f 1/1/1 2/2/1 3/3/1\n";
    if (!WriteText(obj, objText)) return false;

    const fs::path fbx = temp.root / L"triangle.fbx";
    const std::string fbxText =
        "; FBX 7.4.0 project file\n"
        "FBXHeaderExtension:  {\n"
        "  FBXHeaderVersion: 1003\n"
        "  FBXVersion: 7400\n"
        "}\n"
        "Objects:  {\n"
        "  Geometry: 1, \"Geometry::Triangle\", \"Mesh\" {\n"
        "    Vertices: *9 { a: 0,0,0,1,0,0,0,1,0 }\n"
        "    PolygonVertexIndex: *3 { a: 0,1,-3 }\n"
        "  }\n"
        "  Model: 2, \"Model::Triangle\", \"Mesh\" { Version: 232 }\n"
        "}\n"
        "Connections:  { C: \"OO\",1,2 }\n";
    if (!WriteText(fbx, fbxText)) return false;

    const fs::path bin = temp.root / L"triangle.bin";
    if (!WriteBytes(bin, TriangleBin())) return false;
    const fs::path gltf = temp.root / L"triangle.gltf";
    if (!WriteText(gltf, TriangleGltfJson("triangle.bin"))) return false;

    const fs::path glb = temp.root / L"triangle.glb";
    if (!WriteBytes(glb, TriangleGlb())) return false;

    const fs::path mtl = temp.root / L"missing_texture.mtl";
    if (!WriteText(mtl, "newmtl Mat\nKd 1 1 1\nmap_Kd definitely_missing_texture.png\n")) return false;
    texturedObj = temp.root / L"missing_texture.obj";
    const std::string texturedText =
        "mtllib missing_texture.mtl\nusemtl Mat\n"
        "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
        "vt 0 0\nvt 1 0\nvt 0 1\n"
        "vn 0 0 1\nf 1/1/1 2/2/1 3/3/1\n";
    if (!WriteText(texturedObj, texturedText)) return false;

    badObj = temp.root / L"malformed.obj";
    if (!WriteText(badObj, "this is not a model\nface nope\n")) return false;

    hugeGltf = temp.root / L"oversized.gltf";
    if (!CreateSparseOversizedFile(hugeGltf)) return false;

    const fs::path corpusEnvironment =
        temp.projectRoot / L"tools" / L"test_assets" / L"pbr_fixture" / L"Fixture_Environment.hdr";
    if (!fs::is_regular_file(corpusEnvironment)) {
        environmentHdr = temp.root / L"environment.hdr";
        if (!WriteEnvironmentHdr(environmentHdr)) return false;
    } else {
        environmentHdr = corpusEnvironment;
    }

    models = {obj, fbx, gltf, glb};
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && argv[1] != nullptr && std::wstring(argv[1]) == L"--qiewer-fake-worker") {
        Sleep(INFINITE);
        return 0;
    }

    TempTree temp;
    std::vector<fs::path> models;
    fs::path texturedObj;
    fs::path badObj;
    fs::path hugeGltf;
    fs::path environmentHdr;
    if (!Check(BuildFixtures(temp, models, texturedObj, badObj, hugeGltf, environmentHdr),
               "failed to build model fixtures")) return 1;

    // Protocol fault injection stays at the contract boundary: malformed version,
    // oversized control payload, and unknown type must all be rejected before allocation.
    MessageHeader malformed{};
    malformed.type = fasticc::ipc::model3d::WireType(MessageType::LoadModel);
    malformed.generation = fasticc::GenerationTag(1u);
    malformed.version.major = fasticc::ipc::kProtocolMajor + 1u;
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::UnsupportedVersion,
               "protocol mismatch was not rejected")) return 1;
    malformed = {};
    malformed.version = fasticc::ipc::model3d::kModelProtocolVersion;
    malformed.type = fasticc::ipc::model3d::WireType(MessageType::LoadModel);
    malformed.generation = fasticc::GenerationTag(1u);
    malformed.payloadSize = fasticc::ipc::kMaxControlPayloadBytes + 1u;
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::OversizedControlPayload,
               "oversized protocol payload was not rejected")) return 1;
    malformed = {};
    malformed.version = fasticc::ipc::model3d::kModelProtocolVersion;
    malformed.type = static_cast<fasticc::ipc::MessageType>(0x7fffu);
    malformed.generation = fasticc::GenerationTag(1u);
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::InvalidMessageType,
               "unknown protocol message was not rejected")) return 1;
    ResizePayload invalidResize{};
    if (!Check(fasticc::ipc::model3d::ValidateResizePayload(
                   invalidResize, static_cast<std::uint32_t>(sizeof(invalidResize))) == ErrorCode::InvalidSurfaceSize,
               "zero resize dimensions were not rejected")) return 1;
    invalidResize.width = fasticc::ipc::model3d::kMaxSurfaceEdge + 1u;
    invalidResize.height = 64u;
    if (!Check(fasticc::ipc::model3d::ValidateResizePayload(
                   invalidResize, static_cast<std::uint32_t>(sizeof(invalidResize))) == ErrorCode::InvalidSurfaceSize,
               "oversized resize dimensions were not rejected")) return 1;

    std::cerr << "PHASE response correlation/reset\n";
    if (!Check(TestResponseCorrelationAndReset(models.front(), environmentHdr),
               "response correlation/reset checks failed")) return 1;

    ModelWorkerClient client;
    std::wstring error;
    std::uint64_t generation = 10u;

    // OBJ / FBX / glTF / GLB all traverse the actual worker PreviewCore loader.
    for (const auto& model : models) {
        std::cerr << "PHASE real model " << ToUtf8(model.filename().wstring()) << "\n";
        error.clear();
        if (!Check(client.LoadModel(model.wstring(), generation++, 320u, 240u, true, nullptr, error),
                   "worker failed a supported model format")) {
            std::wcerr << L"  " << model.wstring() << L": " << error << L'\n';
            return 1;
        }
    }

    // Missing external texture is an intentional model fallback, not a process failure.
    error.clear();
    if (!Check(client.LoadModel(texturedObj.wstring(), generation++, 320u, 240u, true, nullptr, error),
               "missing model texture did not use fallback")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }

    // Malformed and oversized inputs must fail while keeping the same worker alive.
    const DWORD healthyPid = client.WorkerProcessId();
    error.clear();
    if (!Check(!client.LoadModel(badObj.wstring(), generation++, 320u, 240u, true, nullptr, error),
               "malformed model unexpectedly succeeded")) return 1;
    if (!Check(client.WorkerAlive() && client.WorkerProcessId() == healthyPid,
               "malformed model killed the worker")) return 1;
    error.clear();
    if (!Check(!client.LoadModel(hugeGltf.wstring(), generation++, 320u, 240u, true, nullptr, error),
               "oversized model unexpectedly succeeded")) return 1;
    if (!Check(client.WorkerAlive() && client.WorkerProcessId() == healthyPid,
               "oversized model killed the worker")) return 1;

    // Real shared-output proof: receive the worker's DXGI NT handle and open it
    // on a second D3D11 device in this host process, then consume keyed frame #1.
    std::cerr << "PHASE shared surface\n";
    SurfaceReply frame;
    const std::uint64_t loadedGeneration = generation++;
    error.clear();
    if (!Check(client.LoadModel(models.front().wstring(), loadedGeneration, 320u, 240u, false, &frame, error),
               "worker failed to publish shared model frame")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }
    if (!Check(fasticc::ipc::ValidateSurfaceDescriptor(frame.surface) == ErrorCode::None &&
               fasticc::ipc::ValidateLease(frame.lease) == ErrorCode::None && frame.transferredHandle,
               "worker returned invalid shared-surface lease")) return 1;
    if (!Check(frame.triangleCount == 1u && frame.quadCount == 0u && frame.ngonCount == 0u &&
               frame.sourceBytes == fs::file_size(models.front()),
               "worker returned incorrect model metadata")) return 1;
    std::cerr << "PHASE consume shared surface\n";
    RECT initialModel{};
    if (!Check(OpenAndConsumeSharedSurface(frame, true, &initialModel),
               "worker neutral gradient was not dithered on its shared output")) return 1;
    using fasticc::ipc::model3d::ControlCommand;
    RECT panned{}, compensated{}, dollied{}, reset{};
    if (!Check(client.TryControl(ControlCommand::Pan, loadedGeneration, 20.0f, 10.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &panned) &&
               panned.left >= initialModel.left + 19 && panned.top >= initialModel.top + 9,
               "middle-pan command did not translate the rendered model down and right")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame) &&
               client.TryControl(ControlCommand::AdjustFocalLength, loadedGeneration, 240.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &compensated),
               "focal adjustment did not publish a frame")) return 1;
    // The fixture is tilted relative to the camera. A compensated lens
    // changes its perspective but retains near-original framing.
    const LONG initialWidth = initialModel.right - initialModel.left;
    const LONG initialHeight = initialModel.bottom - initialModel.top;
    if (!Check(!EqualRect(&initialModel, &compensated) &&
               std::abs((compensated.right - compensated.left) - initialWidth) <= initialWidth / 12 &&
               std::abs((compensated.bottom - compensated.top) - initialHeight) <= initialHeight / 12,
               "focal adjustment should change perspective while retaining framing")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame) &&
               client.TryControl(ControlCommand::Zoom, loadedGeneration, 240.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &dollied) &&
               dollied.right - dollied.left > initialWidth + initialWidth / 8,
               "plain wheel should still change the framing by dollying")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, &reset) &&
               EqualRect(&reset, &initialModel),
               "model reset did not restore the original lens and framing")) return 1;
    RECT rolledSmall{}, rolledMore{}, pannedBeforeRoll{}, pannedRolled{}, afterResetRoll{}, rolledReset{};
    if (!Check(client.TryControl(ControlCommand::Roll, loadedGeneration, 25.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &rolledSmall) &&
               client.TryControl(ControlCommand::Roll, loadedGeneration, 90.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &rolledMore),
               "camera roll command did not publish incremental frames")) return 1;
    if (!Check(!EqualRect(&initialModel, &rolledSmall) && !EqualRect(&rolledSmall, &rolledMore),
               "camera roll should rotate the viewport incrementally rather than snapping")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame) &&
               client.TryControl(ControlCommand::Pan, loadedGeneration, 35.0f, 20.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &pannedBeforeRoll) &&
               client.TryControl(ControlCommand::Roll, loadedGeneration, 196.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &pannedRolled),
               "panned camera roll did not publish a frame")) return 1;
    const LONG pannedCenterX = (pannedBeforeRoll.left + pannedBeforeRoll.right) / 2;
    const LONG pannedCenterY = (pannedBeforeRoll.top + pannedBeforeRoll.bottom) / 2;
    const LONG rolledCenterX = (pannedRolled.left + pannedRolled.right) / 2;
    const LONG rolledCenterY = (pannedRolled.top + pannedRolled.bottom) / 2;
    if (!Check(!EqualRect(&pannedBeforeRoll, &pannedRolled) &&
               std::abs(rolledCenterX - pannedCenterX) <= 12 &&
               std::abs(rolledCenterY - pannedCenterY) <= 12,
               "camera roll should pivot around the model geometric center instead of viewport center")) return 1;
    if (!Check(client.TryControl(ControlCommand::ResetRoll, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, &afterResetRoll) &&
               EqualRect(&afterResetRoll, &pannedBeforeRoll),
               "ResetRoll should clear only rotation angle while preserving pan")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, &rolledReset) &&
               EqualRect(&rolledReset, &initialModel),
               "model reset did not restore original framing after pan and roll")) return 1;

    // Resize is a host-generation-tagged worker request. A successful resize
    // returns a distinct descriptor/lease while the old frame remains valid
    // until the host adopts the new reply; stale generations are rejected
    // without poisoning the worker channel.
    SurfaceReply resizedFrame;
    error.clear();
    if (!Check(client.ResizeModel(loadedGeneration, 640u, 360u, resizedFrame, error),
               "worker failed to rebuild shared surface for resize")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }
    if (!Check(resizedFrame.surface.width == 640u && resizedFrame.surface.height == 360u &&
               resizedFrame.lease.resourceId != frame.lease.resourceId &&
               OpenAndConsumeSharedSurface(resizedFrame),
               "resized shared surface did not return a fresh consumable lease")) return 1;
    SurfaceReply staleResize;
    error.clear();
    if (!Check(!client.ResizeModel(loadedGeneration - 1u, 800u, 450u, staleResize, error) &&
               client.WorkerAlive(),
               "stale resize unexpectedly changed or reset the worker")) return 1;

    const fs::path mixedObj = temp.root / L"mixed-faces.obj";
    if (!Check(WriteText(mixedObj,
               "o Mixed\n"
               "v -1 -1 0\nv 0 -1 0\nv 0 1 0\nv -1 1 0\n"
               "v 1 -1 0\nv 1.5 0 0\nv 1 1 0\nv -1.5 0 0\n"
               "vn 0.8 0 0.6\nvn 0 0.6 0.8\n"
               "f 1//1 2//1 3//2 4//2\nf 2//1 5//1 6//1 7//2 3//2\nf 1//1 4//2 8//1\n"),
               "could not write mixed polygon fixture")) return 1;
    const std::uint64_t mixedGeneration = generation++;
    SurfaceReply mixedFrame;
    error.clear();
    if (!Check(client.LoadModel(mixedObj.wstring(), mixedGeneration, 320u, 240u, true, nullptr, error) &&
               client.ActivateStagedModel(mixedGeneration, mixedFrame, error) &&
               mixedFrame.triangleCount == 1u && mixedFrame.quadCount == 1u && mixedFrame.ngonCount == 1u,
               "mixed OBJ must report one source face of each kind after staged activation")) {
        PrintError(error);
        return 1;
    }
    std::vector<std::uint8_t> smooth, flat, restored;
    if (!Check(OpenAndConsumeSharedSurface(mixedFrame, false, nullptr, &smooth) &&
               client.TryControl(ControlCommand::ToggleSmoothShading, mixedGeneration) &&
               OpenAndConsumeSharedSurface(mixedFrame, false, nullptr, &flat) &&
               client.TryControl(ControlCommand::ToggleSmoothShading, mixedGeneration) &&
               OpenAndConsumeSharedSurface(mixedFrame, false, nullptr, &restored) &&
               smooth != flat && smooth == restored,
               "shading control must change the rendered surface and restore it on the second toggle")) return 1;

    const fs::path fbxSample = temp.projectRoot / L"tools" / L"test_assets" / L"model_stream_fixture.fbx";
    SurfaceReply fbxFrame;
    error.clear();
    if (!Check(client.LoadModel(fbxSample.wstring(), generation++, 320u, 240u, false, &fbxFrame, error) &&
               fbxFrame.triangleCount == 1u && fbxFrame.quadCount == 0u && fbxFrame.ngonCount == 0u &&
               OpenAndConsumeSharedSurface(fbxFrame),
               "checked-in FBX sample must retain its source triangle count")) {
        PrintError(error);
        return 1;
    }

    // Protocol 1.5: Model3D optimization, untextured UV/bake fast-path skip,
    // original/optimized variant toggle, and out-of-process export.
    {
        std::string gridObj = "o Grid\n";
        const int gx = 10, gy = 10;
        for (int y = 0; y <= gy; ++y) {
            for (int x = 0; x <= gx; ++x) {
                const float fx = (static_cast<float>(x) / gx - 0.5f) * 2.0f;
                const float fy = (static_cast<float>(y) / gy - 0.5f) * 2.0f;
                const float fz = 0.25f * std::sin(fx * 3.14159f) * std::cos(fy * 3.14159f);
                gridObj += "v " + std::to_string(fx) + " " + std::to_string(fy) + " " + std::to_string(fz) + "\n";
            }
        }
        for (int y = 0; y < gy; ++y) {
            for (int x = 0; x < gx; ++x) {
                const int a = y * (gx + 1) + x + 1;
                const int b = a + 1;
                const int c = a + (gx + 1) + 1;
                const int d = a + (gx + 1);
                gridObj += "f " + std::to_string(a) + " " + std::to_string(b) + " " + std::to_string(c) + "\n";
                gridObj += "f " + std::to_string(a) + " " + std::to_string(c) + " " + std::to_string(d) + "\n";
            }
        }
        const fs::path optGridObj = temp.root / L"optimize-grid.obj";
        if (!Check(WriteText(optGridObj, gridObj), "could not write optimize grid OBJ fixture")) return 1;

        const std::uint64_t optGeneration = generation++;
        SurfaceReply origFrame;
        error.clear();
        if (!Check(client.LoadModel(optGridObj.wstring(), optGeneration, 320u, 240u, false, &origFrame, error) &&
                   origFrame.triangleCount == 200u && origFrame.hasAnyTexture == 0u &&
                   origFrame.hasOptimizedVariant == 0u && OpenAndConsumeSharedSurface(origFrame),
                   "untextured grid must load with 200 tris and hasAnyTexture=0")) {
            PrintError(error);
            return 1;
        }

        fasticc::ipc::model3d::OptimizeModelPayload optPayload{};
        optPayload.cleanupFlags = 0x3Fu; // enableCleanup + weld + cleanDegenerate + unifyNormals + fillHoles + removeIslands
        optPayload.retopoFlags = 0x0Du;  // enableRetopo + preserveSharp + preserveBorders
        optPayload.faceType = 1u; // QuadDominant
        optPayload.targetTriangles = 60u;
        optPayload.symmetryAxis = 1u; // X axis
        optPayload.uvStrategy = 0u;
        optPayload.bakeFlags = 0x4Fu;
        optPayload.targetTextureSize = 1024u;
        optPayload.edgePaddingPx = 8u;
        optPayload.sharpAngleDeg = 45.0f;

        SurfaceReply optFrame;
        error.clear();
        if (!Check(client.OptimizeModel(optGeneration, optPayload, optFrame, error) &&
                   optFrame.hasOptimizedVariant == 1u && optFrame.activeVariant == 1u &&
                   optFrame.skippedUvAndBake == 1u && optFrame.bakedTextureEdge == 0u &&
                   optFrame.originalTriangleCount == 200u &&
                   (optFrame.triangleCount + optFrame.quadCount * 2u) < 200u &&
                   OpenAndConsumeSharedSurface(optFrame),
                   "untextured OptimizeModel must skip UV/bake, reduce faces, and return a fresh surface")) {
            PrintError(error);
            return 1;
        }

        // Toggle back to Original and then back to Optimized without reloading
        SurfaceReply origVariant;
        error.clear();
        if (!Check(client.SwitchModelVariant(optGeneration, false, origVariant, error) &&
                   origVariant.hasOptimizedVariant == 1u && origVariant.activeVariant == 0u &&
                   origVariant.triangleCount == 200u && OpenAndConsumeSharedSurface(origVariant),
                   "SwitchModelVariant(false) must restore original mesh metadata and surface")) {
            PrintError(error);
            return 1;
        }
        SurfaceReply optVariant;
        error.clear();
        if (!Check(client.SwitchModelVariant(optGeneration, true, optVariant, error) &&
                   optVariant.hasOptimizedVariant == 1u && optVariant.activeVariant == 1u &&
                   OpenAndConsumeSharedSurface(optVariant),
                   "SwitchModelVariant(true) must restore optimized mesh")) {
            PrintError(error);
            return 1;
        }

        // Export optimized model to OBJ (format=3) and GLB (format=1) via IPC and reload the GLB
        const fs::path exportedObj = temp.root / L"exported-opt.obj";
        const fs::path exportedGlb = temp.root / L"exported-opt.glb";
        error.clear();
        if (!Check(client.ExportOptimizedModel(optGeneration, exportedObj.wstring(), 3u, error) &&
                   fs::is_regular_file(exportedObj) && fs::file_size(exportedObj) > 100u,
                   "ExportOptimizedModel OBJ failed")) {
            PrintError(error);
            return 1;
        }
        error.clear();
        if (!Check(client.ExportOptimizedModel(optGeneration, exportedGlb.wstring(), 1u, error) &&
                   fs::is_regular_file(exportedGlb) && fs::file_size(exportedGlb) > 100u,
                   "ExportOptimizedModel GLB failed")) {
            PrintError(error);
            return 1;
        }

        // Stale generation must be rejected without resetting the worker
        SurfaceReply staleOpt;
        error.clear();
        if (!Check(!client.SwitchModelVariant(optGeneration - 1u, false, staleOpt, error) &&
                   client.WorkerAlive(),
                   "stale SwitchModelVariant must fail without killing worker")) {
            return 1;
        }

        // Reload the exported GLB to verify round-trip integrity
        SurfaceReply reloadedGlb;
        error.clear();
        if (!Check(client.LoadModel(exportedGlb.wstring(), generation++, 320u, 240u, false, &reloadedGlb, error) &&
                   reloadedGlb.triangleCount > 0u && reloadedGlb.hasOptimizedVariant == 0u &&
                   OpenAndConsumeSharedSurface(reloadedGlb),
                   "exported GLB did not reload cleanly and clear optimized variant state")) {
            PrintError(error);
            return 1;
        }
    }

    // Generation authority remains host-owned: a staged scene cannot be activated
    // with a different generation, and the mismatch does not destroy the worker.
    const std::uint64_t stagedGeneration = generation++;
    error.clear();
    if (!Check(client.LoadModel(models.front().wstring(), stagedGeneration, 320u, 240u, true, nullptr, error),
               "failed to stage model for generation test")) return 1;
    SurfaceReply stale;
    error.clear();
    if (!Check(!client.ActivateStagedModel(stagedGeneration + 1u, stale, error),
               "stale staged generation unexpectedly committed")) return 1;
    if (!Check(client.WorkerAlive(), "stale generation killed worker")) return 1;

    // Explicit worker crash must be contained. The next request automatically
    // launches a new worker and executes the same model path successfully.
    const DWORD crashedPid = client.WorkerProcessId();
    HANDLE crashed = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, crashedPid);
    if (!Check(crashed != nullptr, "could not open worker for crash injection")) return 1;
    if (!Check(TerminateProcess(crashed, 0xD12u) != FALSE && WaitForProcessExit(crashed),
               "worker crash injection did not terminate")) {
        CloseHandle(crashed);
        return 1;
    }
    CloseHandle(crashed);
    error.clear();
    if (!Check(client.LoadModel(models[2].wstring(), generation++, 320u, 240u, true, nullptr, error),
               "worker did not restart after crash")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }
    if (!Check(client.WorkerProcessId() != 0u && client.WorkerProcessId() != crashedPid,
               "worker restart reused stale process identity")) return 1;

    // Rapid switching replaces one staged scene repeatedly; there is no queue in
    // the worker transport and every request must complete in-order.
    for (std::uint64_t i = 0u; i < 32u; ++i) {
        error.clear();
        const auto& path = models[static_cast<std::size_t>(i % models.size())];
        if (!Check(client.LoadModel(path.wstring(), generation++, 256u, 192u, true, nullptr, error),
                   "rapid model switching failed")) {
            std::wcerr << L"  " << error << L'\n';
            return 1;
        }
    }

    // Navigation cancellation is a hard process boundary. Keeping an observer
    // handle proves ResetForNavigation actually tears the old worker down.
    const DWORD cancelledPid = client.WorkerProcessId();
    HANDLE cancelled = OpenProcess(SYNCHRONIZE, FALSE, cancelledPid);
    if (!Check(cancelled != nullptr, "could not observe worker before navigation cancel")) return 1;
    client.ResetForNavigation();
    if (!Check(WaitForProcessExit(cancelled), "navigation cancel left old worker alive")) {
        CloseHandle(cancelled);
        return 1;
    }
    CloseHandle(cancelled);

    // A post-cancel request starts clean and cannot resurrect the staged scene.
    SurfaceReply cancelledStage;
    error.clear();
    if (!Check(!client.ActivateStagedModel(stagedGeneration, cancelledStage, error),
               "cancelled staged scene resurrected in a fresh worker")) return 1;
    error.clear();
    if (!Check(client.LoadModel(models[3].wstring(), generation++, 320u, 240u, true, nullptr, error),
               "fresh worker failed after navigation cancel")) return 1;

    const DWORD shutdownPid = client.WorkerProcessId();
    HANDLE shutdownObserver = OpenProcess(SYNCHRONIZE, FALSE, shutdownPid);
    if (!Check(shutdownObserver != nullptr, "could not observe worker before shutdown")) return 1;
    client.Shutdown();
    if (!Check(WaitForProcessExit(shutdownObserver), "client shutdown left worker alive")) {
        CloseHandle(shutdownObserver);
        return 1;
    }
    CloseHandle(shutdownObserver);

    // 2D isolated worker mode (--browse2d-only): decodes HDR/EXR out-of-process,
    // rejects 3D requests cleanly, bounds fast-browse resolution, recovers from crashes,
    // and honors QIEWER_MODEL_2D_WORKER=0 opt-out.
    {
        ModelWorkerClient browse2dClient(true);
        fasticc::ipc::model3d::Browse2DReply fullHdr;
        error.clear();
        const auto fullOutcome = browse2dClient.DecodeBrowse2D(
            environmentHdr.wstring(), 1u, fullHdr, error);
        if (!Check(fullOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Completed &&
                   fullHdr.kind == fasticc::ipc::model3d::Browse2DPayloadKind::HdrHalfRgba &&
                   fullHdr.width > 0u && fullHdr.height > 0u && !fullHdr.hdrRgba16.empty(),
                   "browse2d worker failed full HDR decode")) {
            PrintError(error);
            return 1;
        }
        const DWORD browse2dPid1 = browse2dClient.WorkerProcessId();
        if (!Check(browse2dPid1 != 0u, "browse2d worker did not record a PID")) return 1;

        error.clear();
        SurfaceReply rejected3dSurface;
        if (!Check(!browse2dClient.LoadModel(models.front().wstring(), 2u, 64u, 64u, false, &rejected3dSurface, error) &&
                   browse2dClient.WorkerAlive() && browse2dClient.WorkerProcessId() == browse2dPid1,
                   "browse2d-only worker must reject 3D LoadModel while staying alive")) {
            return 1;
        }

        fasticc::ipc::model3d::Browse2DReply boundedHdr;
        error.clear();
        const auto boundedOutcome = browse2dClient.DecodeBrowse2DBounded(
            environmentHdr.wstring(), 3u, 4u, boundedHdr, error);
        if (!Check(boundedOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Completed &&
                   boundedHdr.width > 0u && boundedHdr.height > 0u &&
                   boundedHdr.width <= 4u && boundedHdr.height <= 4u &&
                   boundedHdr.sourceWidth == fullHdr.width && boundedHdr.sourceHeight == fullHdr.height &&
                   !boundedHdr.hdrRgba16.empty(),
                   "browse2d worker failed bounded HDR decode")) {
            PrintError(error);
            return 1;
        }

        fasticc::ipc::model3d::Browse2DReply missingHdr;
        error.clear();
        const auto domainOutcome = browse2dClient.DecodeBrowse2D(
            (temp.root / L"missing-2d.hdr").wstring(), 4u, missingHdr, error);
        if (!Check(domainOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::DomainError &&
                   browse2dClient.WorkerAlive() && browse2dClient.WorkerProcessId() == browse2dPid1,
                   "browse2d worker domain error killed worker")) {
            return 1;
        }

        HANDLE crashed2d = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, browse2dPid1);
        if (!Check(crashed2d != nullptr, "could not open browse2d worker for crash test")) return 1;
        if (!Check(TerminateProcess(crashed2d, 0xD13u) != FALSE && WaitForProcessExit(crashed2d),
                   "browse2d worker crash injection failed")) {
            CloseHandle(crashed2d);
            return 1;
        }
        CloseHandle(crashed2d);

        fasticc::ipc::model3d::Browse2DReply recoveredHdr;
        error.clear();
        const auto recoveredOutcome = browse2dClient.DecodeBrowse2D(
            environmentHdr.wstring(), 5u, recoveredHdr, error);
        const DWORD browse2dPid2 = browse2dClient.WorkerProcessId();
        if (!Check(recoveredOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Completed &&
                   browse2dPid2 != 0u && browse2dPid2 != browse2dPid1 &&
                   recoveredHdr.width == fullHdr.width && recoveredHdr.height == fullHdr.height,
                   "browse2d worker did not recover on fresh process after crash")) {
            PrintError(error);
            return 1;
        }

        HANDLE shutdown2d = OpenProcess(SYNCHRONIZE, FALSE, browse2dPid2);
        browse2dClient.Shutdown();
        if (shutdown2d != nullptr) {
            const bool exited = WaitForProcessExit(shutdown2d);
            CloseHandle(shutdown2d);
            if (!Check(exited, "browse2d worker stayed alive after Shutdown")) return 1;
        }

        SetEnvironmentVariableW(L"QIEWER_MODEL_2D_WORKER", L"0");
        fasticc::ipc::model3d::Browse2DReply disabledHdr;
        error.clear();
        const auto disabledOutcome = browse2dClient.DecodeBrowse2D(
            environmentHdr.wstring(), 6u, disabledHdr, error);
        SetEnvironmentVariableW(L"QIEWER_MODEL_2D_WORKER", nullptr);
        if (!Check(disabledOutcome == fasticc::ipc::model3d::Browse2DTransportOutcome::Disabled,
                   "QIEWER_MODEL_2D_WORKER=0 did not disable 2D worker client")) {
            return 1;
        }
    }

    std::cout << "Qiewer model worker contract: PASS\n";
    return 0;
}
