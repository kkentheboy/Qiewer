// Compile the production policy even in the test build so both sides of the
// opt-in switch are exercised by the same CTest invocation.
#if defined(QIEWER_ENABLE_TEST_HOOKS)
#undef QIEWER_ENABLE_TEST_HOOKS
#endif
#include "test_hooks.h"
#include <iterator>
#include <cwchar>

int main() {
    const wchar_t* blocked[] = {
        L"QIEWER_CONTROLLED_GUI_TEST",
        L"QIEWER_CONTROLLED_GUI_TEST_ROOT",
        L"QIEWER_TEST_SOURCE_COMMIT_DELAY_MS",
        L"QIEWER_TEST_FAIL_COMPARE_LOAD_POST",
        L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS"
    };
    for (const auto* name : blocked) {
        if (!SetEnvironmentVariableW(name, L"1")) return 1;
        wchar_t buffer[8] = L"old";
        if (qiewer::test_hooks::ReadEnvironmentVariable(name, buffer,
                static_cast<DWORD>(std::size(buffer))) != 0u ||
            buffer[0] != L'\0' || GetLastError() != ERROR_ENVVAR_NOT_FOUND) return 2;
        if (qiewer::test_hooks::ReadEnvironmentVariable(name, nullptr, 0u) != 0u) return 3;
        SetEnvironmentVariableW(name, nullptr);
    }
    // The production diagnostic opt-in must continue to work.
    if (!SetEnvironmentVariableW(L"QIEWER_VERBOSE_DIAGNOSTICS", L"1")) return 4;
    wchar_t allowed[8]{};
    if (qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_VERBOSE_DIAGNOSTICS", allowed,
            static_cast<DWORD>(std::size(allowed))) != 1u ||
        std::wcscmp(allowed, L"1") != 0) return 5;
    SetEnvironmentVariableW(L"QIEWER_VERBOSE_DIAGNOSTICS", nullptr);
    return 0;
}
