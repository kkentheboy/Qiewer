#pragma once

#include "raw_core/raw_core.h"
#include "raw_core/raw_core_cuda_fatbin.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fasticc::rawcore::cuda_backend {

struct RawCudaMetrics {
    bool attempted = false;
    bool workspaceReused = false;
    std::uint64_t uploadCount = 0u;
    std::uint64_t downloadCount = 0u;
    std::uint64_t uploadMicros = 0u;
    std::uint64_t kernelMicros = 0u;
    std::uint64_t downloadMicros = 0u;
    std::size_t workspaceBytes = 0u;
    std::size_t budgetBytes = 0u;
};

#ifdef _WIN32
namespace detail {

using CuResult = int;
using CuDevice = int;
using CuDevicePtr = unsigned long long;
using CuContext = void*;
using CuModule = void*;
using CuFunction = void*;
using CuStream = void*;

constexpr CuResult kCudaSuccess = 0;
constexpr std::size_t kMaxWorkspaceBytes = 768u * 1024u * 1024u;
constexpr std::size_t kFreeReserveBytes = 64u * 1024u * 1024u;

struct DriverApi {
    HMODULE library = nullptr;
    bool ready = false;
    CuResult (WINAPI* init)(unsigned int) = nullptr;
    CuResult (WINAPI* deviceGetCount)(int*) = nullptr;
    CuResult (WINAPI* deviceGet)(CuDevice*, int) = nullptr;
    CuResult (WINAPI* primaryCtxRetain)(CuContext*, CuDevice) = nullptr;
    CuResult (WINAPI* ctxSetCurrent)(CuContext) = nullptr;
    CuResult (WINAPI* memGetInfo)(std::size_t*, std::size_t*) = nullptr;
    CuResult (WINAPI* memAlloc)(CuDevicePtr*, std::size_t) = nullptr;
    CuResult (WINAPI* memFree)(CuDevicePtr) = nullptr;
    CuResult (WINAPI* memcpyHtoD)(CuDevicePtr, const void*, std::size_t) = nullptr;
    CuResult (WINAPI* memcpyDtoH)(void*, CuDevicePtr, std::size_t) = nullptr;
    CuResult (WINAPI* moduleLoadDataEx)(CuModule*, const void*, unsigned int, int*, void**) = nullptr;
    CuResult (WINAPI* moduleGetFunction)(CuFunction*, CuModule, const char*) = nullptr;
    CuResult (WINAPI* launchKernel)(
        CuFunction, unsigned int, unsigned int, unsigned int,
        unsigned int, unsigned int, unsigned int,
        unsigned int, CuStream, void**, void**) = nullptr;
    CuResult (WINAPI* ctxSynchronize)() = nullptr;
    CuResult (WINAPI* getErrorName)(CuResult, const char**) = nullptr;
    CuResult (WINAPI* memAllocHost)(void**, std::size_t) = nullptr;
    CuResult (WINAPI* memFreeHost)(void*) = nullptr;

