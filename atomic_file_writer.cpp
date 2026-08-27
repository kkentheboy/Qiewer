#include "atomic_file_writer.h"

#include <algorithm>
#include <atomic>

namespace fasticc {

namespace {

std::wstring MakeAtomicTemporaryPath(const std::wstring& path) {
    static std::atomic<std::uint64_t> sequence{0u};
    return path + L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetCurrentThreadId()) + L"." + std::to_wstring(GetTickCount64()) + L"." +
        std::to_wstring(sequence.fetch_add(1u, std::memory_order_relaxed));
}

} // namespace

bool WriteFileBytes(
    const std::wstring& path,
    const void* data,
    std::size_t size,
    DWORD shareMode,
    DWORD fileAttributes,
    bool flushFileBuffers) noexcept {
    if (path.empty() || (!data && size != 0u)) return false;
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_WRITE, shareMode, nullptr, CREATE_ALWAYS,
        fileAttributes, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::size_t offset = 0u;
    bool ok = true;
    while (offset < size) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(
            size - offset, 16u * 1024u * 1024u));
        DWORD written = 0u;
        if (!WriteFile(file, bytes + offset, chunk, &written, nullptr) || written != chunk) {
            ok = false;
            break;
        }
        offset += written;
    }
    if (ok && flushFileBuffers) ok = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool WriteFileAtomically(
    const std::wstring& path,
    const void* data,
    std::size_t size,
    const AtomicWriteOptions& options) noexcept {
    if (path.empty()) return false;
    const std::wstring temporary = MakeAtomicTemporaryPath(path);
    DeleteFileW(temporary.c_str());
    if (!WriteFileBytes(
            temporary, data, size, options.shareMode,
            options.fileAttributes, options.flushFileBuffers)) {
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), options.moveFlags)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

} // namespace fasticc
