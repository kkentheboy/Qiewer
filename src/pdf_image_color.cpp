#include "pdf_image_color.h"

#include "ai_pdfium_runtime.h"
#include "icc_color_core.h"

#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_set>
#include <vector>

namespace fasticc {
namespace {

using qiewer::aiedit::detail::FPDF_BITMAP;
using qiewer::aiedit::detail::FPDF_BITMAP_BGR;
using qiewer::aiedit::detail::FPDF_BITMAP_BGRA;
using qiewer::aiedit::detail::FPDF_BITMAP_BGRx;
using qiewer::aiedit::detail::FPDF_BITMAP_GRAY;
using qiewer::aiedit::detail::FPDF_COLORSPACE_DEVICECMYK;
using qiewer::aiedit::detail::FPDF_COLORSPACE_ICCBASED;
using qiewer::aiedit::detail::FPDF_DOCUMENT;
using qiewer::aiedit::detail::FPDF_FILEACCESS;
using qiewer::aiedit::detail::FPDF_FILEWRITE;
using qiewer::aiedit::detail::FPDF_IMAGEOBJ_METADATA;
using qiewer::aiedit::detail::FPDF_PAGE;
using qiewer::aiedit::detail::FPDF_PAGEOBJ_FORM;
using qiewer::aiedit::detail::FPDF_PAGEOBJ_IMAGE;
using qiewer::aiedit::detail::FPDF_PAGEOBJECT;
using qiewer::aiedit::detail::PdfiumApi;
using qiewer::aiedit::detail::PdfiumExecutionGuard;

constexpr std::uint64_t kMaxPdfFileBytes = 512ull * 1024ull * 1024ull;
constexpr int kMaxFormRecursionDepth = 16;

bool Cancelled(const std::atomic<bool>* cancel) noexcept {
    return cancel && cancel->load(std::memory_order_relaxed);
}

bool LoadPdfBytes(
    const std::wstring& path,
    std::vector<std::uint8_t>& outBytes,
    std::wstring& outError,
    const std::atomic<bool>* cancel) {
    outBytes.clear();
    outError.clear();
    if (path.empty()) {
        outError = L"PDF 文件路径为空。";
        return false;
    }
    if (Cancelled(cancel)) {
        outError = L"操作已取消。";
        return false;
    }
    std::error_code ec;
    const auto fileSize = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec || fileSize == 0u) {
        outError = L"无法读取 PDF 文件大小。";
        return false;
    }
    if (fileSize > kMaxPdfFileBytes) {
        outError = L"PDF 文件过大，已跳过颜色处理。";
        return false;
    }
    std::ifstream stream(std::filesystem::path(path), std::ios::binary);
    if (!stream) {
        outError = L"无法打开 PDF 文件。";
        return false;
    }
    try {
        outBytes.resize(static_cast<std::size_t>(fileSize));
    } catch (...) {
        outError = L"内存不足，无法加载 PDF 文件。";
        return false;
    }
    if (!stream.read(reinterpret_cast<char*>(outBytes.data()),
            static_cast<std::streamsize>(outBytes.size()))) {
        outBytes.clear();
        outError = L"读取 PDF 文件失败。";
        return false;
    }
    return true;
}

bool IsPdfImageObjectCmyk(
    const PdfiumApi& api,
    FPDF_PAGE page,
    FPDF_PAGEOBJECT obj,
    const FPDF_IMAGEOBJ_METADATA& meta) {
    if (meta.colorspace == FPDF_COLORSPACE_DEVICECMYK) return true;
    if (meta.colorspace == FPDF_COLORSPACE_ICCBASED && api.imageObjGetIccProfileDataDecoded) {
        const unsigned long iccBytes = api.imageObjGetIccProfileDataDecoded(obj, page, nullptr, 0ul);
        if (iccBytes >= 128ul && iccBytes <= icc_core::kMaximumProfileBytes) {
            std::vector<std::uint8_t> icc(static_cast<std::size_t>(iccBytes));
            const unsigned long written = api.imageObjGetIccProfileDataDecoded(
                obj, page, icc.data(), iccBytes);
            if (written == iccBytes && icc_core::IsCmykProfile(icc)) {
                return true;
            }
        }
    }
    return false;
}

void CollectImageObjectsInContainer(
    const PdfiumApi& api,
    FPDF_PAGEOBJECT formObj,
    int depth,
    std::unordered_set<FPDF_PAGEOBJECT>& visited,
    std::vector<FPDF_PAGEOBJECT>& outImages) {
    if (!formObj || depth > kMaxFormRecursionDepth) return;
    const int count = std::max(0, api.formObjCountObjects(formObj));
    for (int i = 0; i < count; ++i) {
        FPDF_PAGEOBJECT child = api.formObjGetObject(formObj, static_cast<unsigned long>(i));
        if (!child || !visited.insert(child).second) continue;
        const int type = api.pageObjGetType(child);
        if (type == FPDF_PAGEOBJ_IMAGE) {
            outImages.push_back(child);
        } else if (type == FPDF_PAGEOBJ_FORM) {
            CollectImageObjectsInContainer(api, child, depth + 1, visited, outImages);
        }
    }
}

std::vector<FPDF_PAGEOBJECT> CollectPageImageObjects(const PdfiumApi& api, FPDF_PAGE page) {
    std::vector<FPDF_PAGEOBJECT> images;
    std::unordered_set<FPDF_PAGEOBJECT> visited;
    const int count = std::max(0, api.pageCountObjects(page));
    for (int i = 0; i < count; ++i) {
        FPDF_PAGEOBJECT obj = api.pageGetObject(page, i);
        if (!obj || !visited.insert(obj).second) continue;
        const int type = api.pageObjGetType(obj);
        if (type == FPDF_PAGEOBJ_IMAGE) {
            images.push_back(obj);
        } else if (type == FPDF_PAGEOBJ_FORM) {
            CollectImageObjectsInContainer(api, obj, 1, visited, images);
        }
    }
    return images;
}

bool ExtractOpaquePixelsFromPdfBitmap(
    const PdfiumApi& api,
    FPDF_BITMAP bmp,
    bool needBgra32,
    UINT& outWidth,
    UINT& outHeight,
    std::vector<std::uint8_t>& outPixels,
    bool& outHasTransparency) {
    outWidth = 0u;
    outHeight = 0u;
    outPixels.clear();
    outHasTransparency = false;

    const int format = api.bitmapGetFormat(bmp);
    const int width = api.bitmapGetWidth(bmp);
    const int height = api.bitmapGetHeight(bmp);
    const int stride = api.bitmapGetStride(bmp);
    const auto* buffer = static_cast<const std::uint8_t*>(api.bitmapGetBuffer(bmp));
    if (width <= 0 || height <= 0 || stride <= 0 || !buffer) return false;
    if (format != FPDF_BITMAP_GRAY && format != FPDF_BITMAP_BGR &&
        format != FPDF_BITMAP_BGRx && format != FPDF_BITMAP_BGRA) {
        return false;
    }

    const std::size_t bytesPerSample =
        format == FPDF_BITMAP_GRAY ? 1u : (format == FPDF_BITMAP_BGR ? 3u : 4u);
    const std::uint64_t minRowBytes = static_cast<std::uint64_t>(width) * bytesPerSample;
    if (static_cast<std::uint64_t>(stride) < minRowBytes) return false;

    const std::uint64_t outChannels = needBgra32 ? 4ull : 3ull;
    const std::uint64_t totalOutBytes =
        static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * outChannels;
    if (totalOutBytes == 0u || totalOutBytes > UINT_MAX || totalOutBytes > SIZE_MAX) return false;

    if (format == FPDF_BITMAP_BGRA) {
        for (int y = 0; y < height; ++y) {
            const std::uint8_t* row = buffer + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
            for (int x = 0; x < width; ++x) {
                if (row[static_cast<std::size_t>(x) * 4u + 3u] < 255u) {
                    outHasTransparency = true;
                    return false;
                }
            }
        }
    }

    try {
        outPixels.resize(static_cast<std::size_t>(totalOutBytes));
    } catch (...) {
        return false;
    }

    const std::size_t outStride = static_cast<std::size_t>(width) * static_cast<std::size_t>(outChannels);
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* srcRow = buffer + static_cast<std::size_t>(y) * static_cast<std::size_t>(stride);
        std::uint8_t* dstRow = outPixels.data() + static_cast<std::size_t>(y) * outStride;
        for (int x = 0; x < width; ++x) {
            std::uint8_t b = 0u, g = 0u, r = 0u;
            if (format == FPDF_BITMAP_GRAY) {
                b = g = r = srcRow[x];
            } else if (format == FPDF_BITMAP_BGR) {
                const std::size_t off = static_cast<std::size_t>(x) * 3u;
                b = srcRow[off + 0u];
                g = srcRow[off + 1u];
                r = srcRow[off + 2u];
            } else {
                const std::size_t off = static_cast<std::size_t>(x) * 4u;
                b = srcRow[off + 0u];
                g = srcRow[off + 1u];
                r = srcRow[off + 2u];
            }
            const std::size_t dstOff = static_cast<std::size_t>(x) * static_cast<std::size_t>(outChannels);
            dstRow[dstOff + 0u] = b;
            dstRow[dstOff + 1u] = g;
            dstRow[dstOff + 2u] = r;
            if (needBgra32) dstRow[dstOff + 3u] = 255u;
        }
    }

