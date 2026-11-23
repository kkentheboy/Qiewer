#pragma once

#include <cstdint>

namespace fasticc::detail {

void ResampleHorizontalRowSse2(
    const unsigned char* srcRow,
    const int* tapIndices,
    const float* tapWeights,
    const std::uint32_t* rowStart,
    unsigned int targetWidth,
    float* dstRow) noexcept;

void ResampleVerticalRowSse2(
    const float* horizontal,
    unsigned int targetWidth,
    const int* tapIndices,
    const float* tapWeights,
    std::uint32_t tapBegin,
    std::uint32_t tapEnd,
    float* rowAccum,
    unsigned char* outRow) noexcept;

void ResampleHorizontalRowAvx2(
    const unsigned char* srcRow,
    const int* tapIndices,
    const float* tapWeights,
    const std::uint32_t* rowStart,
    unsigned int targetWidth,
    float* dstRow) noexcept;

void ResampleVerticalRowAvx2(
    const float* horizontal,
    unsigned int targetWidth,
    const int* tapIndices,
    const float* tapWeights,
    std::uint32_t tapBegin,
    std::uint32_t tapEnd,
    float* rowAccum,
    unsigned char* outRow) noexcept;

}  // namespace fasticc::detail