    bool Load(std::string& error) {
        ready = false;
        library = LoadLibraryW(L"nvcuda.dll");
        if (!library) {
            error = "nvcuda.dll unavailable";
            return false;
        }
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4191)
#endif
#define QIEWER_CUDA_LOAD(member, symbol) \
        member = reinterpret_cast<decltype(member)>(GetProcAddress(library, symbol)); \
        if (!(member)) { error = std::string("missing CUDA driver symbol: ") + symbol; return false; }
        QIEWER_CUDA_LOAD(init, "cuInit")
        QIEWER_CUDA_LOAD(deviceGetCount, "cuDeviceGetCount")
        QIEWER_CUDA_LOAD(deviceGet, "cuDeviceGet")
        QIEWER_CUDA_LOAD(primaryCtxRetain, "cuDevicePrimaryCtxRetain")
        QIEWER_CUDA_LOAD(ctxSetCurrent, "cuCtxSetCurrent")
        QIEWER_CUDA_LOAD(memGetInfo, "cuMemGetInfo_v2")
        QIEWER_CUDA_LOAD(memAlloc, "cuMemAlloc_v2")
        QIEWER_CUDA_LOAD(memFree, "cuMemFree_v2")
        QIEWER_CUDA_LOAD(memcpyHtoD, "cuMemcpyHtoD_v2")
        QIEWER_CUDA_LOAD(memcpyDtoH, "cuMemcpyDtoH_v2")
        QIEWER_CUDA_LOAD(moduleLoadDataEx, "cuModuleLoadDataEx")
        QIEWER_CUDA_LOAD(moduleGetFunction, "cuModuleGetFunction")
        QIEWER_CUDA_LOAD(launchKernel, "cuLaunchKernel")
        QIEWER_CUDA_LOAD(ctxSynchronize, "cuCtxSynchronize")
        QIEWER_CUDA_LOAD(getErrorName, "cuGetErrorName")
#undef QIEWER_CUDA_LOAD
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4191)
#endif
        memAllocHost = reinterpret_cast<decltype(memAllocHost)>(GetProcAddress(library, "cuMemAllocHost_v2"));
        memFreeHost = reinterpret_cast<decltype(memFreeHost)>(GetProcAddress(library, "cuMemFreeHost"));
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#ifdef _MSC_VER
#pragma warning(pop)
#endif
        ready = true;
        return true;
    }

    std::string ErrorName(CuResult result) const {
        const char* name = nullptr;
        if (getErrorName && getErrorName(result, &name) == kCudaSuccess && name) return name;
        return "CUDA_ERROR_" + std::to_string(result);
    }
};

inline DriverApi& Api() {
    // Deliberately process-lifetime: thread-local workspaces may be destroyed
    // during CRT teardown, so unloading nvcuda before them would be unsafe.
    static DriverApi* api = [] {
        auto* value = new DriverApi();
        std::string ignored;
        (void)value->Load(ignored);
        return value;
    }();
    return *api;
}

struct ModuleState {
    std::mutex mutex;
    bool initialized = false;
    bool available = false;
    CuDevice device = 0;
    CuContext context = nullptr;
    CuModule module = nullptr;
    CuFunction function = nullptr;
    std::string error;
};

inline ModuleState& Module() {
    static ModuleState* state = new ModuleState();
    return *state;
}

inline bool Check(DriverApi& api, CuResult result, const char* operation, std::string& error) {
    if (result == kCudaSuccess) return true;
    error = std::string(operation) + ": " + api.ErrorName(result);
    return false;
}

inline bool EnsureModule(CuContext& context, CuFunction& function, std::string& error) {
    DriverApi& api = Api();
    if (!api.ready) {
        error = "CUDA driver unavailable or incomplete";
        return false;
    }
    ModuleState& state = Module();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.initialized) {
        state.initialized = true;
        int deviceCount = 0;
        if (!Check(api, api.init(0u), "cuInit", state.error) ||
            !Check(api, api.deviceGetCount(&deviceCount), "cuDeviceGetCount", state.error) || deviceCount < 1 ||
            !Check(api, api.deviceGet(&state.device, 0), "cuDeviceGet", state.error) ||
            !Check(api, api.primaryCtxRetain(&state.context, state.device), "cuDevicePrimaryCtxRetain", state.error) ||
            !Check(api, api.ctxSetCurrent(state.context), "cuCtxSetCurrent", state.error)) {
            if (deviceCount < 1 && state.error.empty()) state.error = "no CUDA device";
        } else if (cuda_embedded::kRawCudaFatbinSize <= 1u ||
                   std::string(cuda_embedded::kRawCudaKernelSourceSha256) == "PLACEHOLDER") {
            state.error = "embedded CUDA fatbin not generated";
        } else if (Check(api, api.moduleLoadDataEx(
                       &state.module, cuda_embedded::kRawCudaFatbin, 0u, nullptr, nullptr),
                       "cuModuleLoadDataEx", state.error) &&
                   Check(api, api.moduleGetFunction(
                       &state.function, state.module, "qiewer_raw_demosaic"),
                       "cuModuleGetFunction", state.error)) {
            state.available = true;
        }
    }
    if (!state.available) {
        error = state.error.empty() ? "CUDA module unavailable" : state.error;
        return false;
    }
    if (!Check(api, api.ctxSetCurrent(state.context), "cuCtxSetCurrent", error)) return false;
    context = state.context;
    function = state.function;
    return true;
}

