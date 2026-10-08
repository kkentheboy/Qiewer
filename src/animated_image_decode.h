#pragma once

#include "animation_runtime.h"

#include <functional>
#include <string>

#include <windows.h>

namespace fasticc {

// This policy boundary deliberately has no WIC, COM, or DecodedImage dependency.
// Callers keep the existing GIF/APNG compositors; they provide the actual decoder
// callbacks while this module owns foreground/background and cancellation policy.
enum class AnimatedImageDecodeMode : unsigned char {
    Foreground,
    BackgroundPrefetch,
};

struct AnimatedImageDecodeRequest {
    AnimatedImageDecodeMode mode = AnimatedImageDecodeMode::Foreground;
    std::uint32_t sourceWidth = 0u;
    std::uint32_t sourceHeight = 0u;
    std::uint32_t frameCount = 0u;
    std::uint32_t maximumEdge = 0u;
    std::uint64_t maximumBytes = 0u;
    double minimumScale = 0.10;
    std::function<bool()> shouldCancel;
};

enum class AnimatedImageDecodeDisposition : unsigned char {
    NotAnimated,
    FullAnimation,
    FirstFrameProxy,
    Rejected,
    Cancelled,
};

struct AnimatedImageDecodePlan {
    AnimatedImageDecodeDisposition disposition = AnimatedImageDecodeDisposition::NotAnimated;
    AnimationProxyPlan proxyPlan;
    bool markDisplayProxy = false;
    HRESULT status = S_FALSE;
};

// Produces the policy-only decision. A foreground request keeps full animation
// playback and uses the existing bounded proxy planner. Background prefetch
// intentionally chooses frame zero and marks it incomplete so the foreground
// caller can schedule its full-animation upgrade.
AnimatedImageDecodePlan PlanAnimatedImageDecode(const AnimatedImageDecodeRequest& request);

struct AnimatedImageDecodeCallbacks {
    std::function<HRESULT(const AnimationProxyPlan&, const std::function<bool()>&)> decodeFullAnimation;
    std::function<HRESULT(bool markDisplayProxy, const std::function<bool()>&)> decodeFirstFrame;
};

// Dispatches only the selected strategy and preserves decoder HRESULTs. A
// cancellation observed before or after the callback wins over a successful
// decode, preventing an obsolete background result from being published.
HRESULT RunAnimatedImageDecode(
    const AnimatedImageDecodeRequest& request,
    const AnimatedImageDecodeCallbacks& callbacks,
    AnimatedImageDecodePlan* completedPlan = nullptr);

// Reads raw WebP ANMF frame durations without applying the viewer's delay
// normalization policy. The output is replaced only after the entire RIFF
// container has passed its bounds, padding, and expected-frame-count checks.
HRESULT ReadWebpAnimationDelays(
    const std::wstring& path,
    std::uint32_t expectedFrameCount,
    std::vector<std::uint32_t>& delaysMs,
    const std::function<bool()>& shouldCancel = {});

}  // namespace fasticc
