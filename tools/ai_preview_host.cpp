#include <windows.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <thumbcache.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kPreviewHandlerSuffix[] =
    L"\\ShellEx\\{8895B1C6-B41F-4C1C-A562-0D564250836F}";
constexpr wchar_t kWindowClass[] = L"QiewerAiPreviewHostWindow";

template <typename T>
void SafeRelease(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

LRESULT CALLBACK HostWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) {
        RECT client{};
        GetClientRect(window, &client);
        FillRect(reinterpret_cast<HDC>(wParam), &client,
            static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        return 1;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool ReadRegistryString(const std::wstring& path, std::wstring& value) {
    value.clear();
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, path.c_str(), 0,
        KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return false;
    std::array<wchar_t, 512> buffer{};
    DWORD type = 0;
    DWORD bytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    const LSTATUS status = RegQueryValueExW(key, nullptr, nullptr, &type,
        reinterpret_cast<BYTE*>(buffer.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        buffer[0] == L'\0') return false;
    value.assign(buffer.data());
    return true;
}

bool ReadPreviewHandlerClsid(CLSID& clsid) {
    const std::array<std::wstring, 2> directCandidates = {
        std::wstring(L".ai") + kPreviewHandlerSuffix,
        std::wstring(L"SystemFileAssociations\\.ai") + kPreviewHandlerSuffix};
    std::wstring value;
    for (const std::wstring& path : directCandidates) {
        if (ReadRegistryString(path, value) && SUCCEEDED(CLSIDFromString(value.data(), &clsid))) {
            return true;
        }
    }
    std::wstring progId;
    if (ReadRegistryString(L".ai", progId) && !progId.empty()) {
        const std::wstring path = progId + kPreviewHandlerSuffix;
        if (ReadRegistryString(path, value) && SUCCEEDED(CLSIDFromString(value.data(), &clsid))) {
            return true;
        }
    }
    return false;
}

bool InitializePreviewHandler(IUnknown* handler, const std::wstring& input) {
    if (!handler) return false;
    IInitializeWithFile* fileInitializer = nullptr;
    HRESULT result = handler->QueryInterface(IID_PPV_ARGS(&fileInitializer));
    if (SUCCEEDED(result) && fileInitializer) {
        result = fileInitializer->Initialize(input.c_str(), STGM_READ | STGM_SHARE_DENY_NONE);
        SafeRelease(fileInitializer);
        if (SUCCEEDED(result)) return true;
    } else {
        SafeRelease(fileInitializer);
    }

    IInitializeWithItem* itemInitializer = nullptr;
    IShellItem* item = nullptr;
    result = handler->QueryInterface(IID_PPV_ARGS(&itemInitializer));
    if (SUCCEEDED(result) && itemInitializer &&
        SUCCEEDED(SHCreateItemFromParsingName(input.c_str(), nullptr,
            IID_PPV_ARGS(&item))) && item) {
        result = itemInitializer->Initialize(item, STGM_READ | STGM_SHARE_DENY_NONE);
        SafeRelease(item);
        SafeRelease(itemInitializer);
        if (SUCCEEDED(result)) return true;
    } else {
        SafeRelease(item);
        SafeRelease(itemInitializer);
    }

    IInitializeWithStream* streamInitializer = nullptr;
    IStream* stream = nullptr;
    result = handler->QueryInterface(IID_PPV_ARGS(&streamInitializer));
    if (SUCCEEDED(result) && streamInitializer &&
        SUCCEEDED(SHCreateStreamOnFileEx(input.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
            FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream)) && stream) {
        result = streamInitializer->Initialize(stream, STGM_READ | STGM_SHARE_DENY_NONE);
    }
    SafeRelease(stream);
    SafeRelease(streamInitializer);
    return SUCCEEDED(result);
}

bool PumpPreviewMessages(DWORD milliseconds) {
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    while (GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return false;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(
            50u, deadline - GetTickCount64()));
        MsgWaitForMultipleObjects(0, nullptr, FALSE, remaining, QS_ALLINPUT);
    }
    return true;
}

bool CaptureWindow(HWND window, UINT width, UINT height, std::vector<BYTE>& pixels) {
    pixels.clear();
    HDC windowDc = GetDC(window);
    if (!windowDc) return false;
    HDC memoryDc = CreateCompatibleDC(windowDc);
    HBITMAP bitmap = memoryDc ? CreateCompatibleBitmap(windowDc,
        static_cast<int>(width), static_cast<int>(height)) : nullptr;
    HGDIOBJ oldBitmap = bitmap && memoryDc ? SelectObject(memoryDc, bitmap) : nullptr;
    RECT bounds{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    FillRect(memoryDc, &bounds, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    BOOL captured = PrintWindow(window, memoryDc, PW_RENDERFULLCONTENT);
    if (!captured) {
        captured = BitBlt(memoryDc, 0, 0, static_cast<int>(width), static_cast<int>(height),
            windowDc, 0, 0, SRCCOPY | CAPTUREBLT);
    }
    bool ok = false;
    if (captured) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        try {
            pixels.resize(static_cast<std::size_t>(width) * height * 4u);
            ok = GetDIBits(memoryDc, bitmap, 0, height, pixels.data(), &info,
                DIB_RGB_COLORS) == static_cast<int>(height);
        } catch (...) {
            pixels.clear();
        }
    }
    if (oldBitmap) SelectObject(memoryDc, oldBitmap);
    if (bitmap) DeleteObject(bitmap);
    if (memoryDc) DeleteDC(memoryDc);
    ReleaseDC(window, windowDc);
    return ok;
}

bool HasVisibleContent(const std::vector<BYTE>& pixels) {
    std::size_t colored = 0;
    BYTE minimum = 255u;
    BYTE maximum = 0u;
    const std::size_t count = pixels.size() / 4u;
    for (std::size_t index = 0; index < count; ++index) {
        const BYTE b = pixels[index * 4u];
        const BYTE g = pixels[index * 4u + 1u];
        const BYTE r = pixels[index * 4u + 2u];
        const BYTE luminance = static_cast<BYTE>((static_cast<UINT>(r) + g + b) / 3u);
        minimum = std::min(minimum, luminance);
        maximum = std::max(maximum, luminance);
        if (r < 245u || g < 245u || b < 245u) ++colored;
    }
    return count > 0u && colored * 500u >= count && maximum - minimum >= 8u;
}

bool WriteBitmap(const std::wstring& path, UINT width, UINT height,
    const std::vector<BYTE>& pixels) {
    if (pixels.size() != static_cast<std::size_t>(width) * height * 4u) return false;
    BITMAPFILEHEADER fileHeader{};
    BITMAPINFOHEADER infoHeader{};
    infoHeader.biSize = sizeof(infoHeader);
    infoHeader.biWidth = static_cast<LONG>(width);
    infoHeader.biHeight = -static_cast<LONG>(height);
    infoHeader.biPlanes = 1;
    infoHeader.biBitCount = 32;
    infoHeader.biCompression = BI_RGB;
    infoHeader.biSizeImage = static_cast<DWORD>(pixels.size());
    fileHeader.bfType = 0x4D42u;
    fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(infoHeader);
    fileHeader.bfSize = fileHeader.bfOffBits + infoHeader.biSizeImage;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, &fileHeader, sizeof(fileHeader), &written, nullptr) &&
        written == sizeof(fileHeader) &&
        WriteFile(file, &infoHeader, sizeof(infoHeader), &written, nullptr) &&
        written == sizeof(infoHeader) &&
        WriteFile(file, pixels.data(), static_cast<DWORD>(pixels.size()), &written, nullptr) &&
        written == pixels.size();
    CloseHandle(file);
    if (!ok) DeleteFileW(path.c_str());
    return ok;
}

bool SaveProviderBitmap(const std::wstring& output, HBITMAP bitmap) {
    if (!bitmap) return false;
    BITMAP details{};
    if (GetObjectW(bitmap, sizeof(details), &details) != sizeof(details) ||
        details.bmWidth <= 0 || details.bmHeight == 0) return false;
    const UINT width = static_cast<UINT>(details.bmWidth);
    const UINT height = static_cast<UINT>(std::abs(details.bmHeight));
    if (width > 4096u || height > 4096u) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<BYTE> pixels;
    try {
        pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    } catch (...) {
        return false;
    }
    HDC dc = GetDC(nullptr);
    const bool copied = dc && GetDIBits(dc, bitmap, 0, height, pixels.data(), &info,
        DIB_RGB_COLORS) == static_cast<int>(height);
    if (dc) ReleaseDC(nullptr, dc);
    return copied && HasVisibleContent(pixels) &&
        WriteBitmap(output, width, height, pixels);
}

bool BitmapAspectMatches(HBITMAP bitmap, UINT targetWidth, UINT targetHeight) {
    if (!bitmap || targetWidth == 0u || targetHeight == 0u) return false;
    BITMAP details{};
    if (GetObjectW(bitmap, sizeof(details), &details) != sizeof(details) ||
        details.bmWidth <= 0 || details.bmHeight == 0) return false;
    const double actual = static_cast<double>(details.bmWidth) / std::abs(details.bmHeight);
    const double target = static_cast<double>(targetWidth) / targetHeight;
    return actual > 0.0 && target > 0.0 && std::abs(std::log(actual / target)) <= 0.08;
}

int RenderPreview(const std::wstring& input, const std::wstring& output, UINT width, UINT height) {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment)) return 10;
    int exitCode = 11;
    IPreviewHandler* preview = nullptr;
    IPreviewHandlerVisuals* visuals = nullptr;
    HWND window = nullptr;
    do {
        CLSID clsid{};
        if (!ReadPreviewHandlerClsid(clsid)) { exitCode = 12; break; }
        if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&preview))) || !preview) { exitCode = 13; break; }
        if (!InitializePreviewHandler(preview, input)) {
            exitCode = 14;
            break;
        }
        IThumbnailProvider* thumbnailProvider = nullptr;
        if (SUCCEEDED(preview->QueryInterface(IID_PPV_ARGS(&thumbnailProvider))) &&
            thumbnailProvider) {
            HBITMAP thumbnail = nullptr;
            WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
            const UINT thumbnailEdge = std::max(width, height);
            const HRESULT thumbnailResult = thumbnailProvider->GetThumbnail(thumbnailEdge,
                &thumbnail, &alpha);
            SafeRelease(thumbnailProvider);
            if (SUCCEEDED(thumbnailResult) && thumbnail &&
                BitmapAspectMatches(thumbnail, width, height) &&
                SaveProviderBitmap(output, thumbnail)) {
                DeleteObject(thumbnail);
                exitCode = 0;
                break;
            }
            if (thumbnail) DeleteObject(thumbnail);
        } else {
            SafeRelease(thumbnailProvider);
        }
        WNDCLASSEXW windowClass{sizeof(windowClass)};
        windowClass.lpfnWndProc = HostWindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        windowClass.lpszClassName = kWindowClass;
        RegisterClassExW(&windowClass);
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClass, L"",
            WS_POPUP | WS_CLIPCHILDREN, -32000, -32000, static_cast<int>(width),
            static_cast<int>(height), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) { exitCode = 15; break; }
        ShowWindow(window, SW_SHOWNOACTIVATE);
        UpdateWindow(window);
        RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        if (FAILED(preview->SetWindow(window, &rect))) { exitCode = 16; break; }
        if (SUCCEEDED(preview->QueryInterface(IID_PPV_ARGS(&visuals))) && visuals) {
            visuals->SetBackgroundColor(RGB(255, 255, 255));
            visuals->SetTextColor(RGB(0, 0, 0));
        }
        if (FAILED(preview->DoPreview())) { exitCode = 17; break; }
        std::vector<BYTE> pixels;
        for (int attempt = 0; attempt < 30; ++attempt) {
            if (!PumpPreviewMessages(100u)) break;
            RedrawWindow(window, nullptr, nullptr,
                RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
            if (CaptureWindow(window, width, height, pixels) && HasVisibleContent(pixels) &&
                WriteBitmap(output, width, height, pixels)) {
                exitCode = 0;
                break;
            }
        }
        preview->Unload();
    } while (false);
    SafeRelease(visuals);
    SafeRelease(preview);
    if (window) DestroyWindow(window);
    CoUninitialize();
    return exitCode;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 5) return 64;
    wchar_t* widthEnd = nullptr;
    wchar_t* heightEnd = nullptr;
    const unsigned long parsedWidth = wcstoul(argv[3], &widthEnd, 10);
    const unsigned long parsedHeight = wcstoul(argv[4], &heightEnd, 10);
    if (!widthEnd || *widthEnd != L'\0' || !heightEnd || *heightEnd != L'\0' ||
        parsedWidth < 32u || parsedWidth > 1024u ||
        parsedHeight < 32u || parsedHeight > 1024u) return 65;
    return RenderPreview(argv[1], argv[2], static_cast<UINT>(parsedWidth),
        static_cast<UINT>(parsedHeight));
}
