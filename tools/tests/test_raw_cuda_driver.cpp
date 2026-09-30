#include "raw_core/raw_core.h"
#include "raw_core/raw_core_cuda_driver.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

namespace {

int Fail(const std::string& message) {
    std::cerr << "FAIL: " << message << '\n';
    return 1;
}

qiewer::raw::RawFrame MakeFrame() {
    constexpr std::uint32_t width = 2048u;
    constexpr std::uint32_t height = 1536u;
    qiewer::raw::RawFrame frame;
    frame.metadata.width = width;
    frame.metadata.height = height;
    frame.metadata.cfaFilters = 0x94949494U;
    frame.metadata.whiteLevel = 16383.0f;
    frame.metadata.blackLevel = {{512.0f, 512.0f, 512.0f, 512.0f}};
    frame.metadata.cameraWhiteBalance = {{2.1f, 1.0f, 1.6f, 1.0f}};
    frame.metadata.cameraToWorking = {{
        1.08f, -0.04f, -0.02f, 0.0f,
        -0.03f, 1.05f, -0.01f, 0.0f,
        -0.01f, -0.05f, 1.12f, 0.0f}};
    frame.samples.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t row = 0; row < height; ++row) {
        for (std::uint32_t col = 0; col < width; ++col) {
            const std::uint32_t signal = 700u + ((row * 17u + col * 29u + (row ^ col) * 3u) % 11000u);
            frame.samples[static_cast<std::size_t>(row) * width + col] = static_cast<std::uint16_t>(signal);
        }
    }
    return frame;
}

}  // namespace

int main() {
#ifndef _WIN32
    std::cout << "SKIP raw CUDA driver direct test (Windows only)\n";
    return 0;
#else
    using namespace qiewer::raw;
    RawFrame frame = MakeFrame();
    RawPreparedFrame prepared;
    RawCoreResult cpu;
    std::string error;
    if (PrepareReference(frame, &prepared, &error) != RawCoreStatus::Ok ||
        ProcessPreparedReference(prepared, &cpu, &error) != RawCoreStatus::Ok) {
        return Fail("CPU golden failed: " + error);
    }

    RawCoreResult gpuFirst;
    fasticc::rawcore::cuda_backend::RawCudaMetrics firstMetrics;
    std::string firstDetail;
    if (!fasticc::rawcore::cuda_backend::ProcessPrepared(
            prepared, &gpuFirst, &firstMetrics, &firstDetail)) {
        return Fail("CUDA first run failed: " + firstDetail);
    }
    if (firstMetrics.uploadCount != 1u || firstMetrics.downloadCount != 1u ||
        firstMetrics.workspaceBytes == 0u || firstMetrics.workspaceBytes > firstMetrics.budgetBytes) {
        return Fail("CUDA transfer/workspace contract failed");
    }
    if (gpuFirst.linearWorkingRgb.size() != cpu.linearWorkingRgb.size()) {
        return Fail("CUDA output size differs from CPU golden");
    }

    float maxAbs = 0.0f;
    for (std::size_t i = 0; i < cpu.linearWorkingRgb.size(); ++i) {
        maxAbs = std::max(maxAbs, std::abs(cpu.linearWorkingRgb[i] - gpuFirst.linearWorkingRgb[i]));
    }
    if (maxAbs > 2.0e-5f) {
        return Fail("CUDA numeric max abs exceeds 2e-5: " + std::to_string(maxAbs));
    }

    RawCoreResult gpuSecond;
    fasticc::rawcore::cuda_backend::RawCudaMetrics secondMetrics;
    std::string secondDetail;
    if (!fasticc::rawcore::cuda_backend::ProcessPrepared(
            prepared, &gpuSecond, &secondMetrics, &secondDetail)) {
        return Fail("CUDA second run failed: " + secondDetail);
    }
    if (!secondMetrics.workspaceReused || secondMetrics.uploadCount != 1u ||
        secondMetrics.downloadCount != 1u || gpuSecond.linearWorkingRgb != gpuFirst.linearWorkingRgb) {
        return Fail("CUDA workspace reuse/determinism contract failed");
    }

    std::cout << "PASS raw CUDA direct max_abs=" << maxAbs
              << " first_kernel_us=" << firstMetrics.kernelMicros
              << " second_kernel_us=" << secondMetrics.kernelMicros << '\n';
    return 0;
#endif
}
