#include <Windows.h>
#include <winioctl.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "ipc/model_worker_client_win.h"
#include "ipc/model_worker_protocol.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using fasticc::ipc::ErrorCode;
using fasticc::ipc::MessageHeader;
using fasticc::ipc::model3d::MessageType;
using fasticc::ipc::model3d::ModelWorkerClient;
using fasticc::ipc::model3d::SurfaceReply;

namespace {

bool Check(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

struct TempTree final {
    fs::path root;
    TempTree() {
        wchar_t tempPath[MAX_PATH]{};
        const DWORD count = GetTempPathW(MAX_PATH, tempPath);
        if (count == 0u || count >= MAX_PATH) return;
        root = fs::path(tempPath) /
            (L"QiewerModelWorkerTests_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
             std::to_wstring(GetTickCount64()));
        std::error_code ec;
        fs::create_directories(root, ec);
    }
    ~TempTree() {
        if (root.empty()) return;
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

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

bool OpenAndConsumeSharedSurface(const SurfaceReply& reply) {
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
    return SUCCEEDED(keyed->ReleaseSync(0u));
}

bool BuildFixtures(TempTree& temp, std::vector<fs::path>& models, fs::path& texturedObj, fs::path& badObj,
                   fs::path& hugeGltf) {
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

    models = {obj, fbx, gltf, glb};
    return true;
}

} // namespace

int wmain() {
    TempTree temp;
    std::vector<fs::path> models;
    fs::path texturedObj;
    fs::path badObj;
    fs::path hugeGltf;
    if (!Check(BuildFixtures(temp, models, texturedObj, badObj, hugeGltf), "failed to build model fixtures")) return 1;

    // Protocol fault injection stays at the contract boundary: malformed version,
    // oversized control payload, and unknown type must all be rejected before allocation.
    MessageHeader malformed{};
    malformed.type = fasticc::ipc::model3d::WireType(MessageType::LoadModel);
    malformed.generation = fasticc::GenerationTag(1u);
    malformed.version.major = fasticc::ipc::kProtocolMajor + 1u;
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::UnsupportedVersion,
               "protocol mismatch was not rejected")) return 1;
    malformed = {};
    malformed.type = fasticc::ipc::model3d::WireType(MessageType::LoadModel);
    malformed.generation = fasticc::GenerationTag(1u);
    malformed.payloadSize = fasticc::ipc::kMaxControlPayloadBytes + 1u;
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::OversizedControlPayload,
               "oversized protocol payload was not rejected")) return 1;
    malformed = {};
    malformed.type = static_cast<fasticc::ipc::MessageType>(0x7fffu);
    malformed.generation = fasticc::GenerationTag(1u);
    if (!Check(fasticc::ipc::model3d::ValidateHeader(malformed) == ErrorCode::InvalidMessageType,
               "unknown protocol message was not rejected")) return 1;

    ModelWorkerClient client;
    std::wstring error;
    std::uint64_t generation = 10u;

    // OBJ / FBX / glTF / GLB all traverse the actual worker PreviewCore loader.
    for (const auto& model : models) {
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
    SurfaceReply frame;
    error.clear();
    if (!Check(client.LoadModel(models.front().wstring(), generation++, 320u, 240u, false, &frame, error),
               "worker failed to publish shared model frame")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }
    if (!Check(fasticc::ipc::ValidateSurfaceDescriptor(frame.surface) == ErrorCode::None &&
               fasticc::ipc::ValidateLease(frame.lease) == ErrorCode::None && frame.transferredHandle,
               "worker returned invalid shared-surface lease")) return 1;
    if (!Check(OpenAndConsumeSharedSurface(frame), "host could not open/consume worker DXGI surface")) return 1;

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

    std::cout << "Qiewer model worker contract: PASS\n";
    return 0;
}