    outWidth = static_cast<UINT>(width);
    outHeight = static_cast<UINT>(height);
    return true;
}

HRESULT EncodePdfImageJpeg(
    IWICImagingFactory* factory,
    UINT width,
    UINT height,
    const std::vector<std::uint8_t>& pixels,
    bool targetCmyk,
    IWICColorContext* srgbContext,
    IWICColorContext* cmykContext,
    std::vector<std::uint8_t>& outJpeg) {
    outJpeg.clear();
    if (!factory || width == 0u || height == 0u) return E_INVALIDARG;
    if (targetCmyk && (!srgbContext || !cmykContext)) return E_INVALIDARG;

    const UINT channels = targetCmyk ? 4u : 3u;
    const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * channels;
    const std::uint64_t bytes64 = stride64 * height;
    if (stride64 > UINT_MAX || bytes64 > UINT_MAX || pixels.size() < bytes64) return E_INVALIDARG;

    Microsoft::WRL::ComPtr<IWICBitmap> sourceBitmap;
    const WICPixelFormatGUID srcPixelFormat = targetCmyk
        ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    HRESULT hr = factory->CreateBitmapFromMemory(
        width, height, srcPixelFormat,
        static_cast<UINT>(stride64), static_cast<UINT>(bytes64),
        const_cast<BYTE*>(pixels.data()), sourceBitmap.GetAddressOf());
    if (FAILED(hr) || !sourceBitmap) return FAILED(hr) ? hr : E_FAIL;

    Microsoft::WRL::ComPtr<IWICBitmapSource> encodeSource = sourceBitmap;
    if (targetCmyk) {
        Microsoft::WRL::ComPtr<IWICColorTransform> transform;
        hr = factory->CreateColorTransformer(transform.GetAddressOf());
        if (SUCCEEDED(hr) && transform) {
            hr = transform->Initialize(
                sourceBitmap.Get(), srgbContext, cmykContext, GUID_WICPixelFormat32bppCMYK);
        }
        if (FAILED(hr) || !transform) return FAILED(hr) ? hr : E_FAIL;
        encodeSource = transform;
    }

    Microsoft::WRL::ComPtr<IStream> memStream;
    hr = CreateStreamOnHGlobal(nullptr, TRUE, memStream.GetAddressOf());
    if (FAILED(hr) || !memStream) return FAILED(hr) ? hr : E_FAIL;

    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.GetAddressOf());
    if (SUCCEEDED(hr) && encoder) {
        hr = encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache);
    }

    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    Microsoft::WRL::ComPtr<IPropertyBag2> props;
    if (SUCCEEDED(hr)) {
        hr = encoder->CreateNewFrame(frame.GetAddressOf(), props.GetAddressOf());
    }
    if (SUCCEEDED(hr) && props) {
        PROPBAG2 option{};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        VariantInit(&value);
        value.vt = VT_R4;
        value.fltVal = 0.95f;
        props->Write(1u, &option, &value);
        VariantClear(&value);
    }
    if (SUCCEEDED(hr)) hr = frame->Initialize(props.Get());
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    if (SUCCEEDED(hr)) {
        WICPixelFormatGUID outFmt = targetCmyk
            ? GUID_WICPixelFormat32bppCMYK : GUID_WICPixelFormat24bppBGR;
        hr = frame->SetPixelFormat(&outFmt);
        if (SUCCEEDED(hr) && !IsEqualGUID(outFmt, targetCmyk ? GUID_WICPixelFormat32bppCMYK : GUID_WICPixelFormat24bppBGR)) {
            hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        }
    }
    if (SUCCEEDED(hr) && targetCmyk && cmykContext) {
        IWICColorContext* contexts[1] = {cmykContext};
        hr = frame->SetColorContexts(1u, contexts);
    }
    if (SUCCEEDED(hr)) hr = frame->WriteSource(encodeSource.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) return hr;

    HGLOBAL global = nullptr;
    hr = GetHGlobalFromStream(memStream.Get(), &global);
    if (FAILED(hr) || !global) return FAILED(hr) ? hr : E_FAIL;
    const SIZE_T size = GlobalSize(global);
    const void* locked = GlobalLock(global);
    if (!locked || size == 0u) {
        if (locked) GlobalUnlock(global);
        return E_FAIL;
    }
    try {
        outJpeg.resize(static_cast<std::size_t>(size));
        std::memcpy(outJpeg.data(), locked, outJpeg.size());
    } catch (...) {
        GlobalUnlock(global);
        outJpeg.clear();
        return E_OUTOFMEMORY;
    }
    GlobalUnlock(global);
    return S_OK;
}

