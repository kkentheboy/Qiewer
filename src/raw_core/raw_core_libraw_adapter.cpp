#include "raw_core/raw_core_libraw_adapter.h"
#include "raw_core/raw_core_cuda_driver.h"
#include "raw_core/raw_core_surface.h"
#include "raw_orientation.h"
#include "raw_white_balance.h"

#include <windows.h>
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4251)  // LibRaw public DLL types expose STL members.
#endif
#include <libraw/libraw.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fasticc::rawcore {
namespace {

using qiewer::raw::RawCoreStatus;
using cuda_backend::RawCudaMetrics;

std::wstring EnvironmentValue(const wchar_t* name) {
    const DWORD length = GetEnvironmentVariableW(name, nullptr, 0u);
    if (length <= 1u) return {};
    std::wstring value(length, L'\0');
    const DWORD copied = GetEnvironmentVariableW(name, value.data(), length);
    if (copied == 0u || copied >= length) return {};
    value.resize(copied);
    return value;
}

bool EnvironmentEnabled(const wchar_t* name) noexcept {
    const std::wstring value = EnvironmentValue(name);
    return value == L"1" || value == L"true" || value == L"TRUE" || value == L"on" || value == L"ON";
}

std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int required = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) return {};
    std::string output(static_cast<std::size_t>(required), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        output.data(), required, nullptr, nullptr);
    return output;
}

std::string CsvField(std::string value) {
    std::string escaped;
    escaped.reserve(value.size() + 2u);
    escaped.push_back('"');
    for (char ch : value) {
        if (ch == '"') escaped.push_back('"');
        escaped.push_back(ch);
    }
    escaped.push_back('"');
    return escaped;
}

const char* StatusName(RawCoreStatus status) noexcept {
    switch (status) {
        case RawCoreStatus::Ok: return "ok";
        case RawCoreStatus::Unsupported: return "unsupported";
        case RawCoreStatus::InvalidInput: return "invalid";
        case RawCoreStatus::InvalidOutput: return "invalid_output";
    }
    return "unknown";
}

std::wstring ShadowLogPath() {
    std::wstring configured = EnvironmentValue(L"QIEWER_RAW_CORE_SHADOW_LOG");
    if (!configured.empty()) return configured;
    std::wstring local = EnvironmentValue(L"LOCALAPPDATA");
    if (local.empty()) return {};
    std::filesystem::path folder = std::filesystem::path(local) / L"Qiewer" / L"RawCache";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error) return {};
    return (folder / L"raw_core_shadow.csv").wstring();
}

