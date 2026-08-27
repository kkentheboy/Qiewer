#include "thumbnail_registration.h"

#include <iostream>

namespace {

constexpr wchar_t kHandlerPath[] =
    L"Software\\Classes\\SystemFileAssociations\\.ai\\ShellEx\\"
    L"{E357FCCD-A995-4576-B01F-234630154E96}";
constexpr wchar_t kFakeHandler[] = L"{11111111-2222-3333-4444-555555555555}";

bool Expect(const fasticc::ThumbnailProviderStatus& status, bool classRegistered,
    bool psd, bool psb, bool ai) {
    return status.classRegistered == classRegistered && status.psdEnabled == psd &&
        status.psbEnabled == psb && status.aiEnabled == ai;
}

bool WriteHandlerValue(const wchar_t* value) {
    HKEY key = nullptr;
    const LSTATUS created = RegCreateKeyExW(HKEY_CURRENT_USER, kHandlerPath, 0, nullptr, 0,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return false;
    const DWORD bytes = static_cast<DWORD>((wcslen(value) + 1u) * sizeof(wchar_t));
    const LSTATUS written = RegSetValueExW(key, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value), bytes);
    RegCloseKey(key);
    return written == ERROR_SUCCESS;
}

bool ReadHandlerValue(std::wstring& value) {
    value.clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kHandlerPath, 0, KEY_READ | KEY_WOW64_64KEY,
        &key) != ERROR_SUCCESS) return false;
    wchar_t buffer[128]{};
    DWORD type = 0u;
    DWORD bytes = sizeof(buffer);
    const LSTATUS result = RegQueryValueExW(key, nullptr, nullptr, &type,
        reinterpret_cast<LPBYTE>(buffer), &bytes);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    value = buffer;
    return true;
}

void RemoveHandlerValue() {
    RegDeleteTreeW(HKEY_CURRENT_USER, kHandlerPath);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2 || _wcsicmp(argv[1], L"--allow-system-integration") != 0) {
        std::wcerr << L"Refusing to modify the real registry. "
            L"This manual probe requires --allow-system-integration.\n";
        return 64;
    }
    if (!fasticc::RegisterThumbnailProviderClass(nullptr)) return 1;
    if (!Expect(fasticc::QueryThumbnailProviderStatus(), true, false, false, false)) return 2;
    if (!fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psd, true)) return 3;
    if (!Expect(fasticc::QueryThumbnailProviderStatus(), true, true, false, false)) return 4;
    if (!fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psb, true)) return 5;
    if (!Expect(fasticc::QueryThumbnailProviderStatus(), true, true, true, false)) return 6;
    if (!fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Ai, true)) return 7;
    if (!Expect(fasticc::QueryThumbnailProviderStatus(), true, true, true, true)) return 8;
    if (!fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Psb, false)) return 9;
    if (!Expect(fasticc::QueryThumbnailProviderStatus(), true, true, false, true)) return 10;
    if (!WriteHandlerValue(kFakeHandler)) return 11;
    if (!fasticc::SetThumbnailFormatEnabled(nullptr, fasticc::ThumbnailFormat::Ai, false)) {
        RemoveHandlerValue();
        return 12;
    }
    std::wstring retained;
    if (!ReadHandlerValue(retained) || _wcsicmp(retained.c_str(), kFakeHandler) != 0) {
        RemoveHandlerValue();
        return 13;
    }
    const auto effective = fasticc::QueryThumbnailProviderStatus();
    if (effective.aiEnabled) {
        RemoveHandlerValue();
        return 14;
    }
    if (!fasticc::UnregisterThumbnailProvider(nullptr)) {
        RemoveHandlerValue();
        return 15;
    }
    const bool thirdPartySurvived = ReadHandlerValue(retained) &&
        _wcsicmp(retained.c_str(), kFakeHandler) == 0;
    RemoveHandlerValue();
    if (!thirdPartySurvived) return 16;
    const auto status = fasticc::QueryThumbnailProviderStatus();
    if (status.classRegistered || status.psdEnabled || status.psbEnabled || status.aiEnabled) return 17;
    std::wcout << L"thumbnail registration probe passed\n";
    return 0;
}
