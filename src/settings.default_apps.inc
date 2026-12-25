// Included by settings.cpp. Read-only query helper for --check-default-apps;
// Windows owns default-app selection and no floating UI or UI Automation runs.
namespace {
SelectedDefaultAppStatus QuerySelectedDefaultApp(std::wstring_view extension,
    const std::wstring& executable) {
    const std::wstring type(extension);
    std::vector<wchar_t> buffer(32768u);
    DWORD length = static_cast<DWORD>(buffer.size());
    const HRESULT hr = AssocQueryStringW(ASSOCF_NONE, ASSOCSTR_EXECUTABLE,
        type.c_str(), L"open", buffer.data(), &length);
    if (hr == HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION))
        return SelectedDefaultAppStatus::NeedsConfirmation;
    if (FAILED(hr) || !buffer.front() || executable.empty())
        return SelectedDefaultAppStatus::QueryFailed;
    // Compare the effective Shell target, not an OpenWith entry or a ProgID
    // prefix: a stale or redirected Qiewer registration must not count as ready.
    const auto actual = std::filesystem::path(buffer.data()).lexically_normal().wstring();
    const auto expected = std::filesystem::path(executable).lexically_normal().wstring();
    return _wcsicmp(actual.c_str(), expected.c_str()) == 0
        ? SelectedDefaultAppStatus::Ready : SelectedDefaultAppStatus::NeedsConfirmation;
}
} // namespace

int CheckSelectedDefaultApps(std::wstring_view selection) {
    std::vector<std::wstring> extensions;
    if (!ParseSelectedDefaultAppExtensions(selection, extensions)) return 2;
    const std::wstring executable = ExecutablePath();
    const auto results = InspectSelectedDefaultApps(extensions, [&executable](std::wstring_view ext) {
        return QuerySelectedDefaultApp(ext, executable);
    });
    int code = 0;
    for (const auto& result : results) {
        if (result.status == SelectedDefaultAppStatus::QueryFailed) return 3;
        if (result.status != SelectedDefaultAppStatus::Ready) code = 1;
    }
    return code;
}
