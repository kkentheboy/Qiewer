#include "ai_pdfium_runtime.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <mutex>

namespace qiewer::aiedit::detail {
namespace {
std::recursive_mutex g_runtimeMutex;
std::weak_ptr<PdfiumApi> g_runtimeWeak;

std::filesystem::path ExecutableDirectory() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!n || n >= buffer.size()) return {};
    return std::filesystem::path(std::wstring(buffer.data(), n)).parent_path();
}

template <typename T>
bool LoadRequired(HMODULE module, const char* name, T& out, std::wstring& error) {
    const FARPROC proc = GetProcAddress(module, name);
    static_assert(sizeof(proc) == sizeof(out));
    std::memcpy(&out, &proc, sizeof(out));
    if (out) return true;
    std::wstring wideName;
    for (const char* p = name; p && *p; ++p) wideName.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    error = L"pdfium.dll 缺少必需接口：" + wideName;
    return false;
}

template <typename T>
void LoadOptional(HMODULE module, const char* name, T& out) {
    const FARPROC proc = GetProcAddress(module, name);
    static_assert(sizeof(proc) == sizeof(out));
    std::memcpy(&out, &proc, sizeof(out));
}

HMODULE LoadRuntimeDll(std::wstring& resolvedPath) {
    std::vector<std::filesystem::path> candidates;
    std::array<wchar_t, 32768> env{};
    const DWORD envLen = GetEnvironmentVariableW(L"QIEWER_PDFIUM_DLL", env.data(), static_cast<DWORD>(env.size()));
    if (envLen > 0 && envLen < env.size()) candidates.emplace_back(std::wstring(env.data(), envLen));
    const auto exeDir = ExecutableDirectory();
    if (!exeDir.empty()) {
        candidates.push_back(exeDir / L"pdfium.dll");
        candidates.push_back(exeDir / L"runtime" / L"pdfium.dll");
    }
    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(candidate, ec)) continue;
        HMODULE module = LoadLibraryExW(candidate.c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (module) {
            resolvedPath = candidate.wstring();
            return module;
        }
    }
    return nullptr;
}
}

std::recursive_mutex& PdfiumExecutionMutex() noexcept {
    return g_runtimeMutex;
}

PdfiumApi::~PdfiumApi() {
    PdfiumExecutionGuard execution;
    if (destroyLibrary) destroyLibrary();
    if (module) FreeLibrary(module);
}

