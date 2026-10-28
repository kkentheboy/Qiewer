#include "async_lifecycle.h"
#include "ipc/process_contract.h"
#include "ipc/shared_surface_win.h"
#include "resource_budget.h"
#include "ui_async_gate.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>

#ifdef _WIN32
#include <vector>
#endif

namespace {

struct FakeOwner {
    bool closing = false;
    bool windowAlive = true;
    int closingCalls = 0;
    int aliveCalls = 0;

    void SetClosing(bool value) {
        closing = value;
        ++closingCalls;
    }
    void SetWindowAlive(bool value) {
        windowAlive = value;
        ++aliveCalls;
    }
};

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void TestExistingAsyncLifecycle() {
    FakeOwner one;
    std::array<FakeOwner, 2> lanes{};
    fasticc::UiAsyncGate realGate;
    const auto ticket = realGate.Begin(L"source");

    fasticc::CloseAsyncOwners(one, lanes, realGate);

    Check(one.closing && !one.windowAlive, "single owner must close");
    Check(one.closingCalls == 1 && one.aliveCalls == 1, "single owner called exactly once");
    for (const auto& lane : lanes) {
        Check(lane.closing && !lane.windowAlive, "array lane must close");
        Check(lane.closingCalls == 1 && lane.aliveCalls == 1, "array lane called exactly once");
    }
    Check(!realGate.CanCommit(ticket), "real async gate ticket must be invalid after shutdown");
}

void TestIpcWireContract() {
    using namespace fasticc::ipc;

    MessageHeader header{};
    header.type = MessageType::Hello;
    header.requestId = 17u;
    header.generation = fasticc::GenerationTag(12u);
    Check(ValidateHeader(header) == ErrorCode::None, "valid IPC header rejected");

    MessageHeader badVersion = header;
    badVersion.version.major = static_cast<std::uint16_t>(kProtocolMajor + 1u);
    Check(ValidateHeader(badVersion) == ErrorCode::UnsupportedVersion, "protocol mismatch must fail");

    MessageHeader oversized = header;
    oversized.payloadSize = kMaxControlPayloadBytes + 1u;
    Check(ValidateHeader(oversized) == ErrorCode::OversizedControlPayload, "oversized control payload must fail");

    MessageHeader badType = header;
    badType.type = static_cast<MessageType>(0xffffu);
    Check(ValidateHeader(badType) == ErrorCode::InvalidMessageType, "unknown message type must fail");

    Check(ValidateArrayCount(4u, 8u, 32u) == ErrorCode::None, "valid IPC array count rejected");
    Check(
        ValidateArrayCount(0xffffffffu, 0xffffffffu, 0u) == ErrorCode::InvalidCount,
        "overflowing IPC count must fail");
    Check(ValidateArrayCount(2u, 8u, 15u) == ErrorCode::InvalidCount, "count/payload mismatch must fail");

    const std::uint32_t magic = kProtocolMagic;
    std::uint8_t magicBytes[sizeof(magic)]{};
    std::memcpy(magicBytes, &magic, sizeof(magic));
    Check(
        magicBytes[0] == static_cast<std::uint8_t>('Q') &&
            magicBytes[1] == static_cast<std::uint8_t>('I') &&
            magicBytes[2] == static_cast<std::uint8_t>('P') &&
            magicBytes[3] == static_cast<std::uint8_t>('C'),
        "IPC wire contract requires Windows little-endian QIPC magic");

    SurfaceDescriptor surface{};
    surface.width = 1024u;
    surface.height = 512u;
    surface.rowStrideBytes = 4096u;
    surface.byteSize = static_cast<std::uint64_t>(surface.rowStrideBytes) * surface.height;
    surface.pixelFormat = WirePixelFormat::Bgra8Unorm;
    surface.transport = SurfaceTransport::CpuSharedMemory;
    surface.handleType = HandleType::Win32FileMapping;
    Check(ValidateSurfaceDescriptor(surface) == ErrorCode::None, "valid CPU shared surface rejected");

    SurfaceDescriptor badStride = surface;
    badStride.rowStrideBytes = 1024u;
    Check(ValidateSurfaceDescriptor(badStride) == ErrorCode::InvalidSurfaceStride, "undersized row stride must fail");

    SurfaceDescriptor badBytes = surface;
    badBytes.byteSize = surface.byteSize - 1u;
    Check(
        ValidateSurfaceDescriptor(badBytes) == ErrorCode::SurfaceByteRangeOverflow,
        "undersized surface byte range must fail");

    SurfaceDescriptor badHandle = surface;
    badHandle.handleType = HandleType::DxgiNtHandle;
    Check(ValidateSurfaceDescriptor(badHandle) == ErrorCode::InvalidHandleType, "transport/handle mismatch must fail");

    SurfaceDescriptor badFormat = surface;
    badFormat.pixelFormat = static_cast<WirePixelFormat>(0xffu);
    Check(ValidateSurfaceDescriptor(badFormat) == ErrorCode::InvalidPixelFormat, "unknown pixel format must fail");

    RectI32 rect{4, 8, 100u, 120u};
    Check(ValidateRect(rect, surface) == ErrorCode::None, "valid shared-surface rect rejected");
    RectI32 outOfRange{1000, 0, 100u, 8u};
    Check(ValidateRect(outOfRange, surface) == ErrorCode::InvalidRect, "out-of-range rect must fail");
    RectI32 negative{-1, 0, 1u, 1u};
    Check(ValidateRect(negative, surface) == ErrorCode::InvalidRect, "negative rect must fail");

    ResourceLease lease{};
    lease.resourceId = 1u;
    lease.leaseId = 2u;
    lease.byteSize = surface.byteSize;
    lease.handleValue = 3u;
    lease.handleType = HandleType::Win32FileMapping;
    Check(ValidateLease(lease) == ErrorCode::None, "valid resource lease rejected");
    lease.resourceId = 0u;
    Check(ValidateLease(lease) == ErrorCode::InvalidLease, "zero resource id must fail");

    Check(
        CanCommit(fasticc::GenerationTag(9u), fasticc::GenerationTag(9u)),
        "current generation must be eligible to commit");
    Check(
        !CanCommit(fasticc::GenerationTag(8u), fasticc::GenerationTag(9u)),
        "stale generation must never commit");
    Check(
        !CanCommit(fasticc::GenerationTag(), fasticc::GenerationTag()),
        "zero generation must never become commit authority");

    SurfaceDescriptor largeSurface{};
    largeSurface.width = 32768u;
    largeSurface.height = 32768u;
    largeSurface.rowStrideBytes = 32768u * 4u;
    largeSurface.byteSize =
        static_cast<std::uint64_t>(largeSurface.rowStrideBytes) * largeSurface.height;
    largeSurface.pixelFormat = WirePixelFormat::Bgra8Unorm;
    largeSurface.transport = SurfaceTransport::CpuSharedMemory;
    largeSurface.handleType = HandleType::Win32FileMapping;
    Check(largeSurface.byteSize > kMaxControlPayloadBytes, "large-surface proof is not actually large");
    Check(ValidateSurfaceDescriptor(largeSurface) == ErrorCode::None, "large shared-surface descriptor rejected");
    Check(header.payloadSize == 0u, "large pixels must not enter ordinary IPC payload");
}

void TestResourceBudgetRegistrationProof() {
    std::size_t sharedSurfaceBytes = 4096u;
    fasticc::ResourceBudgetCoordinator coordinator;
    fasticc::ResourceBudgetOwnerRegistration registration{};
    registration.name = "PR11 IPC shared-surface proof";
    registration.softQuotaBytes = sharedSurfaceBytes * 2u;
    registration.usageBytes = [&sharedSurfaceBytes]() { return sharedSurfaceBytes; };
    registration.reclaim = [](const fasticc::ResourcePressure&) {};
    const auto ownerId = coordinator.RegisterOwner(std::move(registration));
    Check(coordinator.UnregisterOwner(ownerId), "shared-surface proof owner must unregister cleanly");
}

#ifdef _WIN32

constexpr std::uint32_t kProbeMagic = 0x31525051u;
constexpr DWORD kWorkerCrashExitCode = 197u;
constexpr DWORD kHostCrashExitCode = 198u;
constexpr std::uint64_t kProbeSurfaceBytes = 8u * 8u * 4u;

struct SharedProbePayload final {
    std::uint32_t magic = kProbeMagic;
    std::uint32_t ack = 0u;
    std::uint64_t generation = 41u;
    std::uint64_t checksum = 0x1122334455667788ull;
};

struct ChildProcess final {
    fasticc::ipc::UniqueWinHandle process{};
    fasticc::ipc::UniqueWinHandle thread{};
};

std::wstring ModulePath() {
    std::wstring path(32768u, L'\0');
    const DWORD copied = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    Check(copied != 0u && copied < path.size(), "GetModuleFileNameW failed");
    path.resize(copied);
    return path;
}

std::wstring AsWide(const std::string& value) {
    return std::wstring(value.begin(), value.end());
}

ChildProcess SpawnSelfWithInheritedHandle(
    const std::string& mode,
    HANDLE inheritedHandle,
    const std::string& extraArgument = {}) {
    SIZE_T attributeBytes = 0u;
    InitializeProcThreadAttributeList(nullptr, 1u, 0u, &attributeBytes);
    Check(attributeBytes != 0u, "attribute-list sizing failed");

    std::vector<std::uint8_t> attributes(attributeBytes);
    auto* attributeList =
        reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    Check(
        InitializeProcThreadAttributeList(attributeList, 1u, 0u, &attributeBytes) != FALSE,
        "attribute-list initialization failed");

    HANDLE handleList[1]{inheritedHandle};
    const BOOL updated = UpdateProcThreadAttribute(
        attributeList,
        0u,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        handleList,
        sizeof(handleList),
        nullptr,
        nullptr);
    Check(updated != FALSE, "explicit inherited-handle list failed");

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = attributeList;

    const std::wstring executable = ModulePath();
    std::wstring commandLine =
        L"\"" + executable + L"\" " + AsWide(mode) + L" " +
        std::to_wstring(reinterpret_cast<std::uintptr_t>(inheritedHandle));
    if (!extraArgument.empty()) {
        commandLine += L" ";
        commandLine += AsWide(extraArgument);
    }
    std::vector<wchar_t> writableCommand(commandLine.begin(), commandLine.end());
    writableCommand.push_back(L'\0');

    PROCESS_INFORMATION processInfo{};
    const BOOL created = CreateProcessW(
        executable.c_str(),
        writableCommand.data(),
        nullptr,
        nullptr,
        TRUE,
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &startup.StartupInfo,
        &processInfo);
    DeleteProcThreadAttributeList(attributeList);
    Check(created != FALSE, "cross-process IPC proof worker failed to start");

    ChildProcess child{};
    child.process.Reset(processInfo.hProcess);
    child.thread.Reset(processInfo.hThread);
    return child;
}

DWORD WaitChild(ChildProcess& child) {
    Check(WaitForSingleObject(child.process.Get(), 10000u) == WAIT_OBJECT_0, "IPC proof child timed out");
    DWORD exitCode = STILL_ACTIVE;
    Check(GetExitCodeProcess(child.process.Get(), &exitCode) != FALSE, "GetExitCodeProcess failed");
    return exitCode;
}

DWORD CurrentProcessHandleCount() {
    DWORD count = 0u;
    Check(GetProcessHandleCount(GetCurrentProcess(), &count) != FALSE, "GetProcessHandleCount failed");
    return count;
}

HANDLE ParseHandleArgument(const char* text) {
    if (text == nullptr || *text == '\0') {
        return nullptr;
    }
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        return nullptr;
    }
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
}

