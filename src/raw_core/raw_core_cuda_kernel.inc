#include <cuda_runtime.h>

#include <cmath>
#include <cstdint>

struct RawCudaParams {
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t topMargin;
    std::uint32_t leftMargin;
    std::uint32_t cfaFilters;
    float wb[4];
    float cameraToWorking[12];
};

static_assert(sizeof(RawCudaParams) == 84, "RawCudaParams ABI");

__device__ __forceinline__ int CfaChannelAt(const RawCudaParams& p, std::uint32_t row, std::uint32_t col) {
    if (p.cfaFilters == 0u || p.cfaFilters < 1000u) return -1;
    const std::uint32_t sensorRow = row + p.topMargin;
    const std::uint32_t sensorCol = col + p.leftMargin;
    const std::uint32_t shift = (((sensorRow << 1u) & 14u) | (sensorCol & 1u)) << 1u;
    return static_cast<int>((p.cfaFilters >> shift) & 3u);
}

__device__ float InterpolateChannel(
    const RawCudaParams& p,
    const float* mosaic,
    std::uint32_t row,
    std::uint32_t col,
    int wantedChannel) {
    const int here = CfaChannelAt(p, row, col);
    if ((wantedChannel == 1 && (here == 1 || here == 3)) || here == wantedChannel) {
        return mosaic[static_cast<std::size_t>(row) * p.width + col];
    }

    float sum = 0.0f;
    int count = 0;
    for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
            if (dr == 0 && dc == 0) continue;
            const int rr = static_cast<int>(row) + dr;
            const int cc = static_cast<int>(col) + dc;
            if (rr < 0 || cc < 0 || rr >= static_cast<int>(p.height) || cc >= static_cast<int>(p.width)) continue;
            const int candidateChannel = CfaChannelAt(
                p, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc));
            const bool channelMatches = wantedChannel == 1
                ? (candidateChannel == 1 || candidateChannel == 3)
                : (candidateChannel == wantedChannel);
            if (!channelMatches) continue;
            sum += mosaic[static_cast<std::size_t>(rr) * p.width + static_cast<std::uint32_t>(cc)];
            ++count;
        }
    }
    if (count > 0) return sum / static_cast<float>(count);

    for (int dr = -2; dr <= 2; ++dr) {
        for (int dc = -2; dc <= 2; ++dc) {
            const int rr = static_cast<int>(row) + dr;
            const int cc = static_cast<int>(col) + dc;
            if (rr < 0 || cc < 0 || rr >= static_cast<int>(p.height) || cc >= static_cast<int>(p.width)) continue;
            const int candidateChannel = CfaChannelAt(
                p, static_cast<std::uint32_t>(rr), static_cast<std::uint32_t>(cc));
            const bool channelMatches = wantedChannel == 1
                ? (candidateChannel == 1 || candidateChannel == 3)
                : (candidateChannel == wantedChannel);
            if (!channelMatches) continue;
            sum += mosaic[static_cast<std::size_t>(rr) * p.width + static_cast<std::uint32_t>(cc)];
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<float>(count) : 0.0f;
}

extern "C" __global__ void qiewer_raw_demosaic(
    const float* mosaic,
    float* output,
    RawCudaParams p) {
    const std::uint32_t col = blockIdx.x * blockDim.x + threadIdx.x;
    const std::uint32_t row = blockIdx.y * blockDim.y + threadIdx.y;
    if (row >= p.height || col >= p.width) return;

    const float r = InterpolateChannel(p, mosaic, row, col, 0) * p.wb[0];
    const float g = InterpolateChannel(p, mosaic, row, col, 1) * ((p.wb[1] + p.wb[3]) * 0.5f);
    const float b = InterpolateChannel(p, mosaic, row, col, 2) * p.wb[2];
    const float camera[4] = {r, g, b, g};
    const std::size_t out = (static_cast<std::size_t>(row) * p.width + col) * 3u;
    for (int dst = 0; dst < 3; ++dst) {
        float value = 0.0f;
        for (int src = 0; src < 4; ++src) {
            value += p.cameraToWorking[dst * 4 + src] * camera[src];
        }
        output[out + static_cast<std::size_t>(dst)] = isfinite(value) ? fmaxf(0.0f, value) : 0.0f;
    }
}
