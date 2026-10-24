#pragma once

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace qiewer::aiedit::detail {

using FPDF_DOCUMENT = void*;
using FPDF_PAGE = void*;
using FPDF_PAGEOBJECT = void*;
using FPDF_BITMAP = void*;
using FPDF_TEXTPAGE = void*;
using FPDF_PATHSEGMENT = void*;
using FPDF_CLIPPATH = void*;
using FPDF_BOOL = int;

struct FS_MATRIX {
    float a = 1.0f;
    float b = 0.0f;
    float c = 0.0f;
    float d = 1.0f;
    float e = 0.0f;
    float f = 0.0f;
};

struct FPDF_IFSDK_PAUSE {
    int version = 1;
    FPDF_BOOL (*NeedToPauseNow)(FPDF_IFSDK_PAUSE*) = nullptr;
    void* user = nullptr;
};

constexpr int FPDF_PAGEOBJ_UNKNOWN = 0;
constexpr int FPDF_PAGEOBJ_TEXT = 1;
constexpr int FPDF_PAGEOBJ_PATH = 2;
constexpr int FPDF_PAGEOBJ_IMAGE = 3;
constexpr int FPDF_PAGEOBJ_SHADING = 4;
constexpr int FPDF_PAGEOBJ_FORM = 5;
constexpr int FPDF_SEGMENT_UNKNOWN = -1;
constexpr int FPDF_SEGMENT_LINETO = 0;
constexpr int FPDF_SEGMENT_BEZIERTO = 1;
constexpr int FPDF_SEGMENT_MOVETO = 2;
constexpr int FPDF_BITMAP_BGRA = 4;
constexpr int FPDF_RENDER_ANNOT = 0x01;
constexpr int FPDF_RENDER_NO_NATIVETEXT = 0x04;
constexpr int FPDF_RENDER_TOBECONTINUED = 1;
constexpr int FPDF_RENDER_DONE = 2;
constexpr int FPDF_RENDER_FAILED = 3;

// PDFium's process-wide library state and the handles it creates are shared
// by every AI document. Keep one execution lane for loading, page/object
// access, rendering, mutation, and teardown. A recursive mutex is deliberate:
// document operations call other guarded helpers, and the runtime loader may
// release a partially constructed PdfiumApi while its outer load scope is held.
std::recursive_mutex& PdfiumExecutionMutex() noexcept;

class PdfiumExecutionGuard final {
public:
    PdfiumExecutionGuard() : lock_(PdfiumExecutionMutex()) {}
    PdfiumExecutionGuard(const PdfiumExecutionGuard&) = delete;
    PdfiumExecutionGuard& operator=(const PdfiumExecutionGuard&) = delete;

private:
    std::lock_guard<std::recursive_mutex> lock_;
};

struct PdfiumApi final {
    using InitLibraryFn = void (__stdcall*)();
    using DestroyLibraryFn = void (__stdcall*)();
    using LoadMemDocument64Fn = FPDF_DOCUMENT (__stdcall*)(const void*, std::size_t, const char*);
    using CloseDocumentFn = void (__stdcall*)(FPDF_DOCUMENT);
    using GetPageCountFn = int (__stdcall*)(FPDF_DOCUMENT);
    using LoadPageFn = FPDF_PAGE (__stdcall*)(FPDF_DOCUMENT, int);
    using ClosePageFn = void (__stdcall*)(FPDF_PAGE);
    using TextLoadPageFn = FPDF_TEXTPAGE (__stdcall*)(FPDF_PAGE);
    using TextClosePageFn = void (__stdcall*)(FPDF_TEXTPAGE);
    using TextCountCharsFn = int (__stdcall*)(FPDF_TEXTPAGE);
    using TextGetUnicodeFn = unsigned int (__stdcall*)(FPDF_TEXTPAGE, int);
    using TextGetTextFn = int (__stdcall*)(FPDF_TEXTPAGE, int, int, unsigned short*);
    using TextGetCharBoxFn = int (__stdcall*)(FPDF_TEXTPAGE, int, double*, double*, double*, double*);
    using TextObjGetTextFn = unsigned long (__stdcall*)(FPDF_PAGEOBJECT, FPDF_TEXTPAGE, unsigned short*, unsigned long);
    using TextObjGetFontSizeFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, float*);
    using TextObjGetTextRenderModeFn = int (__stdcall*)(FPDF_PAGEOBJECT);
    using GetPageWidthFFn = float (__stdcall*)(FPDF_PAGE);
    using GetPageHeightFFn = float (__stdcall*)(FPDF_PAGE);
    using PageGetBoxFn = FPDF_BOOL (__stdcall*)(FPDF_PAGE, float*, float*, float*, float*);
    using PageSetBoxFn = void (__stdcall*)(FPDF_PAGE, float, float, float, float);
    using PageCountObjectsFn = int (__stdcall*)(FPDF_PAGE);
    using PageGetObjectFn = FPDF_PAGEOBJECT (__stdcall*)(FPDF_PAGE, int);
    using PageObjGetTypeFn = int (__stdcall*)(FPDF_PAGEOBJECT);
    using PageObjGetBoundsFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, float*, float*, float*, float*);
    using PageObjGetMatrixFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, FS_MATRIX*);
    using PageObjGetFillColorFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, unsigned int*, unsigned int*, unsigned int*, unsigned int*);
    using PageObjGetStrokeColorFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, unsigned int*, unsigned int*, unsigned int*, unsigned int*);
    using PageObjGetStrokeWidthFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, float*);
    using PageObjSetFillColorFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, unsigned int, unsigned int, unsigned int, unsigned int);
    using PageObjTransformFn = void (__stdcall*)(FPDF_PAGEOBJECT, double, double, double, double, double, double);
    using PageGenerateContentFn = FPDF_BOOL (__stdcall*)(FPDF_PAGE);
    using PathCountSegmentsFn = int (__stdcall*)(FPDF_PAGEOBJECT);
    using PathGetPathSegmentFn = FPDF_PATHSEGMENT (__stdcall*)(FPDF_PAGEOBJECT, int);
    using PathSegmentGetPointFn = FPDF_BOOL (__stdcall*)(FPDF_PATHSEGMENT, float*, float*);
    using PathSegmentGetTypeFn = int (__stdcall*)(FPDF_PATHSEGMENT);
    using PathSegmentGetCloseFn = FPDF_BOOL (__stdcall*)(FPDF_PATHSEGMENT);
    using PathGetDrawModeFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, int*, FPDF_BOOL*);
    using PageObjGetClipPathFn = FPDF_CLIPPATH (__stdcall*)(FPDF_PAGEOBJECT);
    using ClipPathCountPathsFn = int (__stdcall*)(FPDF_CLIPPATH);
    using FormObjCountObjectsFn = int (__stdcall*)(FPDF_PAGEOBJECT);
    using FormObjGetObjectFn = FPDF_PAGEOBJECT (__stdcall*)(FPDF_PAGEOBJECT, unsigned long);
    using PageObjSetIsActiveFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, FPDF_BOOL);
    using PageObjGetIsActiveFn = FPDF_BOOL (__stdcall*)(FPDF_PAGEOBJECT, FPDF_BOOL*);
    using BitmapCreateExFn = FPDF_BITMAP (__stdcall*)(int, int, int, void*, int);
    using BitmapDestroyFn = void (__stdcall*)(FPDF_BITMAP);
    using BitmapFillRectFn = void (__stdcall*)(FPDF_BITMAP, int, int, int, int, unsigned int);
    using RenderPageBitmapFn = void (__stdcall*)(FPDF_BITMAP, FPDF_PAGE, int, int, int, int, int, int);
    using RenderPageBitmapStartFn = int (__stdcall*)(FPDF_BITMAP, FPDF_PAGE, int, int, int, int, int, int, FPDF_IFSDK_PAUSE*);
    using RenderPageContinueFn = int (__stdcall*)(FPDF_PAGE, FPDF_IFSDK_PAUSE*);
    using RenderPageCloseFn = void (__stdcall*)(FPDF_PAGE);
    using GetLastErrorFn = unsigned long (__stdcall*)();

    ~PdfiumApi();
    PdfiumApi(const PdfiumApi&) = delete;
    PdfiumApi& operator=(const PdfiumApi&) = delete;

    static std::shared_ptr<PdfiumApi> Load(std::wstring& error);
    bool HasTextExtraction() const noexcept {
        return textLoadPage && textClosePage && textCountChars && (textGetUnicode || textGetText);
    }
    bool HasNeutralTextExtraction() const noexcept {
        return textLoadPage && textClosePage && textObjGetText;
    }
    bool HasNeutralPathExtraction() const noexcept {
        return pathCountSegments && pathGetPathSegment && pathSegmentGetPoint &&
            pathSegmentGetType && pathSegmentGetClose;
    }
    bool HasObjectActivation() const noexcept { return pageObjSetIsActive != nullptr; }
    bool HasFillColorEditing() const noexcept { return pageObjGetFillColor != nullptr && pageObjSetFillColor != nullptr; }
    bool HasObjectTransform() const noexcept { return pageObjTransform != nullptr && pageObjGetMatrix != nullptr; }
    bool HasObjectMatrix() const noexcept { return pageObjGetMatrix != nullptr; }
    bool HasPageBoxEditing() const noexcept {
        return pageGetMediaBox && pageSetMediaBox && pageGetCropBox && pageSetCropBox;
    }
    const std::wstring& DllPath() const noexcept { return dllPath; }

    InitLibraryFn initLibrary = nullptr;
    DestroyLibraryFn destroyLibrary = nullptr;
    LoadMemDocument64Fn loadMemDocument64 = nullptr;
    CloseDocumentFn closeDocument = nullptr;
    GetPageCountFn getPageCount = nullptr;
    LoadPageFn loadPage = nullptr;
    ClosePageFn closePage = nullptr;
    TextLoadPageFn textLoadPage = nullptr;
    TextClosePageFn textClosePage = nullptr;
    TextCountCharsFn textCountChars = nullptr;
    TextGetUnicodeFn textGetUnicode = nullptr;
    TextGetTextFn textGetText = nullptr;
    TextGetCharBoxFn textGetCharBox = nullptr;
    TextObjGetTextFn textObjGetText = nullptr;
    TextObjGetFontSizeFn textObjGetFontSize = nullptr;
    TextObjGetTextRenderModeFn textObjGetTextRenderMode = nullptr;
    GetPageWidthFFn getPageWidthF = nullptr;
    GetPageHeightFFn getPageHeightF = nullptr;
    PageGetBoxFn pageGetMediaBox = nullptr;
    PageSetBoxFn pageSetMediaBox = nullptr;
    PageGetBoxFn pageGetCropBox = nullptr;
    PageSetBoxFn pageSetCropBox = nullptr;
    PageCountObjectsFn pageCountObjects = nullptr;
    PageGetObjectFn pageGetObject = nullptr;
    PageObjGetTypeFn pageObjGetType = nullptr;
    PageObjGetBoundsFn pageObjGetBounds = nullptr;
    PageObjGetMatrixFn pageObjGetMatrix = nullptr;
    PageObjGetFillColorFn pageObjGetFillColor = nullptr;
    PageObjGetStrokeColorFn pageObjGetStrokeColor = nullptr;
    PageObjGetStrokeWidthFn pageObjGetStrokeWidth = nullptr;
    PageObjSetFillColorFn pageObjSetFillColor = nullptr;
    PageObjTransformFn pageObjTransform = nullptr;
    PageGenerateContentFn pageGenerateContent = nullptr;
    PathCountSegmentsFn pathCountSegments = nullptr;
    PathGetPathSegmentFn pathGetPathSegment = nullptr;
    PathSegmentGetPointFn pathSegmentGetPoint = nullptr;
    PathSegmentGetTypeFn pathSegmentGetType = nullptr;
    PathSegmentGetCloseFn pathSegmentGetClose = nullptr;
    PathGetDrawModeFn pathGetDrawMode = nullptr;
    PageObjGetClipPathFn pageObjGetClipPath = nullptr;
    ClipPathCountPathsFn clipPathCountPaths = nullptr;
    FormObjCountObjectsFn formObjCountObjects = nullptr;
    FormObjGetObjectFn formObjGetObject = nullptr;
    PageObjSetIsActiveFn pageObjSetIsActive = nullptr;
    PageObjGetIsActiveFn pageObjGetIsActive = nullptr;
    BitmapCreateExFn bitmapCreateEx = nullptr;
    BitmapDestroyFn bitmapDestroy = nullptr;
    BitmapFillRectFn bitmapFillRect = nullptr;
    RenderPageBitmapFn renderPageBitmap = nullptr;
    RenderPageBitmapStartFn renderPageBitmapStart = nullptr;
    RenderPageContinueFn renderPageContinue = nullptr;
    RenderPageCloseFn renderPageClose = nullptr;
    GetLastErrorFn getLastError = nullptr;

private:
    PdfiumApi() = default;
    HMODULE module = nullptr;
    std::wstring dllPath;
};

std::wstring DescribePdfiumError(const PdfiumApi& api, const wchar_t* prefix);

} // namespace qiewer::aiedit::detail
