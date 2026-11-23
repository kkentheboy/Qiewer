#pragma once

#include "shared_surface_win.h"

#ifdef _WIN32

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")

namespace fasticc::ipc::pipe {

enum class IoStatus : std::uint8_t {
    Ok = 0,
    Cancelled = 1,
    Timeout = 2,
    PeerExited = 3,
    Error = 4,
};

inline std::uint64_t MixPipeNonce(std::uint64_t value) noexcept {
    value += 0x9E3779B97F4A7C15ull;
    value = (value ^ (value >> 30u)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27u)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31u);
}

inline std::wstring MakeUniquePipeName(const wchar_t* role) {
    static std::atomic<std::uint64_t> counter{1u};
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    const std::uint64_t seq = counter.fetch_add(1u, std::memory_order_relaxed);
    const std::uint64_t seed =
        MixPipeNonce(static_cast<std::uint64_t>(qpc.QuadPart) ^
                     (static_cast<std::uint64_t>(GetTickCount64()) << 17u) ^
                     (seq * 0xD6E8FEB86659FD93ull) ^
                     static_cast<std::uint64_t>(GetCurrentProcessId()));
    wchar_t hex[32]{};
    swprintf_s(hex, L"%016llx", static_cast<unsigned long long>(seed));
    std::wstring name = L"\\\\.\\pipe\\QiewerIpc_";
    name += (role && *role) ? role : L"worker";
    name += L"_";
    name += std::to_wstring(static_cast<unsigned long long>(GetCurrentProcessId()));
    name += L"_";
    name += hex;
    return name;
}

class CurrentUserPipeSecurity final {
public:
    bool Initialize() {
        Reset();
        HANDLE tokenRaw = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tokenRaw)) {
            return false;
        }
        UniqueWinHandle token(tokenRaw);
        DWORD tokenInfoBytes = 0u;
        GetTokenInformation(token.Get(), TokenUser, nullptr, 0u, &tokenInfoBytes);
        if (tokenInfoBytes == 0u || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            return false;
        }
        tokenUserBuffer_.resize(tokenInfoBytes);
        if (!GetTokenInformation(token.Get(), TokenUser, tokenUserBuffer_.data(),
                                 tokenInfoBytes, &tokenInfoBytes)) {
            return false;
        }
        auto* tokenUser = reinterpret_cast<TOKEN_USER*>(tokenUserBuffer_.data());
        PSID userSid = tokenUser->User.Sid;
        if (!userSid || !IsValidSid(userSid)) {
            return false;
        }
        const DWORD sidLength = GetLengthSid(userSid);
        const DWORD aclSize = static_cast<DWORD>(sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + sidLength);
        aclBuffer_.assign(aclSize, std::byte{0});
        auto* acl = reinterpret_cast<PACL>(aclBuffer_.data());
        if (!InitializeAcl(acl, aclSize, ACL_REVISION)) {
            return false;
        }
        if (!AddAccessAllowedAce(acl, ACL_REVISION, GENERIC_READ | GENERIC_WRITE, userSid)) {
            return false;
        }
        if (!InitializeSecurityDescriptor(&descriptor_, SECURITY_DESCRIPTOR_REVISION)) {
            return false;
        }
        if (!SetSecurityDescriptorDacl(&descriptor_, TRUE, acl, FALSE)) {
            return false;
        }
        attributes_.nLength = sizeof(SECURITY_ATTRIBUTES);
        attributes_.lpSecurityDescriptor = &descriptor_;
        attributes_.bInheritHandle = FALSE;
        valid_ = true;
        return true;
    }

    SECURITY_ATTRIBUTES* Attributes() noexcept {
        return valid_ ? &attributes_ : nullptr;
    }

