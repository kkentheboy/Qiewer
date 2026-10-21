#pragma once

#include <windows.h>
#include <sddl.h>
#include <string>

namespace fasticc {

// Transport for FolderBrowseRuntime's session preference. Each viewer host holds
// a non-inheritable mapping handle; workers never attach. Windows zeroes a new
// mapping and destroys it after the last host exits (including abnormal exit).
class RawJpegBrowsePreference {
public:
    RawJpegBrowsePreference() = default;
    RawJpegBrowsePreference(const RawJpegBrowsePreference&) = delete;
    RawJpegBrowsePreference& operator=(const RawJpegBrowsePreference&) = delete;
    ~RawJpegBrowsePreference() {
        if (shared_) UnmapViewOfFile(const_cast<LONG*>(shared_));
        if (mapping_) CloseHandle(mapping_);
    }

    bool Initialize(const wchar_t* testMappingName = nullptr) {
        if (shared_) return true;
        std::wstring name;
        if (testMappingName) {
            name = testMappingName;
        } else {
            HANDLE token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
            alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
            DWORD bytes = 0;
            const BOOL ok = GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &bytes);
            CloseHandle(token);
            if (!ok) return false;
            LPWSTR sid = nullptr;
            if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &sid)) return false;
            name = L"Local\\Qiewer.RawJpegBrowsePreference.v1.";
            name += sid;
            LocalFree(sid);
        }
        HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
            PAGE_READWRITE, 0, sizeof(LONG), name.c_str());
        if (!mapping) return false;
        auto* shared = static_cast<volatile LONG*>(MapViewOfFile(
            mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(LONG)));
        if (!shared) { CloseHandle(mapping); return false; }
        mapping_ = mapping;
        shared_ = shared;
        return true;
    }

    bool PreferRaw() const noexcept {
        return InterlockedCompareExchange(shared_ ? shared_ : &local_, 0, 0) == 1;
    }
    void SetPreferRaw(bool value) noexcept {
        InterlockedExchange(shared_ ? shared_ : &local_, value ? 1 : 0);
    }

private:
    HANDLE mapping_ = nullptr;
    volatile LONG* shared_ = nullptr;
    mutable volatile LONG local_ = 0;
};

} // namespace fasticc