std::shared_ptr<PdfiumApi> PdfiumApi::Load(std::wstring& error) {
    error.clear();
    PdfiumExecutionGuard execution;
    if (auto existing = g_runtimeWeak.lock()) return existing;

    auto api = std::shared_ptr<PdfiumApi>(new PdfiumApi());
    api->module = LoadRuntimeDll(api->dllPath);
    if (!api->module) {
        error = L"未找到 AI 元素解析组件 pdfium.dll。普通 AI/PDF/PSD 浏览不受影响。";
        return {};
    }
#define REQ(name, member) if (!LoadRequired(api->module, name, api->member, error)) return {}
    REQ("FPDF_InitLibrary", initLibrary);
    REQ("FPDF_DestroyLibrary", destroyLibrary);
    REQ("FPDF_LoadMemDocument64", loadMemDocument64);
    REQ("FPDF_CloseDocument", closeDocument);
    REQ("FPDF_GetPageCount", getPageCount);
    REQ("FPDF_LoadPage", loadPage);
    REQ("FPDF_ClosePage", closePage);
    REQ("FPDF_GetPageWidthF", getPageWidthF);
    REQ("FPDF_GetPageHeightF", getPageHeightF);
    REQ("FPDFPage_CountObjects", pageCountObjects);
    REQ("FPDFPage_GetObject", pageGetObject);
    REQ("FPDFPageObj_GetType", pageObjGetType);
    REQ("FPDFPageObj_GetBounds", pageObjGetBounds);
    REQ("FPDFFormObj_CountObjects", formObjCountObjects);
    REQ("FPDFFormObj_GetObject", formObjGetObject);
    REQ("FPDFBitmap_CreateEx", bitmapCreateEx);
    REQ("FPDFBitmap_Destroy", bitmapDestroy);
    REQ("FPDFBitmap_FillRect", bitmapFillRect);
    REQ("FPDF_RenderPageBitmap", renderPageBitmap);
#undef REQ
    LoadOptional(api->module, "FPDFPageObj_GetMatrix", api->pageObjGetMatrix);
    LoadOptional(api->module, "FPDFPageObj_GetFillColor", api->pageObjGetFillColor);
    LoadOptional(api->module, "FPDFPageObj_GetStrokeColor", api->pageObjGetStrokeColor);
    LoadOptional(api->module, "FPDFPageObj_GetStrokeWidth", api->pageObjGetStrokeWidth);
    LoadOptional(api->module, "FPDFPageObj_SetFillColor", api->pageObjSetFillColor);
    LoadOptional(api->module, "FPDFPageObj_Transform", api->pageObjTransform);
    LoadOptional(api->module, "FPDFPage_GenerateContent", api->pageGenerateContent);
    LoadOptional(api->module, "FPDFPath_CountSegments", api->pathCountSegments);
    LoadOptional(api->module, "FPDFPath_GetPathSegment", api->pathGetPathSegment);
    LoadOptional(api->module, "FPDFPathSegment_GetPoint", api->pathSegmentGetPoint);
    LoadOptional(api->module, "FPDFPathSegment_GetType", api->pathSegmentGetType);
    LoadOptional(api->module, "FPDFPathSegment_GetClose", api->pathSegmentGetClose);
    LoadOptional(api->module, "FPDFPath_GetDrawMode", api->pathGetDrawMode);
    LoadOptional(api->module, "FPDFPageObj_GetClipPath", api->pageObjGetClipPath);
    LoadOptional(api->module, "FPDFClipPath_CountPaths", api->clipPathCountPaths);
    LoadOptional(api->module, "FPDFTextObj_GetText", api->textObjGetText);
    LoadOptional(api->module, "FPDFTextObj_GetFontSize", api->textObjGetFontSize);
    LoadOptional(api->module, "FPDFTextObj_GetTextRenderMode", api->textObjGetTextRenderMode);
    LoadOptional(api->module, "FPDFPageObj_SetIsActive", api->pageObjSetIsActive);
    LoadOptional(api->module, "FPDFPageObj_GetIsActive", api->pageObjGetIsActive);
    LoadOptional(api->module, "FPDF_RenderPageBitmap_Start", api->renderPageBitmapStart);
    LoadOptional(api->module, "FPDF_RenderPage_Continue", api->renderPageContinue);
    LoadOptional(api->module, "FPDF_RenderPage_Close", api->renderPageClose);
    LoadOptional(api->module, "FPDF_GetLastError", api->getLastError);
    LoadOptional(api->module, "FPDFText_LoadPage", api->textLoadPage);
    LoadOptional(api->module, "FPDFText_ClosePage", api->textClosePage);
    LoadOptional(api->module, "FPDFText_CountChars", api->textCountChars);
    LoadOptional(api->module, "FPDFText_GetUnicode", api->textGetUnicode);
    LoadOptional(api->module, "FPDFText_GetText", api->textGetText);
    LoadOptional(api->module, "FPDFText_GetCharBox", api->textGetCharBox);
    LoadOptional(api->module, "FPDFPage_GetMediaBox", api->pageGetMediaBox);
    LoadOptional(api->module, "FPDFPage_SetMediaBox", api->pageSetMediaBox);
    LoadOptional(api->module, "FPDFPage_GetCropBox", api->pageGetCropBox);
    LoadOptional(api->module, "FPDFPage_SetCropBox", api->pageSetCropBox);
    LoadOptional(api->module, "FPDFBitmap_GetFormat", api->bitmapGetFormat);
    LoadOptional(api->module, "FPDFBitmap_GetWidth", api->bitmapGetWidth);
    LoadOptional(api->module, "FPDFBitmap_GetHeight", api->bitmapGetHeight);
    LoadOptional(api->module, "FPDFBitmap_GetStride", api->bitmapGetStride);
    LoadOptional(api->module, "FPDFBitmap_GetBuffer", api->bitmapGetBuffer);
    LoadOptional(api->module, "FPDFImageObj_GetImageMetadata", api->imageObjGetImageMetadata);
    LoadOptional(api->module, "FPDFImageObj_GetIccProfileDataDecoded", api->imageObjGetIccProfileDataDecoded);
    LoadOptional(api->module, "FPDFImageObj_GetRenderedBitmap", api->imageObjGetRenderedBitmap);
    LoadOptional(api->module, "FPDFImageObj_GetBitmap", api->imageObjGetBitmap);
    LoadOptional(api->module, "FPDFImageObj_LoadJpegFileInline", api->imageObjLoadJpegFileInline);
    LoadOptional(api->module, "FPDFPageObj_HasTransparency", api->pageObjHasTransparency);
    LoadOptional(api->module, "FPDF_SaveAsCopy", api->saveAsCopy);
    api->initLibrary();
    g_runtimeWeak = api;
    return api;
}

std::wstring DescribePdfiumError(const PdfiumApi& api, const wchar_t* prefix) {
    PdfiumExecutionGuard execution;
    const unsigned long code = api.getLastError ? api.getLastError() : 0ul;
    std::wstring result = prefix ? prefix : L"PDFium 操作失败";
    if (code) result += L" (" + std::to_wstring(code) + L")";
    return result;
}

} // namespace qiewer::aiedit::detail