int RunCpuWorker(int argc, char** argv, bool crash) {
    if (argc < 3) {
        return 20;
    }
    HANDLE mapping = ParseHandleArgument(argv[2]);
    auto surface = fasticc::ipc::CpuSharedSurface::OpenInherited(mapping, sizeof(SharedProbePayload));
    if (!surface.IsValid()) {
        return 21;
    }
    auto* payload = static_cast<SharedProbePayload*>(surface.Data());
    if (payload->magic != kProbeMagic ||
        payload->generation != 41u ||
        payload->checksum != 0x1122334455667788ull) {
        return 22;
    }
    if (crash) {
        TerminateProcess(GetCurrentProcess(), kWorkerCrashExitCode);
        return 23;
    }
    payload->ack = 0xa5a55a5au;
    return 0;
}

int RunHostCrashWorker(int argc, char** argv) {
    if (argc < 4) {
        return 30;
    }
    HANDLE readyEvent = ParseHandleArgument(argv[2]);
    if (readyEvent == nullptr) {
        return 31;
    }
    const std::wstring mappingName = AsWide(argv[3]);
    HANDLE mapping = CreateFileMappingW(
        INVALID_HANDLE_VALUE,
        nullptr,
        PAGE_READWRITE,
        0u,
        4096u,
        mappingName.c_str());
    if (mapping == nullptr) {
        return 32;
    }
    if (SetEvent(readyEvent) == FALSE) {
        return 33;
    }
    TerminateProcess(GetCurrentProcess(), kHostCrashExitCode);
    return 34;
}