struct MemoryJpegAccess {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0u;
};

int __stdcall ReadMemoryJpegBlock(
    void* param,
    unsigned long position,
    unsigned char* pBuf,
    unsigned long size) {
    const auto* access = static_cast<const MemoryJpegAccess*>(param);
    if (!access || !access->data || !pBuf) return 0;
    const std::size_t pos = static_cast<std::size_t>(position);
    const std::size_t len = static_cast<std::size_t>(size);
    if (pos > access->size || len > access->size - pos) return 0;
    if (len > 0u) std::memcpy(pBuf, access->data + pos, len);
    return 1;
}

struct StreamFileWriter : FPDF_FILEWRITE {
    std::ofstream* stream = nullptr;
    bool writeError = false;
};

int __stdcall WritePdfBlock(
    FPDF_FILEWRITE* pThis,
    const void* pData,
    unsigned long size) {
    auto* writer = static_cast<StreamFileWriter*>(pThis);
    if (!writer || !writer->stream) return 0;
    if (size > 0ul) {
        writer->stream->write(static_cast<const char*>(pData), static_cast<std::streamsize>(size));
        if (!writer->stream->good()) {
            writer->writeError = true;
            return 0;
        }
    }
    return 1;
}

} // namespace

PdfImageColorProbeResult ProbePdfImageColorMode(
    const std::wstring& pdfPath,
    const std::atomic<bool>* cancel) {
    PdfImageColorProbeResult result{};
    std::vector<std::uint8_t> pdfBytes;
    if (!LoadPdfBytes(pdfPath, pdfBytes, result.error, cancel)) {
        return result;
    }

    std::wstring apiError;
    const auto api = PdfiumApi::Load(apiError);
    if (!api || !api->HasImageColorProbe()) {
        result.error = apiError.empty() ? L"PDFium 图像颜色检测接口不可用。" : apiError;
        return result;
    }

    PdfiumExecutionGuard guard;
    if (Cancelled(cancel)) {
        result.error = L"操作已取消。";
        return result;
    }

    qiewer::aiedit::detail::FPDF_DOCUMENT doc = api->loadMemDocument64(
        pdfBytes.data(), pdfBytes.size(), nullptr);
    if (!doc) {
        result.error = qiewer::aiedit::detail::DescribePdfiumError(*api, L"无法解析 PDF 文档");
        return result;
    }

    struct DocCloser {
        const PdfiumApi& api;
        FPDF_DOCUMENT doc;
        ~DocCloser() { if (doc) api.closeDocument(doc); }
    } docCloser{*api, doc};

    const int pageCount = std::max(0, api->getPageCount(doc));
    for (int p = 0; p < pageCount; ++p) {
        if (Cancelled(cancel)) {
            result.error = L"操作已取消。";
            return result;
        }
        qiewer::aiedit::detail::FPDF_PAGE page = api->loadPage(doc, p);
        if (!page) continue;
        struct PageCloser {
            const PdfiumApi& api;
            FPDF_PAGE page;
            ~PageCloser() { if (page) api.closePage(page); }
        } pageCloser{*api, page};

        const auto images = CollectPageImageObjects(*api, page);
        for (FPDF_PAGEOBJECT obj : images) {
            ++result.totalImages;
            FPDF_IMAGEOBJ_METADATA meta{};
            if (!api->imageObjGetImageMetadata(obj, page, &meta)) continue;
            if (IsPdfImageObjectCmyk(*api, page, obj, meta)) {
                ++result.cmykImages;
            }
            if (!(api->pageObjHasTransparency && api->pageObjHasTransparency(obj)) &&
                meta.width > 0u && meta.height > 0u && meta.bits_per_pixel != 1u) {
                ++result.convertibleImages;
            }
        }
    }

    result.succeeded = true;
    if (result.totalImages == 0u) {
        result.mode = PdfImageColorMode::NoImages;
    } else if (result.cmykImages > 0u) {
        result.mode = PdfImageColorMode::Cmyk;
    } else {
        result.mode = PdfImageColorMode::Rgb;
    }
    return result;
}

