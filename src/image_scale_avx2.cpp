#include "image_scale_internal.h"

#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fasticc::detail {

void ResampleHorizontalRowAvx2(
    const unsigned char* srcRow,
    const int* tapIndices,
    const float* tapWeights,
    const std::uint32_t* rowStart,
    unsigned int targetWidth,
    float* dstRow) noexcept {
    const __m128 zero128 = _mm_setzero_ps();
    const __m128 max255 = _mm_set1_ps(255.0f);
    for (unsigned int x = 0u; x < targetWidth; ++x) {
        const std::uint32_t begin = rowStart[x];
        const std::uint32_t end = rowStart[x + 1u];
        __m256 sum256 = _mm256_setzero_ps();
        std::uint32_t k = begin;
        for (; k + 1u < end; k += 2u) {
            std::uint32_t px0 = 0u;
            std::uint32_t px1 = 0u;
            std::memcpy(&px0, srcRow + static_cast<std::size_t>(tapIndices[k]) * 4u, 4u);
            std::memcpy(&px1, srcRow + static_cast<std::size_t>(tapIndices[k + 1u]) * 4u, 4u);
            const __m128i bytes0 = _mm_cvtsi32_si128(static_cast<int>(px0));
            const __m128i bytes1 = _mm_cvtsi32_si128(static_cast<int>(px1));
            const __m128 f0 = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(bytes0));
            const __m128 f1 = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(bytes1));
            const __m256 vf = _mm256_insertf128_ps(_mm256_castps128_ps256(f0), f1, 1);
            const __m256 vw = _mm256_insertf128_ps(
                _mm256_castps128_ps256(_mm_set1_ps(tapWeights[k])),
                _mm_set1_ps(tapWeights[k + 1u]),
                1);
            sum256 = _mm256_fmadd_ps(vf, vw, sum256);
        }
        __m128 acc = _mm_add_ps(
            _mm256_castps256_ps128(sum256),
            _mm256_extractf128_ps(sum256, 1));
        if (k < end) {
            std::uint32_t px = 0u;
            std::memcpy(&px, srcRow + static_cast<std::size_t>(tapIndices[k]) * 4u, 4u);
            const __m128 f = _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(static_cast<int>(px))));
            acc = _mm_fmadd_ps(f, _mm_set1_ps(tapWeights[k]), acc);
        }
        acc = _mm_min_ps(max255, _mm_max_ps(zero128, acc));
        _mm_storeu_ps(dstRow + static_cast<std::size_t>(x) * 4u, acc);
    }
}

void ResampleVerticalRowAvx2(
    const float* horizontal,
    unsigned int targetWidth,
    const int* tapIndices,
    const float* tapWeights,
    std::uint32_t tapBegin,
    std::uint32_t tapEnd,
    float* rowAccum,
    unsigned char* outRow) noexcept {
    const std::size_t floatCount = static_cast<std::size_t>(targetWidth) * 4u;
    std::memset(rowAccum, 0, floatCount * sizeof(float));

    const std::size_t strideFloats = floatCount;
    for (std::uint32_t k = tapBegin; k < tapEnd; ++k) {
        const float wScalar = tapWeights[k];
        const __m256 vw = _mm256_set1_ps(wScalar);
        const float* src = horizontal + static_cast<std::size_t>(tapIndices[k]) * strideFloats;
        std::size_t j = 0u;
        for (; j + 8u <= floatCount; j += 8u) {
            const __m256 s = _mm256_loadu_ps(src + j);
            const __m256 a = _mm256_loadu_ps(rowAccum + j);
            _mm256_storeu_ps(rowAccum + j, _mm256_fmadd_ps(s, vw, a));
        }
        for (; j < floatCount; ++j) {
            rowAccum[j] += src[j] * wScalar;
        }
    }

    const __m128 zero = _mm_setzero_ps();
    const __m128 max255 = _mm_set1_ps(255.0f);
    for (unsigned int x = 0u; x < targetWidth; ++x) {
        const std::size_t off = static_cast<std::size_t>(x) * 4u;
        __m128 v = _mm_loadu_ps(rowAccum + off);
        v = _mm_min_ps(max255, _mm_max_ps(zero, v));
        alignas(16) int rounded[4]{};
        _mm_store_si128(reinterpret_cast<__m128i*>(rounded), _mm_cvtps_epi32(v));
        const unsigned char alpha = static_cast<unsigned char>(std::clamp(rounded[3], 0, 255));
        const unsigned char b = static_cast<unsigned char>(std::min<int>(alpha, std::clamp(rounded[0], 0, 255)));
        const unsigned char g = static_cast<unsigned char>(std::min<int>(alpha, std::clamp(rounded[1], 0, 255)));
        const unsigned char r = static_cast<unsigned char>(std::min<int>(alpha, std::clamp(rounded[2], 0, 255)));
        outRow[off + 0u] = b;
        outRow[off + 1u] = g;
        outRow[off + 2u] = r;
        outRow[off + 3u] = alpha;
    }
}

}  // namespace fasticc::detail