struct Workspace {
    CuContext context = nullptr;
    CuDevicePtr mosaic = 0u;
    CuDevicePtr output = 0u;
    std::size_t mosaicCapacity = 0u;
    std::size_t outputCapacity = 0u;
    void* pinnedMosaic = nullptr;
    void* pinnedOutput = nullptr;
    std::size_t pinnedMosaicCapacity = 0u;
    std::size_t pinnedOutputCapacity = 0u;

    ~Workspace() {
        DriverApi& api = Api();
        if (!api.ready || !context) return;
        (void)api.ctxSetCurrent(context);
        if (pinnedMosaic && api.memFreeHost) (void)api.memFreeHost(pinnedMosaic);
        if (pinnedOutput && api.memFreeHost) (void)api.memFreeHost(pinnedOutput);
        if (mosaic) (void)api.memFree(mosaic);
        if (output) (void)api.memFree(output);
    }

    void* AcquirePinnedInput(DriverApi& api, std::size_t bytes) noexcept {
        if (!api.memAllocHost || !api.memFreeHost || bytes == 0u) return nullptr;
        if (pinnedMosaic && pinnedMosaicCapacity >= bytes) return pinnedMosaic;
        if (pinnedMosaic) {
            (void)api.memFreeHost(pinnedMosaic);
            pinnedMosaic = nullptr;
            pinnedMosaicCapacity = 0u;
        }
        if (api.memAllocHost(&pinnedMosaic, bytes) == kCudaSuccess && pinnedMosaic) {
            pinnedMosaicCapacity = bytes;
            return pinnedMosaic;
        }
        pinnedMosaic = nullptr;
        return nullptr;
    }

    void* AcquirePinnedOutput(DriverApi& api, std::size_t bytes) noexcept {
        if (!api.memAllocHost || !api.memFreeHost || bytes == 0u) return nullptr;
        if (pinnedOutput && pinnedOutputCapacity >= bytes) return pinnedOutput;
        if (pinnedOutput) {
            (void)api.memFreeHost(pinnedOutput);
            pinnedOutput = nullptr;
            pinnedOutputCapacity = 0u;
        }
        if (api.memAllocHost(&pinnedOutput, bytes) == kCudaSuccess && pinnedOutput) {
            pinnedOutputCapacity = bytes;
            return pinnedOutput;
        }
        pinnedOutput = nullptr;
        return nullptr;
    }

    std::size_t Bytes() const noexcept { return mosaicCapacity + outputCapacity; }
};

inline Workspace& ThreadWorkspace() {
    thread_local Workspace workspace;
    return workspace;
}

inline std::size_t ComputeBudget(
    std::size_t freeBytes,
    std::size_t totalBytes,
    std::size_t existingWorkspaceBytes) noexcept {
    const std::size_t restoredFree = std::min(
        totalBytes,
        freeBytes > (std::numeric_limits<std::size_t>::max)() - existingWorkspaceBytes
            ? totalBytes
            : freeBytes + existingWorkspaceBytes);
    const std::size_t freeBudget = restoredFree > kFreeReserveBytes
        ? restoredFree - kFreeReserveBytes
        : 0u;
    return std::min({kMaxWorkspaceBytes, totalBytes / 4u, freeBudget});
}