void AppendLine(const std::wstring& path, const char* header, const std::string& line) noexcept {
    if (path.empty()) return;
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    const bool empty = GetFileSizeEx(file, &size) && size.QuadPart == 0;
    DWORD written = 0u;
    if (empty && header) {
        WriteFile(file, header, static_cast<DWORD>(std::char_traits<char>::length(header)), &written, nullptr);
    }
    WriteFile(file, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(file);
}

void AppendShadowCsvLine(const std::string& line) noexcept {
    static constexpr char kHeader[] =
        "source,status,width,height,capture_us,core_us,working_bytes,clipped,recovered,legacy_width,legacy_height,"
        "legacy_dims_match,pixel_mae,pixel_rmse,pixel_max_abs,mean_r_delta,mean_g_delta,mean_b_delta,detail\r\n";
    AppendLine(ShadowLogPath(), kHeader, line);
}

void AppendGpuCsv(const char* backend,
                  std::uint64_t captureMicros,
                  std::uint64_t coreMicros,
                  const RawCudaMetrics& metrics,
                  const std::string& detail) noexcept {
    const std::wstring path = EnvironmentValue(L"QIEWER_RAW_CORE_GPU_LOG");
    if (path.empty()) return;
    static constexpr char kHeader[] =
        "backend,capture_us,core_us,upload_us,kernel_us,download_us,workspace_bytes,budget_bytes,workspace_reused,uploads,downloads,detail\r\n";
    std::ostringstream line;
    line << backend << ',' << captureMicros << ',' << coreMicros << ','
         << metrics.uploadMicros << ',' << metrics.kernelMicros << ',' << metrics.downloadMicros << ','
         << metrics.workspaceBytes << ',' << metrics.budgetBytes << ',' << (metrics.workspaceReused ? 1 : 0) << ','
         << metrics.uploadCount << ',' << metrics.downloadCount << ',' << CsvField(detail) << "\r\n";
    AppendLine(path, kHeader, line.str());
}

bool BuildFrame(const libraw_data_t& raw, qiewer::raw::RawFrame& frame, RawCoreInputDiagnostics& input, std::string& error) {
    const libraw_rawdata_t& rawData = raw.rawdata;
    const libraw_image_sizes_t& sizes = rawData.sizes;
    const libraw_iparams_t& idata = rawData.iparams;
    const libraw_colordata_t& color = rawData.color;
    input = {};
    input.cfaFilters = idata.filters;
    input.colors = idata.colors;
    input.classicBayer = idata.filters != 0u && idata.filters >= 1000u && idata.colors >= 3;
    std::array<float, 4> diagnosticCamera{{
        color.cam_mul[0], color.cam_mul[1], color.cam_mul[2], color.cam_mul[3]}};
    std::array<float, 4> diagnosticFallback{{
        color.pre_mul[0], color.pre_mul[1], color.pre_mul[2], color.pre_mul[3]}};
    input.cameraWhiteBalanceValid = qiewer::raw::NormalizeCameraWhiteBalance(diagnosticCamera);
    input.fallbackWhiteBalanceValid = qiewer::raw::NormalizeCameraWhiteBalance(diagnosticFallback);
    input.cameraMatrixUsable = true;
    for (std::size_t row = 0; row < 3u; ++row) {
        float rowEnergy = 0.0f;
        for (std::size_t col = 0; col < 4u; ++col) {
            const float value = color.rgb_cam[row][col];
            if (!std::isfinite(value)) { input.cameraMatrixUsable = false; break; }
            rowEnergy += std::abs(value);
        }
        if (rowEnergy <= 1.0e-6f) input.cameraMatrixUsable = false;
    }
    if (!rawData.raw_image) {
        error = "raw_image unavailable (non-Bayer/unsupported unpack layout)";
        return false;
    }
    if (idata.filters == 0u || idata.filters < 1000u || idata.colors < 3) {
        error = "unsupported CFA; RawCore production accepts classic Bayer only";
        return false;
    }
    if (color.cblack[4] != 0u || color.cblack[5] != 0u) {
        error = "pattern black level requires legacy fallback";
        return false;
    }
    const std::uint32_t width = std::min<std::uint32_t>(sizes.width,
        sizes.raw_width > sizes.left_margin ? sizes.raw_width - sizes.left_margin : 0u);
    const std::uint32_t height = std::min<std::uint32_t>(sizes.height,
        sizes.raw_height > sizes.top_margin ? sizes.raw_height - sizes.top_margin : 0u);
    if (width < 2u || height < 2u || sizes.raw_pitch < sizes.raw_width * sizeof(unsigned short)) {
        error = "invalid unpacked Bayer geometry/pitch";
        return false;
    }
    const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
    if (pixelCount == 0u || pixelCount > (std::numeric_limits<std::size_t>::max)() / sizeof(std::uint16_t)) {
        error = "invalid Bayer sample count";
        return false;
    }

    frame = {};
    auto& meta = frame.metadata;
    meta.width = width;
    meta.height = height;
    meta.topMargin = sizes.top_margin;
    meta.leftMargin = sizes.left_margin;
    meta.cfaFilters = idata.filters;
    meta.whiteLevel = static_cast<float>(color.maximum);
    std::array<float, 4> cameraMultipliers{};
    std::array<float, 4> fallbackMultipliers{};
    for (std::size_t channel = 0; channel < 4u; ++channel) {
        cameraMultipliers[channel] = color.cam_mul[channel];
        fallbackMultipliers[channel] = color.pre_mul[channel];
        meta.blackLevel[channel] = static_cast<float>(color.black + color.cblack[channel]);
    }
    // Camera WB normalization is shared with the legacy LibRaw path. LinearRaw
    // and three-channel DNGs may omit G2; a valid G1 owns that missing channel.
    meta.cameraWhiteBalance = qiewer::raw::ResolveRawWhiteBalance(
        cameraMultipliers, fallbackMultipliers);
    for (std::size_t row = 0; row < 3u; ++row) {
        for (std::size_t col = 0; col < 4u; ++col) {
            meta.cameraToWorking[row * 4u + col] = color.rgb_cam[row][col];
        }
    }
    bool matrixUsable = true;
    for (std::size_t row = 0; row < 3u; ++row) {
        float rowEnergy = 0.0f;
        for (std::size_t col = 0; col < 4u; ++col) {
            const float value = meta.cameraToWorking[row * 4u + col];
            if (!std::isfinite(value)) {
                matrixUsable = false;
                break;
            }
            rowEnergy += std::abs(value);
        }
        if (rowEnergy <= 1.0e-6f) matrixUsable = false;
    }
    float maximumBlack = 0.0f;
    for (float black : meta.blackLevel) maximumBlack = std::max(maximumBlack, black);
    if (!matrixUsable || !std::isfinite(meta.whiteLevel) || meta.whiteLevel <= maximumBlack + 1.0f) {
        error = "camera color/level metadata unavailable";
        return false;
    }

    frame.samples.resize(pixelCount);
    const auto* rawBytes = reinterpret_cast<const unsigned char*>(rawData.raw_image);
    for (std::uint32_t y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const unsigned short*>(
            rawBytes + static_cast<std::size_t>(y + sizes.top_margin) * sizes.raw_pitch);
        const auto* source = row + sizes.left_margin;
        std::copy_n(source, width, frame.samples.begin() + static_cast<std::size_t>(y) * width);
    }
    return true;
}

void RunCore(const void* libRawData,
             bool injectFailure,
             bool allowCuda,
             bool& attempted,
             RawCoreStatus& status,
             qiewer::raw::RawCoreResult& result,
             std::string& detail,
             std::uint64_t& captureMicros,
             std::uint64_t& coreMicros,
             RawCoreInputDiagnostics& input) noexcept {
    attempted = true;
    status = RawCoreStatus::Unsupported;
    result = {};
    detail.clear();
    captureMicros = 0u;
    coreMicros = 0u;
    input = {};
    RawCudaMetrics cudaMetrics{};
    const char* backend = allowCuda ? "cpu" : "shadow_cpu";
    std::string cudaDetail;
    if (!libRawData) {
        status = RawCoreStatus::InvalidInput;
        detail = "null LibRaw data";
        return;
    }
    if (injectFailure) {
        status = RawCoreStatus::InvalidInput;
        detail = "PR06 fault injection requested";
        return;
    }
    try {
        qiewer::raw::RawFrame frame;
        const auto captureStart = std::chrono::steady_clock::now();
        if (!BuildFrame(*static_cast<const libraw_data_t*>(libRawData), frame, input, detail)) {
            captureMicros = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - captureStart).count());
            status = RawCoreStatus::Unsupported;
            return;
        }
        const auto coreStart = std::chrono::steady_clock::now();
        captureMicros = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(coreStart - captureStart).count());
        if (!allowCuda || EnvironmentEnabled(L"QIEWER_RAW_CORE_CPU")) {
            backend = allowCuda ? "cpu_forced" : "shadow_cpu";
            status = qiewer::raw::ProcessReference(frame, &result, &detail);
        } else {
            qiewer::raw::RawPreparedFrame prepared;
            status = qiewer::raw::PrepareReference(frame, &prepared, &detail);
            if (status == RawCoreStatus::Ok) {
                // The normalized mosaic is now the only GPU input. Release the
                // original uint16 capture before allocating GPU/output storage.
                std::vector<std::uint16_t>().swap(frame.samples);
                bool cudaOk = false;
                if (!EnvironmentEnabled(L"QIEWER_RAW_CORE_CUDA_FAULT")) {
                    cudaOk = cuda_backend::ProcessPrepared(
                        prepared, &result, &cudaMetrics, &cudaDetail);
                } else {
                    cudaMetrics.attempted = true;
                    cudaDetail = "CUDA fault injection requested";
                }
                if (cudaOk) {
                    backend = "cuda";
                    status = qiewer::raw::ValidateRawCoreResult(result, &detail);
                    if (status != RawCoreStatus::Ok) backend = "cuda_invalid_output";
                } else {
                    backend = "cpu_fallback";
                    status = qiewer::raw::ProcessPreparedReference(prepared, &result, &detail);
                }
            }
        }
        coreMicros = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - coreStart).count());
        if (allowCuda) AppendGpuCsv(backend, captureMicros, coreMicros, cudaMetrics, cudaDetail);
    } catch (const std::bad_alloc&) {
        status = RawCoreStatus::InvalidInput;
        detail = "RawCore allocation failed";
    } catch (...) {
        status = RawCoreStatus::InvalidInput;
        detail = "RawCore exception";
    }
}

