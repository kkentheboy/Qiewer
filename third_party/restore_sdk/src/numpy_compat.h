#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace restore::npcompat {

// Strict NumPy-semantics helpers. OpenCV owns image operators and xtensor owns
// ordinary array expressions; only edge behavior that can change Golden parity
// belongs here.
float percentile(std::vector<float> values, double q);
// np.percentile(float32_array, [q])[0] promotes the result container to float64.
// This helper preserves that vector-q interpolation behavior.
double percentileVectorQ64(std::vector<float> values, double q);
// Batched equivalent of repeated percentileVectorQ64 calls on the same float32 vector.
std::vector<double> percentilesVectorQ64(std::vector<float> values, const double* qs, std::size_t count);
float median(std::vector<float> values);

// NumPy 2.x float32 reductions use the 128-element, 8-accumulator pairwise
// summation tree from loops_utils.h.src. Use this only where Golden semantics
// depend on np.sum/np.mean over float32 values.
float sumFloat32(const float* values, std::size_t n) noexcept;

float rintEven(float x) noexcept;
std::int64_t roundEven(double x) noexcept;
std::uint8_t uint8Cast(float x) noexcept;
std::uint8_t rintUnitToU8(float x) noexcept;
float clip(float x, float lo, float hi) noexcept;

// Scalar equivalent of np.interp(x, xp, fp, left=..., right=...). NumPy performs
// this interpolation in float64 even when xp/fp are float32; callers may cast the
// returned value to float32 afterwards, matching V13.
double interp(double x,
              const float* xp,
              const float* fp,
              std::size_t n,
              double left,
              double right);

} // namespace restore::npcompat
