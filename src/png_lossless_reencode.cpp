#include "png_lossless_reencode.h"

#include "file_handle_stream.h"
#include "png_structure.h"

#ifdef _WIN32

#include <wincodecsdk.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <vector>

namespace fasticc {
namespace {

template <typename T>
void SafeReleasePtr(T*& value) noexcept {
    if (value != nullptr) {
        value->Release();
        value = nullptr;
    }
}

bool CopyFileRange(
    HANDLE input,
    HANDLE output,
    std::uint64_t offset,
    std::uint64_t bytes,
    const std::function<bool()>& cancelled) {
    if (input == INVALID_HANDLE_VALUE || input == nullptr ||
        output == INVALID_HANDLE_VALUE || output == nullptr) return false;
    LARGE_INTEGER position{};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(input, position, nullptr, FILE_BEGIN)) return false;
    std::vector<char> buffer;
    try {
        buffer.resize(1024u * 1024u);
    } catch (...) {
        return false;
    }
    while (bytes > 0u) {
        if (cancelled && cancelled()) return false;
        const DWORD request = static_cast<DWORD>((std::min)(
            bytes, static_cast<std::uint64_t>(buffer.size())));
        DWORD actual = 0u;
        if (!ReadFile(input, buffer.data(), request, &actual, nullptr) ||
            actual != request) return false;
        std::size_t writtenTotal = 0u;
        while (writtenTotal < actual) {
            if (cancelled && cancelled()) return false;
            const DWORD writeRequest = static_cast<DWORD>(actual - writtenTotal);
            DWORD written = 0u;
            if (!WriteFile(output, buffer.data() + writtenTotal, writeRequest,
                    &written, nullptr) || written == 0u) return false;
            writtenTotal += written;
        }
        bytes -= actual;
    }
    return true;
}

bool CopyFileRange(
    std::ifstream& input,
    HANDLE output,
    std::uint64_t offset,
    std::uint64_t bytes,
    const std::function<bool()>& cancelled) {
    if (output == INVALID_HANDLE_VALUE || output == nullptr) return false;
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!input) return false;
    std::vector<char> buffer;
    try {
        buffer.resize(1024u * 1024u);
    } catch (...) {
        return false;
    }
    while (bytes > 0u) {
        if (cancelled && cancelled()) return false;
        const std::size_t count = static_cast<std::size_t>(
            std::min<std::uint64_t>(bytes, buffer.size()));
        input.read(buffer.data(), static_cast<std::streamsize>(count));
        if (input.gcount() != static_cast<std::streamsize>(count)) return false;
        std::size_t writtenTotal = 0u;
        while (writtenTotal < count) {
            if (cancelled && cancelled()) return false;
            const DWORD request = static_cast<DWORD>(count - writtenTotal);
            DWORD written = 0u;
            if (!WriteFile(output, buffer.data() + writtenTotal, request, &written, nullptr) ||
                written == 0u) return false;
            writtenTotal += written;
        }
        bytes -= count;
    }
    return true;
}

HRESULT PngStructureStatusToHresult(PngStructureStatus status) {
    switch (status) {
        case PngStructureStatus::Ok:
            return S_OK;
        case PngStructureStatus::Cancelled:
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        case PngStructureStatus::UnknownCriticalChunk:
        case PngStructureStatus::UnsafeUnknownAncillaryChunk:
            return WINCODEC_ERR_UNSUPPORTEDOPERATION;
        default:
            return WINCODEC_ERR_BADIMAGE;
    }
}

