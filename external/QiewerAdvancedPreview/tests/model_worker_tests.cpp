#include <Windows.h>
#include <winioctl.h>
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "ipc/model_worker_protocol.h"
#include "ipc/shared_surface_win.h"
#include "../preview/include/qiewer_preview/preview_api.h"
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

static_assert(sizeof(fasticc::ipc::model3d::ModelMaterialPresetPayload) == 4u,
              "Model material preset wire payload size changed");
static_assert(sizeof(fasticc::ipc::model3d::ModelShadingPayload) == 4u,
              "Model shading wire payload size changed");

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

bool WriteTexturedModelFixture(const TempTree& temp, fs::path& modelPath) {
    const fs::path sourceTexture = temp.projectRoot / L"tools" / L"test_assets" / L"pbr_fixture" / L"Fixture_BaseColor.png";
    const fs::path texturePath = temp.root / L"material_preview_texture.png";
    const fs::path materialPath = temp.root / L"material_preview.mtl";
    modelPath = temp.root / L"material_preview.obj";
    if (!fs::is_regular_file(sourceTexture)) return false;
    std::error_code ec;
    fs::copy_file(sourceTexture, texturePath, fs::copy_options::none, ec);
    if (ec) return false;
    if (!WriteText(materialPath,
            "newmtl PreviewMaterial\nKd 1 1 1\nmap_Kd material_preview_texture.png\n")) return false;
    return WriteText(modelPath,
        "mtllib material_preview.mtl\n"
        "o MaterialPreview\n"
        "usemtl PreviewMaterial\n"
        "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
        "vt 0 0\nvt 1 0\nvt 0 1\n"
        "vn 0 0 1\n"
        "f 1/1/1 2/2/1 3/3/1\n");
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

double MeanAbsolutePixelError(const std::vector<std::uint8_t>& a,
                              const std::vector<std::uint8_t>& b) {
    if (a.empty() || a.size() != b.size()) return (std::numeric_limits<double>::infinity)();
    std::uint64_t difference = 0u;
    for (std::size_t i = 0; i < a.size(); ++i) {
        difference += static_cast<std::uint64_t>(std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
    }
    return static_cast<double>(difference) / static_cast<double>(a.size());
}

bool TestModelMaterialPresetWorker(ModelWorkerClient& client, const fs::path& texturedModel,
                                   const fs::path& untexturedModel, std::uint64_t& generation) {
    using qiewer::preview::ModelMaterialPreset;
    const std::uint64_t materialGeneration = generation++;
    SurfaceReply frame;
    std::wstring error;
    if (!Check(client.LoadModel(texturedModel.wstring(), materialGeneration, 320u, 240u, false, &frame, error),
               "worker failed to load a real textured material fixture")) {
        PrintError(error);
        return false;
    }
    if (!Check(frame.hasOriginalMaterial == 1u &&
               frame.materialPreset == static_cast<std::uint8_t>(ModelMaterialPreset::Original),
               "textured model must report Original availability and default to Original")) return false;
    if (!Check(OpenAndConsumeSharedSurface(frame),
               "initial textured model surface was not consumable")) return false;

    std::vector<std::uint8_t> goldPixels, silverPixels;
    const std::array<ModelMaterialPreset, 7> presets{{
        ModelMaterialPreset::Gray, ModelMaterialPreset::White, ModelMaterialPreset::Original,
        ModelMaterialPreset::Gold, ModelMaterialPreset::Silver, ModelMaterialPreset::Skin,
        ModelMaterialPreset::Clay}};
    for (const auto preset : presets) {
        error.clear();
        SurfaceReply changed;
        if (!Check(client.SetModelMaterialPreset(
                       materialGeneration, static_cast<std::uint8_t>(preset), changed, error),
                   "model material preset request did not return its correlated surface ack")) {
            PrintError(error);
            return false;
        }
        if (!Check(changed.hasOriginalMaterial == 1u &&
                   changed.materialPreset == static_cast<std::uint8_t>(preset),
                   "material preset ack did not report current capability and preset")) return false;
        std::vector<std::uint8_t> pixels;
        if (!Check(OpenAndConsumeSharedSurface(changed, false, nullptr, &pixels),
                   "material preset did not publish a consumable shared frame")) return false;
        if (preset == ModelMaterialPreset::Gold) goldPixels = std::move(pixels);
        if (preset == ModelMaterialPreset::Silver) silverPixels = std::move(pixels);
        if (preset == ModelMaterialPreset::Gray) {
            // Regular controls remain one-way. A following preset ack must still
            // correlate to its own response and not consume a stale control reply.
            if (!Check(client.TryControl(fasticc::ipc::model3d::ControlCommand::Reset, materialGeneration) &&
                       OpenAndConsumeSharedSurface(changed),
                       "ordinary one-way control polluted the material preset response stream")) return false;
        }
    }
    if (!Check(MeanAbsolutePixelError(goldPixels, silverPixels) > 0.1,
               "Gold and Silver presets did not produce distinct rendered pixels")) return false;

    const std::uint64_t plainGeneration = generation++;
    error.clear();
    if (!Check(client.LoadModel(untexturedModel.wstring(), plainGeneration, 320u, 240u, false, &frame, error) &&
               frame.hasOriginalMaterial == 0u &&
               frame.materialPreset == static_cast<std::uint8_t>(ModelMaterialPreset::Gray),
               "placeholder-only model must default to Gray with Original unavailable")) {
        PrintError(error);
        return false;
    }
    if (!Check(OpenAndConsumeSharedSurface(frame),
               "initial placeholder-only model surface was not consumable")) return false;
    SurfaceReply rejected;
    error.clear();
    if (!Check(!client.SetModelMaterialPreset(
                   plainGeneration, static_cast<std::uint8_t>(ModelMaterialPreset::Original), rejected, error) &&
               client.WorkerAlive() && !error.empty(),
               "Original request without a material must fail without retiring the worker")) return false;
    error.clear();
    if (!Check(!client.SetModelMaterialPreset(plainGeneration, 7u, rejected, error) &&
               client.WorkerAlive(),
               "out-of-range material preset must be rejected before transport")) return false;
    error.clear();
    if (!Check(!client.SetModelMaterialPreset(
                   plainGeneration - 1u, static_cast<std::uint8_t>(ModelMaterialPreset::Gray), rejected, error) &&
               client.WorkerAlive() && !error.empty(),
               "stale material preset request must be rejected without retiring the worker")) return false;
    SurfaceReply afterRejected;
    error.clear();
    if (!Check(client.ResizeModel(plainGeneration, 320u, 240u, afterRejected, error) &&
               afterRejected.hasOriginalMaterial == 0u &&
               afterRejected.materialPreset == static_cast<std::uint8_t>(ModelMaterialPreset::Gray) &&
               OpenAndConsumeSharedSurface(afterRejected),
               "rejected Original request changed the active preview preset")) {
        PrintError(error);
        return false;
    }
    // Navigation can retire a successful ack after its shared frame reached
    // key=1. Exercise the recovery used by the bridge without presenting that
    // retired frame, then load another model at the exact same surface size.
    SurfaceReply retiredFrame;
    if (!Check(client.SetModelMaterialPreset(plainGeneration,
            static_cast<std::uint8_t>(ModelMaterialPreset::Skin), retiredFrame, error),
            "failed to prepare the unconsumed retired material frame")) return false;
    const DWORD warmPid = GetProcessId(client.process_.Get());
    if (!Check(client.TryReleaseSceneWarmOrCancel(plainGeneration),
            "idle material navigation did not release the warm scene")) return false;
    const std::uint64_t warmGeneration = generation++;
    SurfaceReply warmReplacement;
    if (!Check(client.LoadModel(untexturedModel.wstring(), warmGeneration, 320u, 240u, false,
            &warmReplacement, error) && OpenAndConsumeSharedSurface(warmReplacement) &&
            GetProcessId(client.process_.Get()) == warmPid,
            "warm same-size navigation reused an unconsumed retired material frame")) return false;
    if (!Check(client.SetModelMaterialPreset(warmGeneration,
            static_cast<std::uint8_t>(ModelMaterialPreset::Skin), retiredFrame, error),
            "failed to prepare a material frame retired after its ack")) return false;
    client.ResetForNavigation();
    if (!Check(!client.WorkerAlive(), "retired material frame producer was not reset")) return false;
    SurfaceReply replacement;
    if (!Check(client.LoadModel(untexturedModel.wstring(), generation++, 320u, 240u, false, &replacement, error) &&
            replacement.materialPreset == static_cast<std::uint8_t>(ModelMaterialPreset::Gray) &&
            OpenAndConsumeSharedSurface(replacement),
            "same-size navigation retained an unconsumed retired material frame")) return false;
    return true;
}

bool VerifyModelShadingModes(const fs::path& root, ModelWorkerClient& client,
                             std::uint64_t& generation) {
    using qiewer::preview::ModelMaterialPreset;
    using qiewer::preview::ModelShadingMode;

    // Build an angled faceted OBJ (one 20-degree gentle bend and one 90-degree
    // hard corner) with intentionally tilted authored normals so Original,
    // Flat, Smooth, and Angle(0/30/180) are all visually distinguishable.
    const fs::path shadingObj = root / L"shading-modes-fixture.obj";
    const double a20 = 20.0 * 3.14159265358979323846 / 180.0;
    const double c20 = std::cos(a20);
    const double s20 = std::sin(a20);
    std::ostringstream obj;
    obj << "o ShadingFixture\n"
        << "v -1.2 -1 0\n"
        << "v 0 -1 0\n"
        << "v 0 1 0\n"
        << "v -1.2 1 0\n"
        << "v " << c20 << " -1 " << -s20 << "\n"
        << "v " << c20 << " 1 " << -s20 << "\n"
        << "v " << c20 << " -1 " << (-s20 - 1.0) << "\n"
        << "v " << c20 << " 1 " << (-s20 - 1.0) << "\n"
        << "vn 0 0.70710678 0.70710678\n"
        << "vn 0.6 0 0.8\n"
        << "f 1//1 2//2 3//2 4//1\n"
        << "f 2//2 5//1 6//1 3//2\n"
        << "f 5//1 7//2 8//2 6//1\n";
    if (!Check(WriteText(shadingObj, obj.str()),
               "could not write shading modes OBJ fixture")) return false;

    const std::uint64_t shadingGeneration = generation++;
    SurfaceReply frame;
    std::wstring error;
    if (!Check(client.LoadModel(shadingObj.wstring(), shadingGeneration, 320u, 240u, false, &frame, error) &&
               frame.shadingMode == static_cast<std::uint8_t>(ModelShadingMode::Angle) &&
               frame.shadingAvailable == 1u &&
               frame.shadingAngleDeg == qiewer::preview::kDefaultModelShadingAngleDeg &&
               frame.quadCount == 3u && frame.triangleCount == 0u && frame.ngonCount == 0u,
               "shading fixture must load in Angle(30) mode by default with shading topology available")) {
        PrintError(error);
        return false;
    }
    if (!Check(OpenAndConsumeSharedSurface(frame),
               "initial shading fixture surface was not consumable")) return false;

    // Apply Gold material preset before cycling shading modes to verify shading
    // changes preserve material preset and source face statistics.
    SurfaceReply goldAck;
    std::vector<std::uint8_t> initialAngle30Pixels, originalPixels, flatPixels, smoothPixels, angle30Pixels, angle0Pixels, angle180Pixels, restoredOriginalPixels;
    if (!Check(client.SetModelMaterialPreset(
                   shadingGeneration, static_cast<std::uint8_t>(ModelMaterialPreset::Gold), goldAck, error) &&
               OpenAndConsumeSharedSurface(goldAck, false, nullptr, &initialAngle30Pixels),
               "failed to set Gold material before shading checks")) {
        PrintError(error);
        return false;
    }

    auto setAndRead = [&](ModelShadingMode mode, std::uint16_t angleDeg,
                          std::vector<std::uint8_t>& outPixels, const char* label) -> bool {
        SurfaceReply ack;
        error.clear();
        if (!Check(client.SetModelShading(
                       shadingGeneration, static_cast<std::uint8_t>(mode), angleDeg, ack, error),
                   label)) {
            PrintError(error);
            return false;
        }
        if (!Check(ack.shadingMode == static_cast<std::uint8_t>(mode) &&
                   ack.shadingAvailable == 1u &&
                   ack.materialPreset == static_cast<std::uint8_t>(ModelMaterialPreset::Gold) &&
                   ack.quadCount == 3u && ack.triangleCount == 0u && ack.ngonCount == 0u &&
                   (mode != ModelShadingMode::Angle || ack.shadingAngleDeg == angleDeg),
                   "shading ack must preserve Gold material, source face counts, and report active mode/angle")) {
            return false;
        }
        return Check(OpenAndConsumeSharedSurface(ack, false, nullptr, &outPixels),
                     "shading mode did not publish a consumable shared frame");
    };

    if (!setAndRead(ModelShadingMode::Original, 30u, originalPixels, "Original shading failed")) return false;
    if (!setAndRead(ModelShadingMode::Flat, 30u, flatPixels, "Flat shading failed")) return false;
    if (!setAndRead(ModelShadingMode::Smooth, 30u, smoothPixels, "Smooth shading failed")) return false;
    if (!setAndRead(ModelShadingMode::Angle, 30u, angle30Pixels, "Angle 30 shading failed")) return false;
    if (!setAndRead(ModelShadingMode::Angle, 0u, angle0Pixels, "Angle 0 shading failed")) return false;
    if (!setAndRead(ModelShadingMode::Angle, 180u, angle180Pixels, "Angle 180 shading failed")) return false;
    if (!setAndRead(ModelShadingMode::Original, 30u, restoredOriginalPixels, "Original restore failed")) return false;

    if (!Check(initialAngle30Pixels == angle30Pixels &&
               MeanAbsolutePixelError(originalPixels, flatPixels) > 0.5 &&
               MeanAbsolutePixelError(flatPixels, smoothPixels) > 0.5 &&
               MeanAbsolutePixelError(angle30Pixels, flatPixels) > 0.2 &&
               MeanAbsolutePixelError(angle30Pixels, smoothPixels) > 0.2,
               "Initial Angle(30) must match explicit Angle(30), and Original/Flat/Smooth/Angle(30) must be distinct")) return false;
    if (!Check(MeanAbsolutePixelError(angle0Pixels, flatPixels) <= 0.1 &&
               MeanAbsolutePixelError(angle180Pixels, smoothPixels) <= 0.1 &&
               originalPixels == restoredOriginalPixels,
               "Angle(0) must match Flat, Angle(180) must match Smooth, and Original must restore exact pixels")) return false;

    // Verify wireframe state survives shading recomputation and Original restore.
    std::vector<std::uint8_t> wireOriginalPixels, wireFlatPixels, wireRestoredPixels;
    if (!Check(client.TryControl(fasticc::ipc::model3d::ControlCommand::ToggleWireframe, shadingGeneration) &&
               OpenAndConsumeSharedSurface(goldAck, false, nullptr, &wireOriginalPixels) &&
               MeanAbsolutePixelError(originalPixels, wireOriginalPixels) > 0.1,
               "enabling wireframe before shading switch did not change rendered pixels")) return false;
    if (!setAndRead(ModelShadingMode::Flat, 30u, wireFlatPixels, "Flat shading with wireframe failed")) return false;
    if (!setAndRead(ModelShadingMode::Original, 30u, wireRestoredPixels, "Original restore with wireframe failed")) return false;
    if (!Check(wireOriginalPixels == wireRestoredPixels &&
               MeanAbsolutePixelError(flatPixels, wireFlatPixels) > 0.1,
               "wireframe overlay was not preserved across shading mode changes")) return false;

    // Invalid mode/angle and stale generation must be rejected cleanly without
    // killing the worker or altering the active shading state.
    SurfaceReply rejected;
    error.clear();
    if (!Check(!client.SetModelShading(shadingGeneration, 4u, 30u, rejected, error) &&
               !client.SetModelShading(shadingGeneration, 3u, 181u, rejected, error) &&
               client.WorkerAlive(),
               "out-of-range shading mode or angle must be rejected before transport")) return false;
    if (!Check(!client.SetModelShading(shadingGeneration - 1u,
                                       static_cast<std::uint8_t>(ModelShadingMode::Flat), 30u, rejected, error) &&
               client.WorkerAlive() && !error.empty(),
               "stale shading request must be rejected without retiring the worker")) return false;

    SurfaceReply resizedAfter;
    if (!Check(client.ResizeModel(shadingGeneration, 320u, 240u, resizedAfter, error) &&
               resizedAfter.shadingMode == static_cast<std::uint8_t>(ModelShadingMode::Original) &&
               resizedAfter.materialPreset == static_cast<std::uint8_t>(ModelMaterialPreset::Gold) &&
               OpenAndConsumeSharedSurface(resizedAfter),
               "rejected shading requests altered active shading or material state")) {
        PrintError(error);
        return false;
    }
    return true;
}

bool GrayForegroundPercentiles(const std::vector<std::uint8_t>& redPixels,
                               std::uint8_t& p10, std::uint8_t& p90) {
    std::vector<std::uint8_t> foreground;
    foreground.reserve(redPixels.size() / 6u);
    for (const std::uint8_t value : redPixels) {
        // The neutral model background peaks below this level; keep the gray
        // panels, including their dark face, in the lighting distribution.
        if (value > 35u) foreground.push_back(value);
    }
    if (foreground.size() < 500u) return false;
    std::sort(foreground.begin(), foreground.end());
    p10 = foreground[(foreground.size() - 1u) * 10u / 100u];
    p90 = foreground[(foreground.size() - 1u) * 90u / 100u];
    return true;
}

bool PairedPanelMedians(const std::vector<std::uint8_t>& redPixels, unsigned width, unsigned height,
                        std::uint8_t& leftMedian, std::uint8_t& rightMedian) {
    if (width == 0u || height == 0u ||
        redPixels.size() != static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) return false;
    std::vector<std::uint8_t> left, right;
    left.reserve(redPixels.size() / 12u);
    right.reserve(redPixels.size() / 12u);
    for (unsigned y = 0u; y < height; ++y) {
        for (unsigned x = 0u; x < width; ++x) {
            const std::uint8_t value = redPixels[static_cast<std::size_t>(y) * width + x];
            if (value <= 35u) continue; // Exclude the neutral background.
            (x < width / 2u ? left : right).push_back(value);
        }
    }
    if (left.size() < 200u || right.size() < 200u) return false;
    std::sort(left.begin(), left.end());
    std::sort(right.begin(), right.end());
    leftMedian = left[left.size() / 2u];
    rightMedian = right[right.size() / 2u];
    return true;
}

struct LightingTestVec3 final { float x = 0.0f, y = 0.0f, z = 0.0f; };

LightingTestVec3 Add(LightingTestVec3 a, LightingTestVec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

LightingTestVec3 Scale(LightingTestVec3 value, float scale) {
    return {value.x * scale, value.y * scale, value.z * scale};
}

LightingTestVec3 Cross(LightingTestVec3 a, LightingTestVec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

LightingTestVec3 Normalize(LightingTestVec3 value) {
    const float length = std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z);
    if (length <= 1.0e-6f) return {};
    return Scale(value, 1.0f / length);
}

bool WriteGrayLightingFixture(const fs::path& path) {
    // A camera-relative triptych with known face normals: one camera-facing
    // panel and two grazing panels on opposite sides. STL preserves these
    // normals and coordinates without importing material or texture state.
    constexpr float yaw = 0.0f;
    constexpr float pitch = 0.0f;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const LightingTestVec3 cameraDirection{cp * sy, sp, cp * cy};
    const LightingTestVec3 cameraRight{cy, 0.0f, -sy};
    const LightingTestVec3 cameraUp = Normalize(Cross(cameraDirection, cameraRight));
    const LightingTestVec3 towardCamera = Scale(cameraDirection, -1.0f);
    const std::array<LightingTestVec3, 3> normals{
        Normalize(Add(towardCamera, Scale(cameraRight, 2.85f))),
        towardCamera,
        Normalize(Add(towardCamera, Scale(cameraRight, -2.85f)))
    };
    constexpr float centerOffsets[] = {-1.4f, 0.0f, 1.4f};
    constexpr float halfExtent = 0.72f;
    std::string stl = "solid gray_lighting_panels\n";
    const auto vectorText = [](LightingTestVec3 value) {
        return std::to_string(value.x) + " " + std::to_string(value.y) + " " + std::to_string(value.z);
    };
    const auto toRh = [](LightingTestVec3 value) -> LightingTestVec3 {
        return {value.x, value.y, -value.z};
    };
    const auto emitTriangle = [&](LightingTestVec3 normal, LightingTestVec3 a,
                                  LightingTestVec3 b, LightingTestVec3 c) {
        // STL is loaded as right-handed and converted to LH by LoadStlModel;
        // author the LH camera-relative test panels in RH coordinates so they
        // land at the exact intended LH positions/normals/winding.
        stl += " facet normal " + vectorText(toRh(normal)) + "\n  outer loop\n";
        stl += "   vertex " + vectorText(toRh(a)) + "\n";
        stl += "   vertex " + vectorText(toRh(c)) + "\n";
        stl += "   vertex " + vectorText(toRh(b)) + "\n";
        stl += "  endloop\n endfacet\n";
    };
    for (std::size_t panel = 0; panel < normals.size(); ++panel) {
        const LightingTestVec3 normal = normals[panel];
        const LightingTestVec3 panelRight = Normalize(Cross(cameraUp, normal));
        const LightingTestVec3 center = Scale(cameraRight, centerOffsets[panel]);
        const LightingTestVec3 horizontal = Scale(panelRight, halfExtent);
        const LightingTestVec3 vertical = Scale(cameraUp, halfExtent);
        const LightingTestVec3 p0 = Add(Add(center, Scale(horizontal, -1.0f)), Scale(vertical, -1.0f));
        const LightingTestVec3 p1 = Add(Add(center, horizontal), Scale(vertical, -1.0f));
        const LightingTestVec3 p2 = Add(Add(center, horizontal), vertical);
        const LightingTestVec3 p3 = Add(Add(center, Scale(horizontal, -1.0f)), vertical);
        emitTriangle(normal, p0, p1, p2);
        emitTriangle(normal, p0, p2, p3);
    }
    stl += "endsolid gray_lighting_panels\n";
    return WriteText(path, stl);
}

bool WriteOppositeWindingLightingFixture(const fs::path& path) {
    // The two panels occupy the same camera-facing plane and share the same
    // visible-side normal. The right panel reverses both its winding and its
    // authored facet normal, so it is rasterized as a backface of a two-sided
    // gray surface and should receive the same lighting after normal flipping.
    constexpr float yaw = 0.0f;
    constexpr float pitch = 0.0f;
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const LightingTestVec3 cameraDirection{cp * sy, sp, cp * cy};
    const LightingTestVec3 cameraRight{cy, 0.0f, -sy};
    const LightingTestVec3 cameraUp = Normalize(Cross(cameraDirection, cameraRight));
    const LightingTestVec3 towardCamera = Scale(cameraDirection, -1.0f);
    const std::array<LightingTestVec3, 2> normals{towardCamera, Scale(towardCamera, -1.0f)};
    constexpr float centerOffsets[] = {-1.05f, 1.05f};
    constexpr float halfExtent = 0.68f;
    std::string stl = "solid opposite_winding_panels\n";
    const auto vectorText = [](LightingTestVec3 value) {
        return std::to_string(value.x) + " " + std::to_string(value.y) + " " + std::to_string(value.z);
    };
    const auto toRh = [](LightingTestVec3 value) -> LightingTestVec3 {
        return {value.x, value.y, -value.z};
    };
    const auto emitTriangle = [&](LightingTestVec3 normal, LightingTestVec3 a,
                                  LightingTestVec3 b, LightingTestVec3 c) {
        stl += " facet normal " + vectorText(toRh(normal)) + "\n  outer loop\n";
        stl += "   vertex " + vectorText(toRh(a)) + "\n";
        stl += "   vertex " + vectorText(toRh(c)) + "\n";
        stl += "   vertex " + vectorText(toRh(b)) + "\n";
        stl += "  endloop\n endfacet\n";
    };
    for (std::size_t panel = 0; panel < normals.size(); ++panel) {
        const LightingTestVec3 normal = normals[panel];
        const LightingTestVec3 panelRight = Normalize(Cross(cameraUp, normal));
        const LightingTestVec3 center = Scale(cameraRight, centerOffsets[panel]);
        const LightingTestVec3 horizontal = Scale(panelRight, halfExtent);
        const LightingTestVec3 vertical = Scale(cameraUp, halfExtent);
        const LightingTestVec3 p0 = Add(Add(center, Scale(horizontal, -1.0f)), Scale(vertical, -1.0f));
        const LightingTestVec3 p1 = Add(Add(center, horizontal), Scale(vertical, -1.0f));
        const LightingTestVec3 p2 = Add(Add(center, horizontal), vertical);
        const LightingTestVec3 p3 = Add(Add(center, Scale(horizontal, -1.0f)), vertical);
        emitTriangle(normal, p0, p1, p2);
        emitTriangle(normal, p0, p2, p3);
    }
    stl += "endsolid opposite_winding_panels\n";
    return WriteText(path, stl);
}

bool WriteAsymmetricCoordFixtures(const fs::path& glbPath,
                                  const fs::path& asciiStlPath,
                                  const fs::path& binaryStlPath) {
    // Strictly asymmetric closed L-wedge in RH coordinates: a tall vertical stem
    // on the -X/+Z side and a low horizontal arm extending to +X/-Z, plus a
    // step so horizontal mirroring produces an unmistakable rendered diff.
    struct Tri {
        LightingTestVec3 a, b, c;
    };
    std::vector<Tri> tris;
    auto addBox = [&](float x0, float y0, float z0, float x1, float y1, float z1) {
        const LightingTestVec3 v000{x0, y0, z0}, v100{x1, y0, z0}, v110{x1, y1, z0}, v010{x0, y1, z0};
        const LightingTestVec3 v001{x0, y0, z1}, v101{x1, y0, z1}, v111{x1, y1, z1}, v011{x0, y1, z1};
        // Outward RH CCW faces
        tris.push_back({v001, v101, v111}); tris.push_back({v001, v111, v011}); // +Z
        tris.push_back({v100, v000, v010}); tris.push_back({v100, v010, v110}); // -Z
        tris.push_back({v101, v100, v110}); tris.push_back({v101, v110, v111}); // +X
        tris.push_back({v000, v001, v011}); tris.push_back({v000, v011, v010}); // -X
        tris.push_back({v011, v111, v110}); tris.push_back({v011, v110, v010}); // +Y
        tris.push_back({v000, v100, v101}); tris.push_back({v000, v101, v001}); // -Y
    };
    addBox(-1.2f, -0.8f, 0.2f, -0.3f, 1.4f, 1.2f);
    addBox(-0.3f, -0.8f, -0.9f, 1.5f, -0.1f, 0.2f);
    addBox(0.6f, -0.1f, -0.9f, 1.5f, 0.6f, -0.2f);

    const auto faceNormal = [](const Tri& t) {
        return Normalize(Cross(
            {t.b.x - t.a.x, t.b.y - t.a.y, t.b.z - t.a.z},
            {t.c.x - t.a.x, t.c.y - t.a.y, t.c.z - t.a.z}));
    };

    // Reference GLB (glTF 2.0 RH -> LH reference format)
    {
        std::vector<float> posData;
        std::vector<float> normData;
        posData.reserve(tris.size() * 9u);
        normData.reserve(tris.size() * 9u);
        float minP[3] = {1e9f, 1e9f, 1e9f}, maxP[3] = {-1e9f, -1e9f, -1e9f};
        auto pushPos = [&](const LightingTestVec3& v) {
            posData.push_back(v.x); posData.push_back(v.y); posData.push_back(v.z);
            minP[0] = std::min(minP[0], v.x); minP[1] = std::min(minP[1], v.y); minP[2] = std::min(minP[2], v.z);
            maxP[0] = std::max(maxP[0], v.x); maxP[1] = std::max(maxP[1], v.y); maxP[2] = std::max(maxP[2], v.z);
        };
        for (const auto& t : tris) {
            const auto n = faceNormal(t);
            pushPos(t.a); pushPos(t.b); pushPos(t.c);
            for (int k = 0; k < 3; ++k) {
                normData.push_back(n.x); normData.push_back(n.y); normData.push_back(n.z);
            }
        }
        std::vector<std::uint8_t> bin;
        const auto appendBytes = [&](const void* src, std::size_t n) {
            const auto* p = reinterpret_cast<const std::uint8_t*>(src);
            bin.insert(bin.end(), p, p + n);
        };
        const std::size_t posBytes = posData.size() * sizeof(float);
        const std::size_t normBytes = normData.size() * sizeof(float);
        appendBytes(posData.data(), posBytes);
        appendBytes(normData.data(), normBytes);
        const std::size_t vcount = tris.size() * 3u;
        std::string json = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":" +
            std::to_string(bin.size()) + "}],\"bufferViews\":[" +
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":" + std::to_string(posBytes) + ",\"target\":34962}," +
            "{\"buffer\":0,\"byteOffset\":" + std::to_string(posBytes) + ",\"byteLength\":" + std::to_string(normBytes) + ",\"target\":34962}]," +
            "\"accessors\":[" +
            "{\"bufferView\":0,\"componentType\":5126,\"count\":" + std::to_string(vcount) + ",\"type\":\"VEC3\",\"min\":[" +
            std::to_string(minP[0]) + "," + std::to_string(minP[1]) + "," + std::to_string(minP[2]) + "],\"max\":[" +
            std::to_string(maxP[0]) + "," + std::to_string(maxP[1]) + "," + std::to_string(maxP[2]) + "]}," +
            "{\"bufferView\":1,\"componentType\":5126,\"count\":" + std::to_string(vcount) + ",\"type\":\"VEC3\"}]," +
            "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1}}]}]," +
            "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
        while ((json.size() & 3u) != 0u) json.push_back(' ');
        while ((bin.size() & 3u) != 0u) bin.push_back(0u);
        std::vector<std::uint8_t> glb;
        auto pushU32 = [&](std::uint32_t v) {
            glb.push_back(static_cast<std::uint8_t>(v & 0xffu));
            glb.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
            glb.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
            glb.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
        };
        pushU32(0x46546c67u);
        pushU32(2u);
        pushU32(static_cast<std::uint32_t>(12u + 8u + json.size() + 8u + bin.size()));
        pushU32(static_cast<std::uint32_t>(json.size()));
        pushU32(0x4e4f534au);
        glb.insert(glb.end(), json.begin(), json.end());
        pushU32(static_cast<std::uint32_t>(bin.size()));
        pushU32(0x004e4942u);
        glb.insert(glb.end(), bin.begin(), bin.end());
        std::ofstream glbOut(glbPath, std::ios::binary | std::ios::trunc);
        if (!glbOut) return false;
        glbOut.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
        if (!glbOut) return false;
    }

    // ASCII STL
    std::string stl = "solid asymmetric_coord_fixture\n";
    for (const auto& t : tris) {
        const auto n = faceNormal(t);
        stl += " facet normal " + std::to_string(n.x) + " " + std::to_string(n.y) + " " + std::to_string(n.z) + "\n  outer loop\n";
        stl += "   vertex " + std::to_string(t.a.x) + " " + std::to_string(t.a.y) + " " + std::to_string(t.a.z) + "\n";
        stl += "   vertex " + std::to_string(t.b.x) + " " + std::to_string(t.b.y) + " " + std::to_string(t.b.z) + "\n";
        stl += "   vertex " + std::to_string(t.c.x) + " " + std::to_string(t.c.y) + " " + std::to_string(t.c.z) + "\n";
        stl += "  endloop\n endfacet\n";
    }
    stl += "endsolid asymmetric_coord_fixture\n";
    if (!WriteText(asciiStlPath, stl)) return false;

    // Binary STL
    std::ofstream bin(binaryStlPath, std::ios::binary | std::ios::trunc);
    if (!bin) return false;
    char header[80]{};
    bin.write(header, sizeof(header));
    const std::uint32_t triCount = static_cast<std::uint32_t>(tris.size());
    bin.write(reinterpret_cast<const char*>(&triCount), sizeof(triCount));
    for (const auto& t : tris) {
        const auto n = faceNormal(t);
        const float rec[12] = {n.x, n.y, n.z, t.a.x, t.a.y, t.a.z, t.b.x, t.b.y, t.b.z, t.c.x, t.c.y, t.c.z};
        const std::uint16_t attr = 0u;
        bin.write(reinterpret_cast<const char*>(rec), sizeof(rec));
        bin.write(reinterpret_cast<const char*>(&attr), sizeof(attr));
    }
    return static_cast<bool>(bin);
}

std::vector<std::uint8_t> MirrorHorizontal(const std::vector<std::uint8_t>& pixels,
                                           unsigned width, unsigned height) {
    std::vector<std::uint8_t> mirrored(pixels.size(), 0u);
    if (pixels.size() != static_cast<std::size_t>(width) * height) return mirrored;
    for (unsigned y = 0; y < height; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (unsigned x = 0; x < width; ++x) {
            mirrored[row + (width - 1u - x)] = pixels[row + x];
        }
    }
    return mirrored;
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
    fs::path realMaterialObj;
    if (!Check(WriteTexturedModelFixture(temp, realMaterialObj),
               "failed to build a real textured material fixture")) return 1;

    // Protocol fault injection stays at the contract boundary: malformed version,
    // oversized control payload, and unknown type must all be rejected before allocation.
    MessageHeader malformed{};
    malformed.type = fasticc::ipc::model3d::WireType(MessageType::LoadModel);
    malformed.generation = fasticc::GenerationTag(1u);
    malformed.version.major = fasticc::ipc::kProtocolMajor + 1u;
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::UnsupportedVersion,
               "protocol mismatch was not rejected")) return 1;
    malformed = {};
    malformed.version.major = fasticc::ipc::model3d::kModelProtocolVersion.major;
    malformed.version.minor = static_cast<std::uint16_t>(6u); // Protocol 1.6 predates this surface layout.
    malformed.type = fasticc::ipc::model3d::WireType(MessageType::LoadModel);
    malformed.generation = fasticc::GenerationTag(1u);
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::UnsupportedVersion,
               "protocol 1.6 peer was not rejected by the current worker protocol")) return 1;
    malformed = {};
    malformed.version = fasticc::ipc::model3d::kModelProtocolVersion;
    malformed.generation = fasticc::GenerationTag(1u);
    const std::array<std::uint16_t, 3> retiredTypes{
        static_cast<std::uint16_t>(0x0109u),
        static_cast<std::uint16_t>(0x010Au),
        static_cast<std::uint16_t>(0x010Bu)};
    for (const std::uint16_t retiredType : retiredTypes) {
        malformed.type = static_cast<fasticc::ipc::MessageType>(retiredType);
        if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::InvalidMessageType,
                   "retired optimization command was not rejected by the current worker protocol")) return 1;
    }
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
    fasticc::ipc::model3d::SurfaceReadyPayload surfacePayload{};
    surfacePayload.surface.width = 1u;
    surfacePayload.surface.height = 1u;
    surfacePayload.surface.rowStrideBytes = 4u;
    surfacePayload.surface.byteSize = 4u;
    surfacePayload.surface.pixelFormat = fasticc::ipc::WirePixelFormat::Rgba8Unorm;
    surfacePayload.surface.transport = fasticc::ipc::SurfaceTransport::DxgiSharedNtHandle;
    surfacePayload.surface.handleType = fasticc::ipc::HandleType::DxgiNtHandle;
    surfacePayload.lease.resourceId = 1u;
    surfacePayload.lease.leaseId = 1u;
    surfacePayload.lease.byteSize = 4u;
    surfacePayload.lease.handleValue = 1u;
    surfacePayload.lease.handleType = fasticc::ipc::HandleType::DxgiNtHandle;
    if (!Check(fasticc::ipc::model3d::ValidateSurfacePayload(
                   surfacePayload, static_cast<std::uint32_t>(sizeof(surfacePayload))) == ErrorCode::None,
               "valid SurfaceReady payload was rejected")) return 1;
    surfacePayload.reserved[0] = 1u;
    if (!Check(fasticc::ipc::model3d::ValidateSurfacePayload(
                   surfacePayload, static_cast<std::uint32_t>(sizeof(surfacePayload))) == ErrorCode::InvalidHeader,
               "nonzero SurfaceReady reserved byte was accepted")) return 1;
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

    std::cerr << "PHASE material preset worker\n";
    if (!TestModelMaterialPresetWorker(client, realMaterialObj, models.front(), generation)) return 1;
    if (!VerifyModelShadingModes(temp.root, client, generation)) return 1;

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
    RECT panned{}, tiltedInitial{}, compensated{}, dollied{}, reset{};
    if (!Check(client.TryControl(ControlCommand::Pan, loadedGeneration, 20.0f, 10.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &panned) &&
               panned.left >= initialModel.left + 19 && panned.top >= initialModel.top + 9,
               "middle-pan command did not translate the rendered model down and right")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame) &&
               client.TryControl(ControlCommand::Orbit, loadedGeneration, 90.0f, 45.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &tiltedInitial) &&
               client.TryControl(ControlCommand::AdjustFocalLength, loadedGeneration, 240.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &compensated),
               "focal adjustment did not publish a frame")) return 1;
    // After orbiting so the planar fixture spans depth relative to the camera,
    // a compensated lens changes its perspective while retaining near-original framing.
    const LONG initialWidth = initialModel.right - initialModel.left;
    const LONG tiltedWidth = tiltedInitial.right - tiltedInitial.left;
    const LONG tiltedHeight = tiltedInitial.bottom - tiltedInitial.top;
    if (!Check(!EqualRect(&tiltedInitial, &compensated) &&
               std::abs((compensated.right - compensated.left) - tiltedWidth) <= tiltedWidth / 12 &&
               std::abs((compensated.bottom - compensated.top) - tiltedHeight) <= tiltedHeight / 12,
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
    RECT rolledSmall{}, rolledMore{}, unpannedRolled{}, pannedBeforeRoll{}, pannedRolled{}, afterResetRoll{}, rolledReset{};
    if (!Check(client.TryControl(ControlCommand::Roll, loadedGeneration, 25.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &rolledSmall) &&
               client.TryControl(ControlCommand::Roll, loadedGeneration, 90.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &rolledMore),
               "camera roll command did not publish incremental frames")) return 1;
    if (!Check(!EqualRect(&initialModel, &rolledSmall) && !EqualRect(&rolledSmall, &rolledMore),
               "camera roll should rotate the viewport incrementally rather than snapping")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame) &&
               client.TryControl(ControlCommand::Roll, loadedGeneration, 196.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &unpannedRolled),
               "unpanned camera roll did not publish a frame")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame) &&
               client.TryControl(ControlCommand::Pan, loadedGeneration, 35.0f, 20.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &pannedBeforeRoll) &&
               client.TryControl(ControlCommand::Roll, loadedGeneration, 196.0f, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, &pannedRolled),
               "panned camera roll did not publish a frame")) return 1;
    const LONG panDx = ((pannedBeforeRoll.left + pannedBeforeRoll.right) / 2) -
                       ((initialModel.left + initialModel.right) / 2);
    const LONG panDy = ((pannedBeforeRoll.top + pannedBeforeRoll.bottom) / 2) -
                       ((initialModel.top + initialModel.bottom) / 2);
    const LONG rolledDx = ((pannedRolled.left + pannedRolled.right) / 2) -
                          ((unpannedRolled.left + unpannedRolled.right) / 2);
    const LONG rolledDy = ((pannedRolled.top + pannedRolled.bottom) / 2) -
                          ((unpannedRolled.top + unpannedRolled.bottom) / 2);
    if (!Check(!EqualRect(&pannedBeforeRoll, &pannedRolled) &&
               std::abs(rolledDx - panDx) <= 4 &&
               std::abs(rolledDy - panDy) <= 4,
               "camera roll should pivot around the model geometric center instead of viewport center")) return 1;
    if (!Check(client.TryControl(ControlCommand::ResetRoll, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, &afterResetRoll) &&
               EqualRect(&afterResetRoll, &pannedBeforeRoll),
               "ResetRoll should clear only rotation angle while preserving pan")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, &rolledReset) &&
               EqualRect(&rolledReset, &initialModel),
               "model reset did not restore original framing after pan and roll")) return 1;

    // A full-screen orbit turn is about 1122 px at the requested 0.0056 rad/px
    // sensitivity (30% below the previous 0.008). The model and camera-relative
    // light rig should return to the same pixels after one complete turn.
    std::vector<std::uint8_t> orbitBaseline, orbitFullTurn, rollFullTurn, turnReset;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, nullptr, &orbitBaseline),
               "could not capture the reset model frame for rotation sensitivity")) return 1;
    constexpr float kFullTurnRadians = 6.28318530717958647692f;
    const float fullTurnPixels = kFullTurnRadians / 0.0056f;
    if (!Check(client.TryControl(ControlCommand::Orbit, loadedGeneration, fullTurnPixels, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, nullptr, &orbitFullTurn) &&
               MeanAbsolutePixelError(orbitBaseline, orbitFullTurn) <= 1.5,
               "one full camera orbit turn did not return to the original composition at 0.0056 rad/px")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, nullptr, &turnReset) &&
               MeanAbsolutePixelError(orbitBaseline, turnReset) <= 1.5,
               "camera reset did not restore the rotation sensitivity baseline")) return 1;
    if (!Check(client.TryControl(ControlCommand::Roll, loadedGeneration, fullTurnPixels, 0.0f) &&
               OpenAndConsumeSharedSurface(frame, false, nullptr, &rollFullTurn) &&
               MeanAbsolutePixelError(orbitBaseline, rollFullTurn) <= 1.5,
               "one full camera roll turn did not return to the original composition at 0.0056 rad/px")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, loadedGeneration) &&
               OpenAndConsumeSharedSurface(frame, false, nullptr, &turnReset) &&
               MeanAbsolutePixelError(orbitBaseline, turnReset) <= 1.5,
               "camera reset did not restore composition after a full roll turn")) return 1;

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
    std::vector<std::uint8_t> initialShading, originalShading, flatShading, restoredShading;
    SurfaceReply mixedInitialOriginal, mixedFlat, mixedOriginal;
    if (!Check(mixedFrame.shadingMode == static_cast<std::uint8_t>(qiewer::preview::ModelShadingMode::Angle) &&
               OpenAndConsumeSharedSurface(mixedFrame, false, nullptr, &initialShading) &&
               client.SetModelShading(mixedGeneration, static_cast<std::uint8_t>(qiewer::preview::ModelShadingMode::Original), 30u, mixedInitialOriginal, error) &&
               OpenAndConsumeSharedSurface(mixedInitialOriginal, false, nullptr, &originalShading) &&
               client.SetModelShading(mixedGeneration, static_cast<std::uint8_t>(qiewer::preview::ModelShadingMode::Flat), 30u, mixedFlat, error) &&
               OpenAndConsumeSharedSurface(mixedFlat, false, nullptr, &flatShading) &&
               client.SetModelShading(mixedGeneration, static_cast<std::uint8_t>(qiewer::preview::ModelShadingMode::Original), 30u, mixedOriginal, error) &&
               OpenAndConsumeSharedSurface(mixedOriginal, false, nullptr, &restoredShading) &&
               initialShading == flatShading && originalShading != flatShading && originalShading == restoredShading,
               "shading mode switch must change the rendered surface and restore exact Original pixels")) {
        PrintError(error);
        return 1;
    }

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

    const fs::path grayLightingModel = temp.root / L"gray-lighting-panels.stl";
    if (!Check(WriteGrayLightingFixture(grayLightingModel),
               "could not create known-normal gray lighting fixture")) return 1;
    std::cerr << "PHASE gray model lighting\n";
    SurfaceReply grayLightingFrame;
    const std::uint64_t grayLightingGeneration = generation++;
    error.clear();
    if (!Check(client.LoadModel(grayLightingModel.wstring(), grayLightingGeneration,
                                320u, 240u, false, &grayLightingFrame, error),
               "worker failed to render the known-normal gray lighting fixture")) {
        PrintError(error);
        return 1;
    }
    std::vector<std::uint8_t> grayLightingPixels, rotatedLightPixels, resetLightPixels;
    std::uint8_t p10 = 0u, p90 = 0u;
    if (!Check(OpenAndConsumeSharedSurface(grayLightingFrame, false, nullptr, &grayLightingPixels) &&
               GrayForegroundPercentiles(grayLightingPixels, p10, p90),
               "could not measure gray model foreground lighting")) return 1;
    std::cerr << "Gray lighting foreground P10=" << static_cast<unsigned>(p10)
              << " P90=" << static_cast<unsigned>(p90) << '\n';
    // The grazing panel receives fill, rather than being completely unlit.
    // Leave room for that fill while rejecting the old washed-out rig
    // (P10=163, P90=190 on this fixture).
    if (!Check(p10 <= 125u,
               "ordinary gray shading left the fill-lit panel too bright; check fill and ambient")) return 1;
    if (!Check(p90 < 230u && static_cast<unsigned>(p90 - p10) >= 60u,
               "ordinary gray shading lost midtone headroom or directional form contrast")) return 1;
    if (!Check(client.TryControl(ControlCommand::OrbitLight, grayLightingGeneration, 110.0f, 35.0f) &&
               OpenAndConsumeSharedSurface(grayLightingFrame, false, nullptr, &rotatedLightPixels) &&
               MeanAbsolutePixelError(grayLightingPixels, rotatedLightPixels) > 1.5,
               "rotating the ordinary gray model light rig did not change the rendered frame")) return 1;
    if (!Check(client.TryControl(ControlCommand::Reset, grayLightingGeneration) &&
               OpenAndConsumeSharedSurface(grayLightingFrame, false, nullptr, &resetLightPixels) &&
               MeanAbsolutePixelError(grayLightingPixels, resetLightPixels) <= 1.5,
               "reset did not restore the default ordinary gray model lighting")) return 1;

    const fs::path oppositeWindingModel = temp.root / L"opposite-winding-panels.stl";
    if (!Check(WriteOppositeWindingLightingFixture(oppositeWindingModel),
               "could not create opposite-winding double-sided lighting fixture")) return 1;
    std::cerr << "PHASE double-sided front/back lighting\n";
    SurfaceReply oppositeWindingFrame;
    const std::uint64_t oppositeWindingGeneration = generation++;
    error.clear();
    if (!Check(client.LoadModel(oppositeWindingModel.wstring(), oppositeWindingGeneration,
                                320u, 240u, false, &oppositeWindingFrame, error),
               "worker failed to render the opposite-winding lighting fixture")) {
        PrintError(error);
        return 1;
    }
    constexpr unsigned kLightingSurfaceWidth = 320u;
    constexpr unsigned kLightingSurfaceHeight = 240u;
    std::vector<std::uint8_t> smoothBackfacePixels, flatBackfacePixels;
    std::uint8_t smoothFrontMedian = 0u, smoothBackMedian = 0u;
    if (!Check(OpenAndConsumeSharedSurface(oppositeWindingFrame, false, nullptr, &smoothBackfacePixels) &&
               PairedPanelMedians(smoothBackfacePixels, kLightingSurfaceWidth, kLightingSurfaceHeight,
                                  smoothFrontMedian, smoothBackMedian),
               "could not read paired front/back panels in smooth shading")) return 1;
    std::cerr << "Double-sided smooth medians: front=" << static_cast<unsigned>(smoothFrontMedian)
              << " back=" << static_cast<unsigned>(smoothBackMedian) << '\n';
    if (!Check(std::abs(static_cast<int>(smoothFrontMedian) - static_cast<int>(smoothBackMedian)) <= 4,
               "smooth double-sided shading did not flip backface normals before lighting")) return 1;
    SurfaceReply oppositeFlat;
    if (!Check(client.SetModelShading(oppositeWindingGeneration,
                                      static_cast<std::uint8_t>(qiewer::preview::ModelShadingMode::Flat),
                                      30u, oppositeFlat, error) &&
               OpenAndConsumeSharedSurface(oppositeFlat, false, nullptr, &flatBackfacePixels),
               "flat-shading switch did not publish the double-sided test frame")) {
        PrintError(error);
        return 1;
    }
    std::uint8_t flatFrontMedian = 0u, flatBackMedian = 0u;
    if (!Check(PairedPanelMedians(flatBackfacePixels, kLightingSurfaceWidth, kLightingSurfaceHeight,
                                  flatFrontMedian, flatBackMedian),
               "could not read paired front/back panels in flat shading")) return 1;
    std::cerr << "Double-sided flat medians: front=" << static_cast<unsigned>(flatFrontMedian)
              << " back=" << static_cast<unsigned>(flatBackMedian) << '\n';
    if (!Check(std::abs(static_cast<int>(flatFrontMedian) - static_cast<int>(flatBackMedian)) <= 4,
               "flat double-sided shading did not flip backface normals before lighting")) return 1;

    // Asymmetric STL (ASCII + Binary) must render with the same LH orientation
    // as the reference GLB, and mirroring must produce a clearly different frame.
    {
        std::cerr << "PHASE asymmetric STL vs GLB coordinate parity\n";
        const fs::path asymGlb = temp.root / L"asymmetric-coord.glb";
        const fs::path asymAsciiStl = temp.root / L"asymmetric-coord-ascii.stl";
        const fs::path asymBinStl = temp.root / L"asymmetric-coord-bin.stl";
        if (!Check(WriteAsymmetricCoordFixtures(asymGlb, asymAsciiStl, asymBinStl),
                   "could not create asymmetric STL/GLB coordinate fixtures")) return 1;

        SurfaceReply glbFrame, asciiFrame, binFrame;
        std::vector<std::uint8_t> glbPixels, asciiPixels, binPixels;
        RECT glbBounds{}, asciiBounds{}, binBounds{};
        error.clear();
        if (!Check(client.LoadModel(asymGlb.wstring(), generation++, kLightingSurfaceWidth,
                                    kLightingSurfaceHeight, false, &glbFrame, error) &&
                   OpenAndConsumeSharedSurface(glbFrame, false, &glbBounds, &glbPixels),
                   "worker failed to render reference asymmetric GLB")) {
            PrintError(error);
            return 1;
        }
        error.clear();
        if (!Check(client.LoadModel(asymAsciiStl.wstring(), generation++, kLightingSurfaceWidth,
                                    kLightingSurfaceHeight, false, &asciiFrame, error) &&
                   OpenAndConsumeSharedSurface(asciiFrame, false, &asciiBounds, &asciiPixels),
                   "worker failed to render asymmetric ASCII STL")) {
            PrintError(error);
            return 1;
        }
        error.clear();
        if (!Check(client.LoadModel(asymBinStl.wstring(), generation++, kLightingSurfaceWidth,
                                    kLightingSurfaceHeight, false, &binFrame, error) &&
                   OpenAndConsumeSharedSurface(binFrame, false, &binBounds, &binPixels),
                   "worker failed to render asymmetric Binary STL")) {
            PrintError(error);
            return 1;
        }
        const double maeGlbAscii = MeanAbsolutePixelError(glbPixels, asciiPixels);
        const double maeGlbBin = MeanAbsolutePixelError(glbPixels, binPixels);
        const double maeAsciiBin = MeanAbsolutePixelError(asciiPixels, binPixels);
        const auto mirroredGlb = MirrorHorizontal(glbPixels, kLightingSurfaceWidth, kLightingSurfaceHeight);
        const double maeGlbMirrored = MeanAbsolutePixelError(glbPixels, mirroredGlb);
        std::cerr << "Asymmetric STL parity MAE: glb-ascii=" << maeGlbAscii
                  << " glb-bin=" << maeGlbBin
                  << " ascii-bin=" << maeAsciiBin
                  << " glb-mirrored=" << maeGlbMirrored << '\n';
        if (!Check(maeGlbMirrored >= 8.0,
                   "asymmetric coordinate fixture did not distinguish mirrored preview")) return 1;
        if (!Check(maeGlbAscii <= 2.0 && maeGlbBin <= 2.0 && maeAsciiBin <= 1.0,
                   "ASCII/Binary STL preview diverged from reference GLB LH orientation")) return 1;
        if (!Check(std::abs(glbBounds.left - asciiBounds.left) <= 2 &&
                   std::abs(glbBounds.right - asciiBounds.right) <= 2 &&
                   std::abs(glbBounds.left - binBounds.left) <= 2 &&
                   std::abs(glbBounds.right - binBounds.right) <= 2,
                   "STL rendered silhouette bounds diverged from reference GLB")) return 1;
    }
    // Ordinary mesh loading keeps source face metadata and returns a consumable surface.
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
        const fs::path gridObjPath = temp.root / L"worker-grid.obj";
        if (!Check(WriteText(gridObjPath, gridObj), "could not write ordinary worker grid OBJ fixture")) return 1;

        SurfaceReply gridFrame;
        const std::uint64_t gridGeneration = generation++;
        error.clear();
        if (!Check(client.LoadModel(gridObjPath.wstring(), gridGeneration, 320u, 240u, false, &gridFrame, error) &&
                   gridFrame.triangleCount == 200u && gridFrame.quadCount == 0u && gridFrame.ngonCount == 0u &&
                   OpenAndConsumeSharedSurface(gridFrame),
                   "ordinary grid preview must preserve source face counts and publish a fresh surface")) {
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