struct Comparison {
    bool dimensionsMatch = false;
    double mae = -1.0;
    double rmse = -1.0;
    int maxAbs = -1;
    std::array<double, 3> meanDelta{{0.0, 0.0, 0.0}};
};

Comparison CompareLegacy(const qiewer::raw::RawCoreResult& result,
                         std::uint32_t legacyWidth,
                         std::uint32_t legacyHeight,
                         std::uint32_t legacyColors,
                         std::uint32_t legacyBits,
                         const unsigned char* legacyData,
                         std::size_t legacyDataSize) {
    Comparison comparison;
    if (!legacyData || legacyBits != 8u || legacyColors < 3u) return comparison;
    const std::size_t legacyPixels = static_cast<std::size_t>(legacyWidth) * legacyHeight;
    if (legacyPixels == 0u || legacyDataSize < legacyPixels * legacyColors) return comparison;
    std::vector<std::uint8_t> shadow;
    qiewer::raw::EncodeLinearWorkingToSrgb8(result, &shadow);
    if (shadow.size() != legacyPixels * 3u) return comparison;

    std::array<double, 3> shadowMean{{0.0, 0.0, 0.0}};
    std::array<double, 3> legacyMean{{0.0, 0.0, 0.0}};
    for (std::size_t pixel = 0; pixel < legacyPixels; ++pixel) {
        for (std::size_t channel = 0; channel < 3u; ++channel) {
            shadowMean[channel] += shadow[pixel * 3u + channel];
            legacyMean[channel] += legacyData[pixel * legacyColors + channel];
        }
    }
    for (std::size_t channel = 0; channel < 3u; ++channel) {
        comparison.meanDelta[channel] = (shadowMean[channel] - legacyMean[channel]) /
            static_cast<double>(legacyPixels);
    }

    comparison.dimensionsMatch = result.width == legacyWidth && result.height == legacyHeight;
    if (!comparison.dimensionsMatch) return comparison;
    long double absoluteSum = 0.0;
    long double squareSum = 0.0;
    int maxAbs = 0;
    const std::size_t components = legacyPixels * 3u;
    for (std::size_t pixel = 0; pixel < legacyPixels; ++pixel) {
        for (std::size_t channel = 0; channel < 3u; ++channel) {
            const int delta = static_cast<int>(shadow[pixel * 3u + channel]) -
                static_cast<int>(legacyData[pixel * legacyColors + channel]);
            const int absolute = std::abs(delta);
            absoluteSum += absolute;
            squareSum += static_cast<long double>(delta) * delta;
            maxAbs = std::max(maxAbs, absolute);
        }
    }
    comparison.mae = static_cast<double>(absoluteSum / components);
    comparison.rmse = std::sqrt(static_cast<double>(squareSum / components));
    comparison.maxAbs = maxAbs;
    return comparison;
}

}  // namespace