PdfImageColorConvertResult ConvertPdfImagesColorMode(
    const std::wstring& inputPdfPath,
    const std::wstring& outputPdfPath,
    bool targetCmyk,
    const std::vector<std::uint8_t>& cmykIccProfile,
    const std::atomic<bool>* cancel) {
    PdfImageColorConvertResult result{};
    if (outputPdfPath.empty()) {
        result.error = L"输出 PDF 路径无效。";
        return result;
    }
    if (targetCmyk && !icc_core::IsCmykProfile(cmykIccProfile)) {
        result.error = L"未找到可用的 CMYK 色彩配置文件，无法转换为 CMYK。";
        return result;
    }

    std::vector<std::uint8_t> pdfBytes;
    if (!LoadPdfBytes(inputPdfPath, pdfBytes, result.error, cancel)) {
        return result;
    }

    std::wstring apiError;
    const auto api = PdfiumApi::Load(apiError);
    if (!api || !api->HasImageColorConversion()) {
        result.error = apiError.empty() ? L"PDFium 图像颜色转换接口不可用。" : apiError;
        return result;
    }

    struct ComScope {
        bool uninit = false;
        ~ComScope() { if (uninit) CoUninitialize(); }
    } comScope{};
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(comHr)) comScope.uninit = true;
    if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) {
        result.error = L"无法初始化 COM/WIC 组件。";
        return result;
    }

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.GetAddressOf()))) || !factory) {
        result.error = L"无法创建 WIC 图像编码器。";
        return result;
    }

    Microsoft::WRL::ComPtr<IWICColorContext> srgbContext;
    Microsoft::WRL::ComPtr<IWICColorContext> cmykContext;
    if (targetCmyk) {
        if (FAILED(factory->CreateColorContext(srgbContext.GetAddressOf())) ||
            FAILED(srgbContext->InitializeFromExifColorSpace(1u)) ||
            FAILED(factory->CreateColorContext(cmykContext.GetAddressOf())) ||
            FAILED(cmykContext->InitializeFromMemory(
                cmykIccProfile.data(), static_cast<UINT>(cmykIccProfile.size())))) {
            result.error = L"无法初始化 CMYK 色彩配置文件上下文。";
            return result;
        }
    }

    PdfiumExecutionGuard guard;
    if (Cancelled(cancel)) {
        result.error = L"操作已取消。";
        return result;
    }

    FPDF_DOCUMENT doc = api->loadMemDocument64(pdfBytes.data(), pdfBytes.size(), nullptr);
    if (!doc) {
        result.error = qiewer::aiedit::detail::DescribePdfiumError(*api, L"无法解析 PDF 文档");
        return result;
    }
    struct DocCloser {
        const PdfiumApi& api;
        FPDF_DOCUMENT doc;
        ~DocCloser() { if (doc) api.closeDocument(doc); }
    } docCloser{*api, doc};

    const int pageCount = std::max(0, api->getPageCount(doc));
    for (int p = 0; p < pageCount; ++p) {
        if (Cancelled(cancel)) {
            result.error = L"操作已取消。";
            return result;
        }
        FPDF_PAGE page = api->loadPage(doc, p);
        if (!page) continue;
        struct PageCloser {
            const PdfiumApi& api;
            FPDF_PAGE page;
            ~PageCloser() { if (page) api.closePage(page); }
        } pageCloser{*api, page};

        const auto images = CollectPageImageObjects(*api, page);
        bool pageModified = false;
        for (FPDF_PAGEOBJECT obj : images) {
            if (Cancelled(cancel)) {
                result.error = L"操作已取消。";
                return result;
            }
            if (api->pageObjHasTransparency && api->pageObjHasTransparency(obj)) {
                ++result.skippedTransparentCount;
                continue;
            }
            FPDF_IMAGEOBJ_METADATA meta{};
            if (!api->imageObjGetImageMetadata(obj, page, &meta) ||
                meta.width == 0u || meta.height == 0u || meta.bits_per_pixel == 1u) {
                ++result.skippedOtherCount;
                continue;
            }
            const bool isCmyk = IsPdfImageObjectCmyk(*api, page, obj, meta);
            if ((targetCmyk && isCmyk) || (!targetCmyk && !isCmyk)) {
                continue;
            }

            FPDF_BITMAP bmp = api->imageObjGetRenderedBitmap
                ? api->imageObjGetRenderedBitmap(doc, page, obj) : nullptr;
            if (!bmp && api->imageObjGetBitmap) bmp = api->imageObjGetBitmap(obj);
            if (!bmp) {
                ++result.skippedOtherCount;
                continue;
            }
            struct BitmapCloser {
                const PdfiumApi& api;
                FPDF_BITMAP bmp;
                ~BitmapCloser() { if (bmp) api.bitmapDestroy(bmp); }
            } bmpCloser{*api, bmp};

            UINT pxW = 0u, pxH = 0u;
            std::vector<std::uint8_t> pixels;
            bool hasTransparency = false;
            if (!ExtractOpaquePixelsFromPdfBitmap(
                    *api, bmp, targetCmyk, pxW, pxH, pixels, hasTransparency)) {
                if (hasTransparency) ++result.skippedTransparentCount;
                else ++result.skippedOtherCount;
                continue;
            }

            std::vector<std::uint8_t> jpegBytes;
            if (FAILED(EncodePdfImageJpeg(
                    factory.Get(), pxW, pxH, pixels, targetCmyk,
                    srgbContext.Get(), cmykContext.Get(), jpegBytes)) ||
                jpegBytes.empty() ||
                jpegBytes.size() > static_cast<std::size_t>((std::numeric_limits<unsigned long>::max)())) {
                ++result.skippedOtherCount;
                continue;
            }

            MemoryJpegAccess access{jpegBytes.data(), jpegBytes.size()};
            FPDF_FILEACCESS fileAccess{};
            fileAccess.m_FileLen = static_cast<unsigned long>(access.size);
            fileAccess.m_GetBlock = &ReadMemoryJpegBlock;
            fileAccess.m_Param = &access;
            FPDF_PAGE pageHandle = page;
            if (!api->imageObjLoadJpegFileInline(&pageHandle, 1, obj, &fileAccess)) {
                ++result.skippedOtherCount;
                continue;
            }
            pageModified = true;
            ++result.convertedCount;
        }
        if (pageModified) {
            if (!api->pageGenerateContent(page)) {
                result.error = qiewer::aiedit::detail::DescribePdfiumError(
                    *api, L"无法更新 PDF 页面内容流");
                return result;
            }
        }
    }

    if (result.convertedCount == 0u) {
        if (result.skippedTransparentCount > 0u && result.skippedOtherCount == 0u) {
            result.error = L"PDF 中的图片均含透明通道或蒙版，为避免破坏排版已跳过转换。";
        } else {
            result.error = L"PDF 中没有可转换的图片对象。";
        }
        return result;
    }

    std::error_code ec;
    const std::filesystem::path outPath(outputPdfPath);
    if (!outPath.parent_path().empty()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
    }
    std::ofstream outStream(outPath, std::ios::binary | std::ios::trunc);
    if (!outStream) {
        result.error = L"无法创建临时 PDF 输出文件。";
        return result;
    }
    StreamFileWriter writer{};
    writer.version = 1;
    writer.WriteBlock = &WritePdfBlock;
    writer.stream = &outStream;
    const int saved = api->saveAsCopy(doc, &writer, 0ul);
    outStream.flush();
    const bool streamOk = outStream.good();
    outStream.close();
    if (!saved || writer.writeError || !streamOk) {
        std::filesystem::remove(outPath, ec);
        result.error = qiewer::aiedit::detail::DescribePdfiumError(*api, L"保存转换后的 PDF 失败");
        return result;
    }

    result.succeeded = true;
    return result;
}

} // namespace fasticc