inline bool EnsureWorkspace(
    CuContext context,
    std::size_t mosaicBytes,
    std::size_t outputBytes,
    RawCudaMetrics& metrics,
    std::string& error) {
    DriverApi& api = Api();
    Workspace& workspace = ThreadWorkspace();
    if (workspace.context && workspace.context != context) {
        error = "CUDA context changed for thread-local workspace";
        return false;
    }
    workspace.context = context;
    std::size_t freeBytes = 0u;
    std::size_t totalBytes = 0u;
    if (!Check(api, api.memGetInfo(&freeBytes, &totalBytes), "cuMemGetInfo", error)) return false;
    const std::size_t budget = ComputeBudget(freeBytes, totalBytes, workspace.Bytes());
    metrics.budgetBytes = budget;
    if (mosaicBytes > (std::numeric_limits<std::size_t>::max)() - outputBytes ||
        mosaicBytes + outputBytes > budget) {
        error = "CUDA workspace exceeds ResourceBudget soft limit";
        return false;
    }
    if (workspace.mosaic && workspace.output &&
        workspace.mosaicCapacity >= mosaicBytes && workspace.outputCapacity >= outputBytes) {
        metrics.workspaceReused = true;
        metrics.workspaceBytes = workspace.Bytes();
        return true;
    }

    if (workspace.mosaic) {
        (void)api.memFree(workspace.mosaic);
        workspace.mosaic = 0u;
        workspace.mosaicCapacity = 0u;
    }
    if (workspace.output) {
        (void)api.memFree(workspace.output);
        workspace.output = 0u;
        workspace.outputCapacity = 0u;
    }
    if (!Check(api, api.memAlloc(&workspace.mosaic, mosaicBytes), "cuMemAlloc(mosaic)", error)) return false;
    workspace.mosaicCapacity = mosaicBytes;
    if (!Check(api, api.memAlloc(&workspace.output, outputBytes), "cuMemAlloc(output)", error)) {
        (void)api.memFree(workspace.mosaic);
        workspace.mosaic = 0u;
        workspace.mosaicCapacity = 0u;
        return false;
    }
    workspace.outputCapacity = outputBytes;
    metrics.workspaceBytes = workspace.Bytes();
    return true;
}

struct RawCudaParams {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t topMargin = 0u;
    std::uint32_t leftMargin = 0u;
    std::uint32_t cfaFilters = 0u;
    float wb[4]{};
    float cameraToWorking[12]{};
};
static_assert(sizeof(RawCudaParams) == 84u, "RawCudaParams ABI");

}  // namespace detail