bool IsRawCoreShadowEnabled() noexcept {
    return EnvironmentEnabled(L"QIEWER_RAW_CORE_SHADOW");
}

bool IsRawCoreLegacyForced() noexcept {
    return EnvironmentEnabled(L"QIEWER_RAW_CORE_LEGACY");
}

bool IsRawCoreFaultInjectionEnabled() noexcept {
    return EnvironmentEnabled(L"QIEWER_RAW_CORE_FAULT");
}

std::uint32_t LibRawSourceOrientation(const void* libRawData) noexcept {
    if (!libRawData) return 1u;
    int flip = static_cast<const libraw_data_t*>(libRawData)->rawdata.sizes.flip;
    // LibRaw accepts both the dcraw bit-field values and explicit degrees.
    if (flip > 89 || flip < -89) {
        flip = (flip + 720) % 360;
        switch (flip) {
            case 90: return 6u;
            case 180: return 3u;
            case 270: return 8u;
            default: return 1u;
        }
    }
    // Convert LibRaw/dcraw flip semantics to EXIF orientation semantics used by
    // WriteRawCoreLegacyBitmap. 5 is 90 CCW (EXIF 8), 6 is 90 CW (EXIF 6).
    switch (flip) {
        case 1: return 2u;
        case 2: return 4u;
        case 3: return 3u;
        case 4: return 5u;
        case 5: return 8u;
        case 6: return 6u;
        case 7: return 7u;
        default: return 1u;
    }
}