HRESULT SplicePngIdatPreservingChunks(
    const std::wstring& sourcePath,
    const PngStructureInfo& sourceStructure,
    HANDLE candidate,
    HANDLE output,
    const std::function<bool()>& cancelled) {
    if (candidate == INVALID_HANDLE_VALUE || candidate == nullptr) {
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
    }
    LARGE_INTEGER beginning{};
    if (!SetFilePointerEx(candidate, beginning, nullptr, FILE_BEGIN)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    PngStructureInfo candidateStructure;
    FileHandleInputStreamBuf candidateBuffer(candidate);
    std::istream candidateStream(&candidateBuffer);
    const auto candidateStatus = ReadValidatedPngStructure(
        candidateStream, candidateStructure, cancelled);
    if (candidateStatus != PngStructureStatus::Ok) {
        return PngStructureStatusToHresult(candidateStatus);
    }
    if (sourceStructure.animated || candidateStructure.animated ||
        sourceStructure.ihdr != candidateStructure.ihdr) {
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    std::vector<PngChunkRecord> candidateIdat;
    for (const auto& chunk : candidateStructure.chunks) {
        if (chunk.type == std::array<char, 4>{'I', 'D', 'A', 'T'}) candidateIdat.push_back(chunk);
    }
    if (candidateIdat.empty()) return WINCODEC_ERR_BADIMAGE;

    std::ifstream source(std::filesystem::path(sourcePath), std::ios::binary);
    if (!source || output == INVALID_HANDLE_VALUE || output == nullptr)
        return HRESULT_FROM_WIN32(ERROR_OPEN_FAILED);
    if (!SetFilePointerEx(output, beginning, nullptr, FILE_BEGIN) ||
        !SetEndOfFile(output)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    if (!CopyFileRange(source, output, 0u, 8u, cancelled)) return E_FAIL;

    bool insertedIdat = false;
    for (const auto& chunk : sourceStructure.chunks) {
        if (cancelled && cancelled()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        const bool isIdat = chunk.type == std::array<char, 4>{'I', 'D', 'A', 'T'};
        if (isIdat) {
            if (!insertedIdat) {
                for (const auto& idat : candidateIdat) {
                    const std::uint64_t total = static_cast<std::uint64_t>(idat.length) + 12u;
                    if (!CopyFileRange(candidate, output, idat.offset, total, cancelled)) return E_FAIL;
                }
                insertedIdat = true;
            }
            continue;
        }
        const std::uint64_t total = static_cast<std::uint64_t>(chunk.length) + 12u;
        if (!CopyFileRange(source, output, chunk.offset, total, cancelled)) return E_FAIL;
    }
    if (!insertedIdat || !FlushFileBuffers(output)) return E_FAIL;
    return S_OK;
}

bool VerifyPngNativePixelsExact(
    const std::wstring& sourcePath,
    const std::wstring& candidatePath,
    IWICImagingFactory* factory,
    const std::function<bool()>& cancelled,
    HANDLE candidateOwnedHandle = INVALID_HANDLE_VALUE) {
    if (!factory) return false;
    IWICBitmapDecoder* sourceDecoder = nullptr;
    IWICBitmapDecoder* candidateDecoder = nullptr;
    IWICBitmapFrameDecode* sourceFrame = nullptr;
    IWICBitmapFrameDecode* candidateFrame = nullptr;
    IWICComponentInfo* componentInfo = nullptr;
    IWICPixelFormatInfo* pixelInfo = nullptr;
    IWICPalette* sourcePalette = nullptr;
    IWICPalette* candidatePalette = nullptr;
    bool exact = false;

    HRESULT hr = factory->CreateDecoderFromFilename(
        sourcePath.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnLoad, &sourceDecoder);
    IStream* candidateStream = nullptr;
    if (SUCCEEDED(hr) && candidateOwnedHandle != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER beginning{};
        if (!SetFilePointerEx(candidateOwnedHandle, beginning, nullptr, FILE_BEGIN)) {
            hr = HRESULT_FROM_WIN32(GetLastError());
        } else {
            candidateStream = new (std::nothrow) FileHandleStream(candidateOwnedHandle);
            hr = candidateStream ? factory->CreateDecoderFromStream(candidateStream, nullptr,
                WICDecodeMetadataCacheOnLoad, &candidateDecoder) : E_OUTOFMEMORY;
        }
    } else if (SUCCEEDED(hr)) {
        hr = factory->CreateDecoderFromFilename(candidatePath.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnLoad, &candidateDecoder);
    }
    if (SUCCEEDED(hr)) hr = sourceDecoder->GetFrame(0, &sourceFrame);
    if (SUCCEEDED(hr)) hr = candidateDecoder->GetFrame(0, &candidateFrame);

    UINT sourceWidth = 0u, sourceHeight = 0u, candidateWidth = 0u, candidateHeight = 0u;
    WICPixelFormatGUID sourceFormat{}, candidateFormat{};
    if (SUCCEEDED(hr)) hr = sourceFrame->GetSize(&sourceWidth, &sourceHeight);
    if (SUCCEEDED(hr)) hr = candidateFrame->GetSize(&candidateWidth, &candidateHeight);
    if (SUCCEEDED(hr)) hr = sourceFrame->GetPixelFormat(&sourceFormat);
    if (SUCCEEDED(hr)) hr = candidateFrame->GetPixelFormat(&candidateFormat);
    if (SUCCEEDED(hr) && (sourceWidth != candidateWidth || sourceHeight != candidateHeight ||
            !IsEqualGUID(sourceFormat, candidateFormat))) hr = E_FAIL;

    UINT bitsPerPixel = 0u;
    if (SUCCEEDED(hr)) hr = factory->CreateComponentInfo(sourceFormat, &componentInfo);
    if (SUCCEEDED(hr)) hr = componentInfo->QueryInterface(IID_PPV_ARGS(&pixelInfo));
    if (SUCCEEDED(hr)) hr = pixelInfo->GetBitsPerPixel(&bitsPerPixel);
    if (SUCCEEDED(hr) && bitsPerPixel == 0u) hr = E_FAIL;

    std::uint64_t rowBytes64 = 0u;
    if (SUCCEEDED(hr)) {
        rowBytes64 = (static_cast<std::uint64_t>(sourceWidth) * bitsPerPixel + 7u) / 8u;
        if (rowBytes64 == 0u || rowBytes64 > std::numeric_limits<UINT>::max()) hr = E_OUTOFMEMORY;
    }
    const UINT stride = SUCCEEDED(hr) ? static_cast<UINT>(rowBytes64) : 0u;
    constexpr UINT kRowsPerChunk = 16u;
    std::vector<BYTE> sourceRows;
    std::vector<BYTE> candidateRows;
    if (SUCCEEDED(hr)) {
        const std::uint64_t bufferBytes = static_cast<std::uint64_t>(stride) * kRowsPerChunk;
        if (bufferBytes > std::numeric_limits<UINT>::max()) hr = E_OUTOFMEMORY;
        else {
            try {
                sourceRows.resize(static_cast<std::size_t>(bufferBytes));
                candidateRows.resize(static_cast<std::size_t>(bufferBytes));
            } catch (...) { hr = E_OUTOFMEMORY; }
        }
    }
    for (UINT y = 0u; SUCCEEDED(hr) && y < sourceHeight; y += kRowsPerChunk) {
        if (cancelled && cancelled()) { hr = HRESULT_FROM_WIN32(ERROR_CANCELLED); break; }
        const UINT rows = (std::min)(kRowsPerChunk, sourceHeight - y);
        const UINT bytes = stride * rows;
        WICRect rect{0, static_cast<INT>(y), static_cast<INT>(sourceWidth), static_cast<INT>(rows)};
        hr = sourceFrame->CopyPixels(&rect, stride, bytes, sourceRows.data());
        if (SUCCEEDED(hr)) hr = candidateFrame->CopyPixels(&rect, stride, bytes, candidateRows.data());
        if (SUCCEEDED(hr) && std::memcmp(sourceRows.data(), candidateRows.data(), bytes) != 0) hr = E_FAIL;
    }

    if (SUCCEEDED(hr) && SUCCEEDED(factory->CreatePalette(&sourcePalette)) && sourcePalette &&
        SUCCEEDED(factory->CreatePalette(&candidatePalette)) && candidatePalette) {
        const HRESULT sourcePaletteHr = sourceFrame->CopyPalette(sourcePalette);
        const HRESULT candidatePaletteHr = candidateFrame->CopyPalette(candidatePalette);
        if (SUCCEEDED(sourcePaletteHr) != SUCCEEDED(candidatePaletteHr)) {
            hr = E_FAIL;
        } else if (SUCCEEDED(sourcePaletteHr)) {
            UINT sourceCount = 0u, candidateCount = 0u;
            if (FAILED(sourcePalette->GetColorCount(&sourceCount)) ||
                FAILED(candidatePalette->GetColorCount(&candidateCount)) ||
                sourceCount != candidateCount) {
                hr = E_FAIL;
            } else if (sourceCount > 0u) {
                std::vector<WICColor> sourceColors(sourceCount), candidateColors(candidateCount);
                UINT sourceActual = 0u, candidateActual = 0u;
                if (FAILED(sourcePalette->GetColors(sourceCount, sourceColors.data(), &sourceActual)) ||
                    FAILED(candidatePalette->GetColors(candidateCount, candidateColors.data(), &candidateActual)) ||
                    sourceActual != candidateActual || sourceActual != sourceCount ||
                    std::memcmp(sourceColors.data(), candidateColors.data(),
                        static_cast<std::size_t>(sourceCount) * sizeof(WICColor)) != 0) {
                    hr = E_FAIL;
                }
            }
        }
    }
    exact = SUCCEEDED(hr);

    SafeReleasePtr(candidatePalette);
    SafeReleasePtr(sourcePalette);
    SafeReleasePtr(pixelInfo);
    SafeReleasePtr(componentInfo);
    SafeReleasePtr(candidateFrame);
    SafeReleasePtr(sourceFrame);
    SafeReleasePtr(candidateDecoder);
    SafeReleasePtr(candidateStream);
    SafeReleasePtr(sourceDecoder);
    return exact;
}

}  // namespace

HRESULT ReencodePngNativeLossless(
    const std::wstring& sourcePath,
    const std::wstring& outputPath,
    IWICImagingFactory* factory,
    const std::function<bool()>& cancelled,
    FileIdentityRecord* outIdentity) {
    if (outIdentity) *outIdentity = {};
    if (!factory || sourcePath.empty() || outputPath.empty()) return E_INVALIDARG;
    PngStructureInfo sourceStructure;
    const auto sourceStructureStatus = ReadValidatedPngStructure(
        std::filesystem::path(sourcePath), sourceStructure, cancelled);
    if (sourceStructureStatus != PngStructureStatus::Ok) {
        return PngStructureStatusToHresult(sourceStructureStatus);
    }
    if (sourceStructure.animated) return WINCODEC_ERR_UNSUPPORTEDOPERATION;
    const std::wstring stagingPath = outputPath + L".wicstage";
    auto abandonCreatedFile = [](HANDLE& file) noexcept {
        if (file == INVALID_HANDLE_VALUE) return;
        FILE_DISPOSITION_INFO disposition{};
        disposition.DeleteFile = TRUE;
        SetFileInformationByHandle(
            file, FileDispositionInfo, &disposition, sizeof(disposition));
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
    };

    HANDLE stagingCreator = CreateFileW(
        stagingPath.c_str(),
        GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (stagingCreator == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    const FileIdentityRecord stagingIdentity =
        QueryFileHandleIdentity(stagingCreator);
    if (!stagingIdentity.valid || !stagingIdentity.hasStableFileId) {
        abandonCreatedFile(stagingCreator);
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* sourceFrame = nullptr;
    IWICStream* stream = nullptr;
    IStream* stagingFileStream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* outputFrame = nullptr;
    IPropertyBag2* properties = nullptr;
    IWICPalette* palette = nullptr;

    HRESULT hr = factory->CreateDecoderFromFilename(
        sourcePath.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnLoad, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &sourceFrame);
    UINT width = 0u, height = 0u;
    WICPixelFormatGUID sourceFormat{};
    if (SUCCEEDED(hr)) hr = sourceFrame->GetSize(&width, &height);
    if (SUCCEEDED(hr)) hr = sourceFrame->GetPixelFormat(&sourceFormat);
    if (SUCCEEDED(hr) && (width == 0u || height == 0u)) hr = WINCODEC_ERR_BADIMAGE;
    if (SUCCEEDED(hr) && cancelled && cancelled()) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) {
        stagingFileStream = new (std::nothrow) FileHandleStream(stagingCreator);
        if (!stagingFileStream) hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr)) hr = stream->InitializeFromIStream(stagingFileStream);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&outputFrame, &properties);
    if (SUCCEEDED(hr) && properties) {
        PROPBAG2 interlaceOption{};
        interlaceOption.pstrName = const_cast<LPOLESTR>(L"InterlaceOption");
        VARIANT interlaceValue{};
        VariantInit(&interlaceValue);
        interlaceValue.vt = VT_BOOL;
        interlaceValue.boolVal = sourceStructure.interlaced() ? VARIANT_TRUE : VARIANT_FALSE;
        hr = properties->Write(1u, &interlaceOption, &interlaceValue);
        VariantClear(&interlaceValue);
        if (SUCCEEDED(hr)) {
            PROPBAG2 filterOption{};
            filterOption.pstrName = const_cast<LPOLESTR>(L"FilterOption");
            VARIANT filterValue{};
            VariantInit(&filterValue);
            filterValue.vt = VT_UI1;
            filterValue.bVal = static_cast<BYTE>(WICPngFilterAdaptive);
            properties->Write(1u, &filterOption, &filterValue);
            VariantClear(&filterValue);
        }
    } else if (SUCCEEDED(hr) && sourceStructure.interlaced()) {
        hr = WINCODEC_ERR_UNSUPPORTEDOPERATION;
    }
    if (SUCCEEDED(hr)) hr = outputFrame->Initialize(properties);
    if (SUCCEEDED(hr)) hr = outputFrame->SetSize(width, height);

    WICPixelFormatGUID outputFormat = sourceFormat;
    if (SUCCEEDED(hr)) hr = outputFrame->SetPixelFormat(&outputFormat);
    if (SUCCEEDED(hr) && !IsEqualGUID(sourceFormat, outputFormat)) {
        hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    if (SUCCEEDED(hr) && SUCCEEDED(factory->CreatePalette(&palette)) && palette) {
        const HRESULT paletteHr = sourceFrame->CopyPalette(palette);
        if (SUCCEEDED(paletteHr)) hr = outputFrame->SetPalette(palette);
    }
    if (SUCCEEDED(hr) && cancelled && cancelled()) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);

    IWICComponentInfo* componentInfo = nullptr;
    IWICPixelFormatInfo* pixelInfo = nullptr;
    UINT bitsPerPixel = 0u;
    if (SUCCEEDED(hr)) hr = factory->CreateComponentInfo(sourceFormat, &componentInfo);
    if (SUCCEEDED(hr)) hr = componentInfo->QueryInterface(IID_PPV_ARGS(&pixelInfo));
    if (SUCCEEDED(hr)) hr = pixelInfo->GetBitsPerPixel(&bitsPerPixel);
    std::uint64_t stride64 = 0u;
    if (SUCCEEDED(hr)) {
        stride64 = (static_cast<std::uint64_t>(width) * bitsPerPixel + 7u) / 8u;
        if (stride64 == 0u || stride64 > std::numeric_limits<UINT>::max()) hr = E_OUTOFMEMORY;
    }
    const UINT stride = SUCCEEDED(hr) ? static_cast<UINT>(stride64) : 0u;
    constexpr UINT kEncodeRowsPerChunk = 16u;
    std::vector<BYTE> nativeRows;
    if (SUCCEEDED(hr)) {
        const std::uint64_t maxBytes =
            static_cast<std::uint64_t>(stride) * kEncodeRowsPerChunk;
        if (maxBytes > std::numeric_limits<UINT>::max()) {
            hr = E_OUTOFMEMORY;
        } else {
            try { nativeRows.resize(static_cast<std::size_t>(maxBytes)); }
            catch (...) { hr = E_OUTOFMEMORY; }
        }
    }
    for (UINT y = 0u; SUCCEEDED(hr) && y < height; y += kEncodeRowsPerChunk) {
        if (cancelled && cancelled()) {
            hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
            break;
        }
        const UINT rows = (std::min)(kEncodeRowsPerChunk, height - y);
        const UINT bytes = stride * rows;
        WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rows)};
        hr = sourceFrame->CopyPixels(&rect, stride, bytes, nativeRows.data());
        if (SUCCEEDED(hr)) {
            hr = outputFrame->WritePixels(rows, stride, bytes, nativeRows.data());
        }
    }
    SafeReleasePtr(pixelInfo);
    SafeReleasePtr(componentInfo);
    if (SUCCEEDED(hr)) hr = outputFrame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (SUCCEEDED(hr) && cancelled && cancelled()) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);

    SafeReleasePtr(palette);
    SafeReleasePtr(properties);
    SafeReleasePtr(outputFrame);
    SafeReleasePtr(encoder);
    SafeReleasePtr(stream);
    SafeReleasePtr(stagingFileStream);
    SafeReleasePtr(sourceFrame);
    SafeReleasePtr(decoder);

    const bool grayAlphaFallback =
        sourceStructure.ihdr[9] == 4u &&
        (SUCCEEDED(hr) || hr == WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
    HANDLE outputCreator = INVALID_HANDLE_VALUE;
    if (SUCCEEDED(hr) || grayAlphaFallback) {
        outputCreator = CreateFileW(
            outputPath.c_str(),
            GENERIC_READ | GENERIC_WRITE | DELETE | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (outputCreator == INVALID_HANDLE_VALUE) {
            hr = HRESULT_FROM_WIN32(GetLastError());
        } else {
            const FileIdentityRecord createdIdentity =
                QueryFileHandleIdentity(outputCreator);
            if (!createdIdentity.valid || !createdIdentity.hasStableFileId) {
                hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            } else if (grayAlphaFallback) {
                std::ifstream source(std::filesystem::path(sourcePath), std::ios::binary);
                source.seekg(0, std::ios::end);
                const std::streamoff sourceSize = source.tellg();
                if (!source || sourceSize <= 0) {
                    hr = HRESULT_FROM_WIN32(ERROR_OPEN_FAILED);
                } else {
                    LARGE_INTEGER beginning{};
                    const bool positioned =
                        SetFilePointerEx(outputCreator, beginning, nullptr, FILE_BEGIN) &&
                        SetEndOfFile(outputCreator);
                    const bool copied = positioned && CopyFileRange(
                        source, outputCreator, 0u,
                        static_cast<std::uint64_t>(sourceSize), cancelled);
                    if (!copied) {
                        hr = (cancelled && cancelled())
                            ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_FAIL;
                    } else if (!FlushFileBuffers(outputCreator)) {
                        hr = HRESULT_FROM_WIN32(GetLastError());
                    } else {
                        hr = S_OK;
                    }
                }
            } else {
                if (!VerifyPngNativePixelsExact(sourcePath, stagingPath, factory, cancelled, stagingCreator)) {
                    hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
                } else {
                    hr = SplicePngIdatPreservingChunks(
                        sourcePath, sourceStructure, stagingCreator, outputCreator, cancelled);
                }
            }
        }
    }

    if (SUCCEEDED(hr) && outputCreator != INVALID_HANDLE_VALUE) {
        if (!FlushFileBuffers(outputCreator)) {
            hr = HRESULT_FROM_WIN32(GetLastError());
        } else {
            const FileIdentityRecord committed =
                QueryFileHandleIdentity(outputCreator);
            if (!committed.valid || !committed.hasStableFileId || committed.fileSize == 0u) {
                hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            } else if (outIdentity) {
                *outIdentity = committed;
            }
        }
    }
    if (outputCreator != INVALID_HANDLE_VALUE) {
        if (FAILED(hr)) abandonCreatedFile(outputCreator);
        else {
            CloseHandle(outputCreator);
            outputCreator = INVALID_HANDLE_VALUE;
        }
    }
    abandonCreatedFile(stagingCreator);
    if (FAILED(hr) && outIdentity) *outIdentity = {};
    return hr;
}

}  // namespace fasticc

#endif  // _WIN32