inline bool ProcessPrepared(
    const qiewer::raw::RawPreparedFrame& prepared,
    qiewer::raw::RawCoreResult* result,
    RawCudaMetrics* metrics,
    std::string* detail) noexcept {
    RawCudaMetrics localMetrics{};
    localMetrics.attempted = true;
    std::string error;
    if (!result) {
        if (detail) *detail = "null CUDA result";
        if (metrics) *metrics = localMetrics;
        return false;
    }
    *result = {};
    const auto& meta = prepared.metadata;
    const std::size_t pixels = static_cast<std::size_t>(meta.width) * meta.height;
    if (meta.width < 2u || meta.height < 2u || prepared.normalizedMosaic.size() != pixels ||
        pixels > (std::numeric_limits<std::size_t>::max)() / (3u * sizeof(float))) {
        if (detail) *detail = "invalid CUDA prepared frame";
        if (metrics) *metrics = localMetrics;
        return false;
    }

    try {
        detail::CuContext context = nullptr;
        detail::CuFunction function = nullptr;
        if (!detail::EnsureModule(context, function, error)) {
            if (detail) *detail = error;
            if (metrics) *metrics = localMetrics;
            return false;
        }
        detail::DriverApi& api = detail::Api();
        const std::size_t mosaicBytes = pixels * sizeof(float);
        const std::size_t outputValues = pixels * 3u;
        const std::size_t outputBytes = outputValues * sizeof(float);
        if (!detail::EnsureWorkspace(context, mosaicBytes, outputBytes, localMetrics, error)) {
            if (detail) *detail = error;
            if (metrics) *metrics = localMetrics;
            return false;
        }
        detail::Workspace& workspace = detail::ThreadWorkspace();

        const void* uploadSrc = prepared.normalizedMosaic.data();
        if (void* pinnedSrc = workspace.AcquirePinnedInput(api, mosaicBytes)) {
            std::memcpy(pinnedSrc, uploadSrc, mosaicBytes);
            uploadSrc = pinnedSrc;
        }
        const auto uploadStart = std::chrono::steady_clock::now();
        if (!detail::Check(api, api.memcpyHtoD(
                workspace.mosaic, uploadSrc, mosaicBytes),
                "cuMemcpyHtoD", error)) {
            if (detail) *detail = error;
            if (metrics) *metrics = localMetrics;
            return false;
        }
        localMetrics.uploadCount = 1u;
        localMetrics.uploadMicros = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - uploadStart).count());

        detail::RawCudaParams params{};
        params.width = meta.width;
        params.height = meta.height;
        params.topMargin = meta.topMargin;
        params.leftMargin = meta.leftMargin;
        params.cfaFilters = meta.cfaFilters;
        std::copy(prepared.normalizedWhiteBalance.begin(), prepared.normalizedWhiteBalance.end(), params.wb);
        std::copy(meta.cameraToWorking.begin(), meta.cameraToWorking.end(), params.cameraToWorking);
        void* kernelParams[] = {&workspace.mosaic, &workspace.output, &params};
        const unsigned int blockX = 16u;
        const unsigned int blockY = 16u;
        const unsigned int gridX = (meta.width + blockX - 1u) / blockX;
        const unsigned int gridY = (meta.height + blockY - 1u) / blockY;
        const auto kernelStart = std::chrono::steady_clock::now();
        if (!detail::Check(api, api.launchKernel(
                function, gridX, gridY, 1u, blockX, blockY, 1u,
                0u, nullptr, kernelParams, nullptr), "cuLaunchKernel", error) ||
            !detail::Check(api, api.ctxSynchronize(), "cuCtxSynchronize", error)) {
            if (detail) *detail = error;
            if (metrics) *metrics = localMetrics;
            return false;
        }
        localMetrics.kernelMicros = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - kernelStart).count());

        result->width = meta.width;
        result->height = meta.height;
        result->metrics = prepared.metrics;
        result->linearWorkingRgb.resize(outputValues);
        void* pinnedDst = workspace.AcquirePinnedOutput(api, outputBytes);
        void* downloadDst = pinnedDst ? pinnedDst : result->linearWorkingRgb.data();
        const auto downloadStart = std::chrono::steady_clock::now();
        if (!detail::Check(api, api.memcpyDtoH(
                downloadDst, workspace.output, outputBytes),
                "cuMemcpyDtoH", error)) {
            *result = {};
            if (detail) *detail = error;
            if (metrics) *metrics = localMetrics;
            return false;
        }
        if (pinnedDst) {
            std::memcpy(result->linearWorkingRgb.data(), pinnedDst, outputBytes);
        }
        localMetrics.downloadCount = 1u;
        localMetrics.downloadMicros = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - downloadStart).count());
        result->metrics.workingBytes = prepared.sourceSampleBytes
            + prepared.normalizedMosaic.size() * sizeof(float)
            + result->linearWorkingRgb.size() * sizeof(float);
        if (detail) detail->clear();
        if (metrics) *metrics = localMetrics;
        return true;
    } catch (...) {
        *result = {};
        if (detail) *detail = "CUDA backend exception";
        if (metrics) *metrics = localMetrics;
        return false;
    }
}

#else

inline bool ProcessPrepared(
    const qiewer::raw::RawPreparedFrame&,
    qiewer::raw::RawCoreResult* result,
    RawCudaMetrics* metrics,
    std::string* detail) noexcept {
    if (result) *result = {};
    if (metrics) {
        *metrics = {};
        metrics->attempted = true;
    }
    if (detail) *detail = "CUDA backend is Windows-only";
    return false;
}

#endif

}  // namespace fasticc::rawcore::cuda_backend