private:
    void Reset() noexcept {
        valid_ = false;
        descriptor_ = {};
        attributes_ = {};
        tokenUserBuffer_.clear();
        aclBuffer_.clear();
    }

    bool valid_ = false;
    SECURITY_DESCRIPTOR descriptor_{};
    SECURITY_ATTRIBUTES attributes_{};
    std::vector<std::byte> tokenUserBuffer_;
    std::vector<std::byte> aclBuffer_;
};

inline bool CreateServerPipe(
    const std::wstring& pipeName,
    UniqueWinHandle& outPipe,
    DWORD bufferSize = 65536u,
    DWORD* lastError = nullptr) {
    outPipe.Reset();
    CurrentUserPipeSecurity security;
    if (!security.Initialize()) {
        if (lastError) *lastError = GetLastError();
        return false;
    }
    const HANDLE handle = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1u,
        bufferSize,
        bufferSize,
        0u,
        security.Attributes());
    if (handle == INVALID_HANDLE_VALUE) {
        if (lastError) *lastError = GetLastError();
        return false;
    }
    outPipe.Reset(handle);
    return true;
}

inline bool ConnectClientPipe(
    const std::wstring& pipeName,
    UniqueWinHandle& outPipe,
    DWORD timeoutMs = 5000u,
    DWORD* lastError = nullptr) {
    outPipe.Reset();
    const ULONGLONG startedAt = GetTickCount64();
    for (;;) {
        const HANDLE handle = CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0u,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
            nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            outPipe.Reset(handle);
            return true;
        }
        const DWORD code = GetLastError();
        const ULONGLONG elapsed = GetTickCount64() - startedAt;
        if (elapsed >= timeoutMs) {
            if (lastError) *lastError = code;
            return false;
        }
        if (code == ERROR_PIPE_BUSY) {
            const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(timeoutMs - elapsed, 50u));
            WaitNamedPipeW(pipeName.c_str(), std::max<DWORD>(1u, remaining));
            continue;
        }
        if (code == ERROR_FILE_NOT_FOUND) {
            Sleep(5u);
            continue;
        }
        if (lastError) *lastError = code;
        return false;
    }
}

inline bool StartServerConnect(
    HANDLE pipe,
    OVERLAPPED& overlapped,
    bool& pending,
    DWORD* lastError = nullptr) noexcept {
    pending = false;
    if (ConnectNamedPipe(pipe, &overlapped) != FALSE) {
        return true;
    }
    const DWORD code = GetLastError();
    if (code == ERROR_PIPE_CONNECTED) {
        return true;
    }
    if (code == ERROR_IO_PENDING) {
        pending = true;
        return true;
    }
    if (lastError) *lastError = code;
    return false;
}

inline void CancelAndDrainOverlapped(HANDLE pipe, OVERLAPPED& overlapped) noexcept {
    CancelIoEx(pipe, &overlapped);
    DWORD ignored = 0u;
    GetOverlappedResult(pipe, &overlapped, &ignored, TRUE);
}