void RunCpuSharedSurfaceRound(std::uint64_t leaseId) {
    auto surface = fasticc::ipc::CpuSharedSurface::Create(kProbeSurfaceBytes, true);
    Check(surface.IsValid(), "CPU shared surface creation failed");
    auto* payload = static_cast<SharedProbePayload*>(surface.Data());
    *payload = SharedProbePayload{};

    const auto descriptor = surface.Descriptor(
        8u,
        8u,
        32u,
        fasticc::ipc::WirePixelFormat::Bgra8Unorm);
    Check(
        fasticc::ipc::ValidateSurfaceDescriptor(descriptor) == fasticc::ipc::ErrorCode::None,
        "CPU shared surface descriptor failed validation");
    Check(
        fasticc::ipc::ValidateLease(surface.Lease(1u, leaseId)) == fasticc::ipc::ErrorCode::None,
        "CPU shared surface lease failed validation");

    auto child = SpawnSelfWithInheritedHandle("--ipc-cpu-worker", surface.MappingHandle());
    Check(WaitChild(child) == 0u, "CPU shared-surface worker failed");
    Check(payload->ack == 0xa5a55a5au, "CPU shared-surface worker did not write through mapping");
}

void RunCpuCrashRound() {
    auto surface = fasticc::ipc::CpuSharedSurface::Create(sizeof(SharedProbePayload), true);
    Check(surface.IsValid(), "worker-crash surface creation failed");
    *static_cast<SharedProbePayload*>(surface.Data()) = SharedProbePayload{};
    auto child = SpawnSelfWithInheritedHandle("--ipc-cpu-worker-crash", surface.MappingHandle());
    Check(WaitChild(child) == kWorkerCrashExitCode, "worker crash cleanup proof exit code mismatch");
}

