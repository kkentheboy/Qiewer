#pragma once

#include <string>

namespace fasticc {

void InstallCrashDiagnostics();
void PrepareCurrentThreadCrashDiagnostics() noexcept;
void AppendDiagnosticLog(const wchar_t* category, const std::wstring& message) noexcept;
bool VerboseDiagnosticsEnabled() noexcept;
void AppendDiagnosticLogVerbose(const wchar_t* category, const std::wstring& message) noexcept;
std::wstring DiagnosticLogPath();
#if defined(QIEWER_ENABLE_TEST_HOOKS)
void PruneDiagnosticDumpsForTest();
#endif

}  // namespace fasticc
