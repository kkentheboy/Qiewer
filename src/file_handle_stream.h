#pragma once
#include <windows.h>
#include <objidl.h>
#include <atomic>
#include <algorithm>
#include <cstring>
#include <limits>
#include <streambuf>

namespace fasticc {
// Non-owning std::streambuf over the exact CREATE_NEW input handle.  The
// caller owns and positions the handle; this adapter never reopens or closes
// its pathname.
class FileHandleInputStreamBuf final : public std::streambuf {
public:
    explicit FileHandleInputStreamBuf(HANDLE file) noexcept : file_(file) {
        setg(buffer_, buffer_, buffer_);
    }

    bool valid() const noexcept {
        return file_ != nullptr && file_ != INVALID_HANDLE_VALUE;
    }

protected:
    int_type underflow() override {
        if (gptr() < egptr()) return traits_type::to_int_type(*gptr());
        if (!valid()) return traits_type::eof();
        DWORD actual = 0u;
        if (!ReadFile(file_, buffer_, static_cast<DWORD>(sizeof(buffer_)), &actual, nullptr) ||
            actual == 0u) {
            setg(buffer_, buffer_, buffer_);
            return traits_type::eof();
        }
        setg(buffer_, buffer_, buffer_ + actual);
        return traits_type::to_int_type(*gptr());
    }

    std::streamsize xsgetn(char* destination, std::streamsize count) override {
        if (!destination || count <= 0 || !valid()) return 0;
        std::streamsize total = 0;
        while (total < count) {
            const std::streamsize buffered =
                static_cast<std::streamsize>(egptr() - gptr());
            if (buffered > 0) {
                const std::streamsize copied = (std::min)(buffered, count - total);
                std::memcpy(destination + total, gptr(), static_cast<std::size_t>(copied));
                gbump(static_cast<int>(copied));
                total += copied;
                continue;
            }

            const std::streamsize remaining = count - total;
            const DWORD request = static_cast<DWORD>((std::min)(
                remaining, static_cast<std::streamsize>((std::numeric_limits<DWORD>::max)())));
            DWORD actual = 0u;
            if (!ReadFile(file_, destination + total, request, &actual, nullptr) ||
                actual == 0u) {
                break;
            }
            total += static_cast<std::streamsize>(actual);
        }
        return total;
    }

    pos_type seekoff(
        off_type offset,
        std::ios_base::seekdir direction,
        std::ios_base::openmode mode = std::ios_base::in) override {
        if (!valid() || (mode & std::ios_base::in) == 0) return pos_type(off_type(-1));
        LARGE_INTEGER move{};
        move.QuadPart = static_cast<LONGLONG>(offset);
        DWORD method = FILE_BEGIN;
        if (direction == std::ios_base::cur) {
            move.QuadPart -= static_cast<LONGLONG>(egptr() - gptr());
            method = FILE_CURRENT;
        } else if (direction == std::ios_base::end) {
            method = FILE_END;
        } else if (direction != std::ios_base::beg) {
            return pos_type(off_type(-1));
        }
        LARGE_INTEGER position{};
        if (!SetFilePointerEx(file_, move, &position, method)) {
            return pos_type(off_type(-1));
        }
        setg(buffer_, buffer_, buffer_);
        return pos_type(position.QuadPart);
    }

    pos_type seekpos(
        pos_type position,
        std::ios_base::openmode mode = std::ios_base::in) override {
        if (!valid() || (mode & std::ios_base::in) == 0) return pos_type(off_type(-1));
        LARGE_INTEGER move{};
        move.QuadPart = static_cast<LONGLONG>(position);
        LARGE_INTEGER actual{};
        if (!SetFilePointerEx(file_, move, &actual, FILE_BEGIN)) {
            return pos_type(off_type(-1));
        }
        setg(buffer_, buffer_, buffer_);
        return pos_type(actual.QuadPart);
    }

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    char buffer_[64u * 1024u]{};
};

// Execution-only IStream adapter over the exact CREATE_NEW output handle.
// The surrounding codec retains ownership; no filename is reopened for writes.
class FileHandleStream final : public IStream {
public:
    explicit FileHandleStream(HANDLE file) noexcept : file_(file) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid == IID_IUnknown || iid == IID_ISequentialStream || iid == IID_IStream) {
            *result = static_cast<IStream*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG remaining = --references_; if (!remaining) delete this; return remaining; }
    HRESULT STDMETHODCALLTYPE Read(void* data, ULONG count, ULONG* read) override {
        DWORD actual = 0u;
        if (!ReadFile(file_, data, count, &actual, nullptr)) return HRESULT_FROM_WIN32(GetLastError());
        if (read) *read = actual;
        return actual == count ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void* data, ULONG count, ULONG* written) override {
        DWORD actual = 0u;
        if (!WriteFile(file_, data, count, &actual, nullptr)) return HRESULT_FROM_WIN32(GetLastError());
        if (written) *written = actual;
        return actual == count ? S_OK : STG_E_WRITEFAULT;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER* result) override {
        if (origin > STREAM_SEEK_END) return STG_E_INVALIDFUNCTION;
        LARGE_INTEGER position{};
        if (!SetFilePointerEx(file_, move, &position, origin)) return HRESULT_FROM_WIN32(GetLastError());
        if (result) result->QuadPart = static_cast<ULONGLONG>(position.QuadPart);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER size) override {
        LARGE_INTEGER old{}, zero{}, end{}; end.QuadPart = static_cast<LONGLONG>(size.QuadPart);
        if (size.QuadPart > static_cast<ULONGLONG>((std::numeric_limits<LONGLONG>::max)())) return STG_E_INVALIDFUNCTION;
        if (!SetFilePointerEx(file_, zero, &old, FILE_CURRENT) || !SetFilePointerEx(file_, end, nullptr, FILE_BEGIN) ||
            !SetEndOfFile(file_) || !SetFilePointerEx(file_, old, nullptr, FILE_BEGIN)) return HRESULT_FROM_WIN32(GetLastError());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return FlushFileBuffers(file_) ? S_OK : HRESULT_FROM_WIN32(GetLastError()); }
    HRESULT STDMETHODCALLTYPE Revert() override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return STG_E_INVALIDFUNCTION; }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG* stat, DWORD) override {
        if (!stat) return E_POINTER;
        *stat = {}; LARGE_INTEGER size{};
        if (!GetFileSizeEx(file_, &size)) return HRESULT_FROM_WIN32(GetLastError());
        stat->type = STGTY_STREAM; stat->cbSize.QuadPart = static_cast<ULONGLONG>(size.QuadPart); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream**) override { return E_NOTIMPL; }
private:
    HANDLE file_;
    std::atomic<ULONG> references_{1u};
};

} // namespace fasticc