void TestOpenInheritedOwnership() {
    using fasticc::ipc::CpuSharedSurface;
    using fasticc::ipc::UniqueWinHandle;
    const DWORD handlesBefore = CurrentProcessHandleCount();
    {
        auto original = CpuSharedSurface::Create(4096u, false);
        Check(original.IsValid(), "ownership source mapping creation failed");
        HANDLE duplicate = nullptr;
        Check(DuplicateHandle(GetCurrentProcess(), original.MappingHandle(),
            GetCurrentProcess(), &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS) != FALSE,
            "ownership mapping duplication failed");
        UniqueWinHandle caller(duplicate);
        {
            auto opened = CpuSharedSurface::OpenInherited(caller.Get(), 4096u);
            Check(opened.IsValid(), "successful inherited mapping must open");
            Check(opened.MappingHandle() == caller.Get(), "success must adopt the supplied handle");
            caller.Release(); // Production PdfWorkerClient transfers only after success.
            *static_cast<unsigned char*>(opened.Data()) = 0x5a;
            Check(*static_cast<const unsigned char*>(original.Data()) == 0x5a,
                "adopted mapping must retain shared contents");
            auto moved = std::move(opened);
            Check(!opened.IsValid() && moved.IsValid(), "move must transfer sole mapping ownership");
            moved.Reset();
            moved.Reset();
            DWORD flags = 0;
            Check(!GetHandleInformation(duplicate, &flags) && GetLastError() == ERROR_INVALID_HANDLE,
                "adopted handle must close exactly at owner reset");
        }
        Check(original.IsValid(), "closing duplicate must retain original mapping");
        {
            UniqueWinHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            Check(static_cast<bool>(event), "failure ownership event creation failed");
            const DWORD withEvent = CurrentProcessHandleCount();
            auto invalid = CpuSharedSurface::OpenInherited(event.Get(), 4096u);
            Check(!invalid.IsValid(), "non-mapping handle must fail MapViewOfFile");
            DWORD flags = 0;
            Check(GetHandleInformation(event.Get(), &flags) != FALSE && SetEvent(event.Get()),
                "mapping failure must leave caller's handle usable");
            Check(CurrentProcessHandleCount() == withEvent, "failed mapping must not leak handles");
        }
        auto invalidSize = CpuSharedSurface::OpenInherited(original.MappingHandle(), 0u);
        Check(!invalidSize.IsValid(), "zero-sized inherited mapping must fail");
        DWORD flags = 0;
        Check(GetHandleInformation(original.MappingHandle(), &flags) != FALSE,
            "argument rejection must not consume caller's mapping");
    }
    Check(CurrentProcessHandleCount() == handlesBefore, "ownership success/failure paths leaked handles");
}