inline IoStatus WaitOverlappedOperation(
    HANDLE pipe,
    OVERLAPPED& overlapped,
    DWORD& transferred,
    DWORD timeoutMs,
    HANDLE processHandle,
    HANDLE cancelEvent,
    const std::function<bool()>& shouldCancel,
    DWORD* lastError = nullptr) {
    transferred = 0u;
    const bool infinite = (timeoutMs == INFINITE);
    const ULONGLONG startedAt = GetTickCount64();

    HANDLE waitHandles[3]{};
    DWORD handleCount = 0u;
    const DWORD ioIndex = handleCount++;
    waitHandles[ioIndex] = overlapped.hEvent;
    DWORD cancelIndex = std::numeric_limits<DWORD>::max();
    if (cancelEvent != nullptr) {
        cancelIndex = handleCount++;
        waitHandles[cancelIndex] = cancelEvent;
    }
    DWORD processIndex = std::numeric_limits<DWORD>::max();
    if (processHandle != nullptr) {
        processIndex = handleCount++;
        waitHandles[processIndex] = processHandle;
    }

    for (;;) {
        if (shouldCancel && shouldCancel()) {
            CancelAndDrainOverlapped(pipe, overlapped);
            return IoStatus::Cancelled;
        }
        DWORD slice = INFINITE;
        if (!infinite) {
            const ULONGLONG elapsed = GetTickCount64() - startedAt;
            if (elapsed >= timeoutMs) {
                CancelAndDrainOverlapped(pipe, overlapped);
                return IoStatus::Timeout;
            }
            slice = static_cast<DWORD>(timeoutMs - elapsed);
        }
        if (shouldCancel) {
            constexpr DWORD kProbeSliceMs = 8u;
            slice = (slice == INFINITE) ? kProbeSliceMs : std::min<DWORD>(slice, kProbeSliceMs);
        }

        const DWORD wait = WaitForMultipleObjects(handleCount, waitHandles, FALSE, slice);
        if (wait == WAIT_OBJECT_0 + ioIndex) {
            if (!GetOverlappedResult(pipe, &overlapped, &transferred, FALSE)) {
                if (lastError) *lastError = GetLastError();
                return IoStatus::Error;
            }
            return IoStatus::Ok;
        }
        if (cancelIndex != std::numeric_limits<DWORD>::max() &&
            wait == WAIT_OBJECT_0 + cancelIndex) {
            CancelAndDrainOverlapped(pipe, overlapped);
            return IoStatus::Cancelled;
        }
        if (processIndex != std::numeric_limits<DWORD>::max() &&
            wait == WAIT_OBJECT_0 + processIndex) {
            CancelAndDrainOverlapped(pipe, overlapped);
            return IoStatus::PeerExited;
        }
        if (wait == WAIT_TIMEOUT) {
            if (shouldCancel && shouldCancel()) {
                CancelAndDrainOverlapped(pipe, overlapped);
                return IoStatus::Cancelled;
            }
            if (!infinite && (GetTickCount64() - startedAt) >= timeoutMs) {
                CancelAndDrainOverlapped(pipe, overlapped);
                return IoStatus::Timeout;
            }
            continue;
        }
        if (lastError) *lastError = GetLastError();
        CancelAndDrainOverlapped(pipe, overlapped);
        return IoStatus::Error;
    }
}

inline IoStatus WaitServerConnect(
    HANDLE pipe,
    OVERLAPPED& overlapped,
    DWORD timeoutMs,
    HANDLE processHandle = nullptr,
    HANDLE cancelEvent = nullptr,
    const std::function<bool()>& shouldCancel = {},
    DWORD* lastError = nullptr) {
    DWORD transferred = 0u;
    return WaitOverlappedOperation(
        pipe, overlapped, transferred, timeoutMs, processHandle, cancelEvent, shouldCancel, lastError);
}

