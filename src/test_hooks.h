#pragma once
#include <windows.h>
#include <cwchar>
namespace qiewer::test_hooks {
inline DWORD ReadEnvironmentVariable(const wchar_t* name, wchar_t* buffer, DWORD size) noexcept {
#if !defined(QIEWER_ENABLE_TEST_HOOKS)
    if (name && (_wcsnicmp(name, L"QIEWER_TEST_", 12u) == 0 ||
                 _wcsnicmp(name, L"QIEWER_PDF_TEST_", 16u) == 0 ||
                 _wcsnicmp(name, L"QIEWER_CONTROLLED_", 18u) == 0)) {
        if (buffer && size) buffer[0] = L'\0';
        SetLastError(ERROR_ENVVAR_NOT_FOUND);
        return 0u;
    }
#endif
    return GetEnvironmentVariableW(name, buffer, size);
}
}