void TestCpuCrossProcessAndCrashCleanup() {
    const DWORD surfaceHandlesBefore = CurrentProcessHandleCount();
    {
        auto surface = fasticc::ipc::CpuSharedSurface::Create(kProbeSurfaceBytes, true);
        Check(surface.IsValid(), "CPU shared surface lifecycle proof creation failed");
    }
    Check(
        CurrentProcessHandleCount() == surfaceHandlesBefore,
        "CPU shared surface create/destroy leaked host handles");

    // CreateProcessW and the child-launch runtime can establish process-global Windows
    // infrastructure on first use. Warm both normal and crash paths before taking the
    // repeated-load baseline; all explicit mapping/process/thread handles are already RAII.
    RunCpuSharedSurfaceRound(1u);
    RunCpuCrashRound();

    const DWORD handlesBefore = CurrentProcessHandleCount();
    for (int iteration = 0; iteration < 16; ++iteration) {
        RunCpuSharedSurfaceRound(static_cast<std::uint64_t>(iteration + 2));
        Check(
            CurrentProcessHandleCount() == handlesBefore,
            "repeated cross-process shared-surface proof leaked host handles");
    }

    RunCpuCrashRound();
    Check(
        CurrentProcessHandleCount() == handlesBefore,
        "worker crash cleanup proof leaked host handles");
}

void TestHostCrashCleanup() {
    SECURITY_ATTRIBUTES security{};
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    fasticc::ipc::UniqueWinHandle readyEvent(CreateEventW(&security, TRUE, FALSE, nullptr));
    Check(static_cast<bool>(readyEvent), "host-crash ready event creation failed");

    const std::string mappingName =
        "Local\\QiewerPr11HostCrash_" + std::to_string(GetCurrentProcessId());
    auto child = SpawnSelfWithInheritedHandle("--ipc-host-crash", readyEvent.Get(), mappingName);
    Check(WaitForSingleObject(readyEvent.Get(), 10000u) == WAIT_OBJECT_0, "host-crash worker never became ready");
    Check(WaitChild(child) == kHostCrashExitCode, "host-crash proof exit code mismatch");

    const std::wstring wideName = AsWide(mappingName);
    HANDLE staleMapping = OpenFileMappingW(FILE_MAP_READ, FALSE, wideName.c_str());
    if (staleMapping != nullptr) {
        CloseHandle(staleMapping);
    }
    Check(staleMapping == nullptr, "host crash left named shared-surface resource alive");
}

void TestDxgiSharedHandleProof() {
    Check(fasticc::ipc::RunDxgiSharedNtHandleProof(), "DXGI NT shared-handle proof failed");
}

#endif  // _WIN32

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    if (argc >= 2 && std::strcmp(argv[1], "--ipc-cpu-worker") == 0) {
        return RunCpuWorker(argc, argv, false);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--ipc-cpu-worker-crash") == 0) {
        return RunCpuWorker(argc, argv, true);
    }
    if (argc >= 2 && std::strcmp(argv[1], "--ipc-host-crash") == 0) {
        return RunHostCrashWorker(argc, argv);
    }
#else
    (void)argc;
    (void)argv;
#endif

    TestExistingAsyncLifecycle();
    TestIpcWireContract();
    TestResourceBudgetRegistrationProof();

#ifdef _WIN32
    TestOpenInheritedOwnership();
    TestCpuCrossProcessAndCrashCleanup();
    TestHostCrashCleanup();
    TestDxgiSharedHandleProof();
#endif

    std::cout << "PASS: async lifecycle + PR11 IPC/shared-surface proof\n";
    return 0;
}