inline IoStatus ReadExactOverlapped(
    HANDLE pipe,
    void* data,
    DWORD bytes,
    DWORD timeoutMs,
    HANDLE processHandle = nullptr,
    HANDLE cancelEvent = nullptr,
    const std::function<bool()>& shouldCancel = {},
    DWORD* lastError = nullptr) {
    if (bytes == 0u) return IoStatus::Ok;
    if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0u) == WAIT_OBJECT_0) {
        return IoStatus::Cancelled;
    }
    if (shouldCancel && shouldCancel()) {
        return IoStatus::Cancelled;
    }
    UniqueWinHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) {
        if (lastError) *lastError = GetLastError();
        return IoStatus::Error;
    }

    auto* cursor = static_cast<std::byte*>(data);
    DWORD remaining = bytes;
    const bool infinite = (timeoutMs == INFINITE);
    const ULONGLONG startedAt = GetTickCount64();

    while (remaining != 0u) {
        if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0u) == WAIT_OBJECT_0) {
            return IoStatus::Cancelled;
        }
        if (shouldCancel && shouldCancel()) {
            return IoStatus::Cancelled;
        }
        DWORD chunkTimeout = INFINITE;
        if (!infinite) {
            const ULONGLONG elapsed = GetTickCount64() - startedAt;
            if (elapsed >= timeoutMs) return IoStatus::Timeout;
            chunkTimeout = static_cast<DWORD>(timeoutMs - elapsed);
        }

        ResetEvent(event.Get());
        OVERLAPPED overlapped{};
        overlapped.hEvent = event.Get();
        DWORD readBytes = 0u;
        const BOOL ok = ReadFile(pipe, cursor, remaining, &readBytes, &overlapped);
        if (!ok) {
            const DWORD code = GetLastError();
            if (code == ERROR_IO_PENDING) {
                const IoStatus waitStatus = WaitOverlappedOperation(
                    pipe, overlapped, readBytes, chunkTimeout,
                    processHandle, cancelEvent, shouldCancel, lastError);
                if (waitStatus != IoStatus::Ok) return waitStatus;
            } else {
                if (lastError) *lastError = code;
                return IoStatus::Error;
            }
        }
        if (readBytes == 0u) {
            if (lastError) *lastError = ERROR_BROKEN_PIPE;
            return IoStatus::Error;
        }
        cursor += readBytes;
        remaining -= readBytes;
    }
    return IoStatus::Ok;
}

inline IoStatus WriteExactOverlapped(
    HANDLE pipe,
    const void* data,
    DWORD bytes,
    DWORD timeoutMs,
    HANDLE processHandle = nullptr,
    HANDLE cancelEvent = nullptr,
    const std::function<bool()>& shouldCancel = {},
    DWORD* lastError = nullptr) {
    if (bytes == 0u) return IoStatus::Ok;
    if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0u) == WAIT_OBJECT_0) {
        return IoStatus::Cancelled;
    }
    if (shouldCancel && shouldCancel()) {
        return IoStatus::Cancelled;
    }
    UniqueWinHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) {
        if (lastError) *lastError = GetLastError();
        return IoStatus::Error;
    }

    const auto* cursor = static_cast<const std::byte*>(data);
    DWORD remaining = bytes;
    const bool infinite = (timeoutMs == INFINITE);
    const ULONGLONG startedAt = GetTickCount64();

    while (remaining != 0u) {
        if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0u) == WAIT_OBJECT_0) {
            return IoStatus::Cancelled;
        }
        if (shouldCancel && shouldCancel()) {
            return IoStatus::Cancelled;
        }
        DWORD chunkTimeout = INFINITE;
        if (!infinite) {
            const ULONGLONG elapsed = GetTickCount64() - startedAt;
            if (elapsed >= timeoutMs) return IoStatus::Timeout;
            chunkTimeout = static_cast<DWORD>(timeoutMs - elapsed);
        }

        ResetEvent(event.Get());
        OVERLAPPED overlapped{};
        overlapped.hEvent = event.Get();
        DWORD writtenBytes = 0u;
        const BOOL ok = WriteFile(pipe, cursor, remaining, &writtenBytes, &overlapped);
        if (!ok) {
            const DWORD code = GetLastError();
            if (code == ERROR_IO_PENDING) {
                const IoStatus waitStatus = WaitOverlappedOperation(
                    pipe, overlapped, writtenBytes, chunkTimeout,
                    processHandle, cancelEvent, shouldCancel, lastError);
                if (waitStatus != IoStatus::Ok) return waitStatus;
            } else {
                if (lastError) *lastError = code;
                return IoStatus::Error;
            }
        }
        if (writtenBytes == 0u) {
            if (lastError) *lastError = ERROR_BROKEN_PIPE;
            return IoStatus::Error;
        }
        cursor += writtenBytes;
        remaining -= writtenBytes;
    }
    return IoStatus::Ok;
}

} // namespace fasticc::ipc::pipe

#endif // _WIN32