void RunRawCoreShadow(const void* libRawData, RawCoreShadowSnapshot& snapshot) noexcept {
    snapshot = {};
    RunCore(libRawData, false, false, snapshot.attempted, snapshot.status, snapshot.result,
        snapshot.detail, snapshot.captureMicros, snapshot.coreMicros, snapshot.input);
}

void CompleteRawCoreShadow(
    const std::wstring& sourcePath,
    const RawCoreShadowSnapshot& snapshot,
    std::uint32_t legacyWidth,
    std::uint32_t legacyHeight,
    std::uint32_t legacyColors,
    std::uint32_t legacyBits,
    const unsigned char* legacyData,
    std::size_t legacyDataSize) noexcept {
    if (!snapshot.attempted) return;
    try {
        Comparison comparison;
        if (snapshot.status == RawCoreStatus::Ok) {
            comparison = CompareLegacy(snapshot.result, legacyWidth, legacyHeight, legacyColors,
                legacyBits, legacyData, legacyDataSize);
        }
        std::ostringstream line;
        line << CsvField(Utf8(sourcePath)) << ',' << StatusName(snapshot.status) << ','
             << snapshot.result.width << ',' << snapshot.result.height << ','
             << snapshot.captureMicros << ',' << snapshot.coreMicros << ','
             << snapshot.result.metrics.workingBytes << ','
             << snapshot.result.metrics.clippedSamples << ',' << snapshot.result.metrics.recoveredSamples << ','
             << legacyWidth << ',' << legacyHeight << ',' << (comparison.dimensionsMatch ? 1 : 0) << ','
             << comparison.mae << ',' << comparison.rmse << ',' << comparison.maxAbs << ','
             << comparison.meanDelta[0] << ',' << comparison.meanDelta[1] << ',' << comparison.meanDelta[2] << ','
             << CsvField(snapshot.detail) << "\r\n";
        AppendShadowCsvLine(line.str());
    } catch (...) {
    }
}

void RunRawCoreProduction(const void* libRawData, RawCoreProductionSnapshot& snapshot) noexcept {
    snapshot = {};
    RunCore(libRawData, IsRawCoreFaultInjectionEnabled(), true,
        snapshot.attempted, snapshot.status, snapshot.result,
        snapshot.detail, snapshot.captureMicros, snapshot.coreMicros, snapshot.input);
}

bool EncodeRawCoreLegacyBitmapToMemory(
    qiewer::raw::RawCoreResult& result,
    std::uint32_t orientation,
    std::vector<unsigned char>& outBitmapBytes) noexcept {
    outBitmapBytes.clear();
    try {
        if (result.width == 0u || result.height == 0u) return false;
        auto owner = std::make_shared<qiewer::raw::RawCoreResult>(std::move(result));
        const auto surface = CreateLinearWorkingSurface(owner);
        if (!surface) return false;
        const auto& dimensions = surface->Dimensions();
        const std::size_t pixelCount = static_cast<std::size_t>(dimensions.width) * dimensions.height;
        std::vector<std::uint8_t> rgb;
        if (!EncodeLinearWorkingSurfaceToLegacyRgb8(*surface, &rgb) || rgb.size() != pixelCount * 3u) return false;
        orientation = qiewer::raw::NormalizeRawOrientation(orientation);
        const auto oriented = qiewer::raw::OrientedRawDimensions(
            dimensions.width, dimensions.height, orientation);

        const std::size_t stride = (static_cast<std::size_t>(oriented.width) * 3u + 3u) & ~std::size_t(3u);
        if (stride == 0u || oriented.height > (std::numeric_limits<std::size_t>::max)() / stride) return false;
        const std::size_t bitmapBytes = stride * oriented.height;
        BITMAPFILEHEADER fileHeader{};
        BITMAPINFOHEADER infoHeader{};
        fileHeader.bfType = 0x4D42u;
        fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        const std::uint64_t totalBytes = static_cast<std::uint64_t>(fileHeader.bfOffBits) + bitmapBytes;
        if (totalBytes > (std::numeric_limits<DWORD>::max)() ||
            totalBytes > 768ull * 1024ull * 1024ull) {
            return false;
        }
        fileHeader.bfSize = static_cast<DWORD>(totalBytes);
        infoHeader.biSize = sizeof(BITMAPINFOHEADER);
        infoHeader.biWidth = static_cast<LONG>(oriented.width);
        infoHeader.biHeight = -static_cast<LONG>(oriented.height);
        infoHeader.biPlanes = 1u;
        infoHeader.biBitCount = 24u;
        infoHeader.biCompression = BI_RGB;
        infoHeader.biSizeImage = static_cast<DWORD>(bitmapBytes);

        outBitmapBytes.resize(static_cast<std::size_t>(totalBytes));
        std::memcpy(outBitmapBytes.data(), &fileHeader, sizeof(fileHeader));
        std::memcpy(outBitmapBytes.data() + sizeof(fileHeader), &infoHeader, sizeof(infoHeader));
        const std::size_t headerBytes = sizeof(fileHeader) + sizeof(infoHeader);
        const std::size_t pixelRowBytes = static_cast<std::size_t>(oriented.width) * 3u;
        const std::size_t padBytes = stride - pixelRowBytes;
        for (std::uint32_t y = 0u; y < oriented.height; ++y) {
            unsigned char* row = outBitmapBytes.data() + headerBytes + static_cast<std::size_t>(y) * stride;
            for (std::uint32_t x = 0u; x < oriented.width; ++x) {
                const auto sourcePoint = qiewer::raw::MapOrientedRawPixelToSource(
                    x, y, dimensions.width, dimensions.height, orientation);
                const std::size_t in =
                    (static_cast<std::size_t>(sourcePoint.y) * dimensions.width + sourcePoint.x) * 3u;
                const std::size_t out = static_cast<std::size_t>(x) * 3u;
                row[out] = rgb[in + 2u];
                row[out + 1u] = rgb[in + 1u];
                row[out + 2u] = rgb[in];
            }
            if (padBytes != 0u) std::memset(row + pixelRowBytes, 0, padBytes);
        }
        return true;
    } catch (...) {
        outBitmapBytes.clear();
        return false;
    }
}

bool WriteRawCoreLegacyBitmap(
    const std::wstring& outputPath,
    qiewer::raw::RawCoreResult& result,
    std::uint32_t orientation) noexcept {
    try {
        std::vector<unsigned char> bitmapBytes;
        if (!EncodeRawCoreLegacyBitmapToMemory(result, orientation, bitmapBytes) || bitmapBytes.empty()) {
            return false;
        }
        const HANDLE file = CreateFileW(outputPath.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        bool ok = true;
        const unsigned char* cursor = bitmapBytes.data();
        std::size_t remaining = bitmapBytes.size();
        while (remaining != 0u) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 2u * 1024u * 1024u));
            DWORD written = 0u;
            if (!WriteFile(file, cursor, chunk, &written, nullptr) || written == 0u) {
                ok = false;
                break;
            }
            cursor += written;
            remaining -= written;
        }
        CloseHandle(file);
        if (!ok) DeleteFileW(outputPath.c_str());
        return ok;
    } catch (...) {
        DeleteFileW(outputPath.c_str());
        return false;
    }
}

}  // namespace fasticc::rawcore
