#include "browse_runtime.h"
#ifdef _WIN32
#include "ui_motion_runtime.h"
#include <thread>
#endif

#include <cstdlib>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>

namespace {

void Check(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

void TestHeldKeyReleaseAndPrefetchPhaseSeparation() {
    using fasticc::AdvanceBrowseNavigation;
    using fasticc::CalculateHardwareAdaptivePrefetchHorizon;
    using fasticc::BrowseNavigationState;
    constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;

    // The first quiet interaction phase remains adjacent-only. The expanded
    // working set is a separate settled phase; these policies must not be
    // collapsed into the held-key settle timer.
    const auto rapid = CalculateHardwareAdaptivePrefetchHorizon(
        64ull * kGiB, 32ull * kGiB, false);
    const auto expanded = CalculateHardwareAdaptivePrefetchHorizon(
        64ull * kGiB, 32ull * kGiB, true);
    Check(rapid.ahead == 1u && rapid.behind == 1u,
        "rapid/expanded prefetch handoff starts with an adjacent-only window");
    Check(expanded.ahead > rapid.ahead && expanded.behind > rapid.behind,
        "settled prefetch expands only after its independent quiet boundary");

    BrowseNavigationState held{};
    held = AdvanceBrowseNavigation(held, 1, 1000u, 300u, true);
    Check(held.fast && held.visualBurst && held.lastDirection == 1,
        "held navigation enters the persistent feedback state");

    // A real key-up and a focus-loss recovery both use the same explicit
    // zero-direction retirement transition, so a lost WM_KEYUP cannot leave
    // FastView or the burst counter latched.
    const auto released = AdvanceBrowseNavigation(held, 0, 1016u, 300u);
    Check(!released.fast && !released.visualBurst && released.burstCount == 0,
        "key release retires held navigation state");
    const auto lostRelease = AdvanceBrowseNavigation(held, 0, 1600u, 300u);
    Check(!lostRelease.fast && !lostRelease.visualBurst && lostRelease.burstCount == 0,
        "lost key release recovery retires held navigation state");

    // Rapid discrete tap bursts defer only while the caller is WM_KEYUP ahead
    // of the armed 95 ms settle timer. When the settle timer itself retires a
    // lost-WM_KEYUP discrete hold, it must settle now instead of deferring back
    // to the timer that just fired.
    using fasticc::BrowseKeyHoldReleaseDisposition;
    using fasticc::ResolveBrowseKeyHoldReleaseDisposition;
    Check(ResolveBrowseKeyHoldReleaseDisposition(false, true, true) ==
              BrowseKeyHoldReleaseDisposition::DeferToArmedTapSettleTimer,
        "WM_KEYUP during rapid discrete burst keeps the armed 95 ms settle timer");
    Check(ResolveBrowseKeyHoldReleaseDisposition(false, true, false) ==
              BrowseKeyHoldReleaseDisposition::SettleDiscreteNavigationNow,
        "settle timer firing with lost WM_KEYUP during rapid burst must settle immediately");
    Check(ResolveBrowseKeyHoldReleaseDisposition(false, false, true) ==
              BrowseKeyHoldReleaseDisposition::SettleDiscreteNavigationNow,
        "isolated non-fast key release settles immediately");
    Check(ResolveBrowseKeyHoldReleaseDisposition(true, true, false) ==
              BrowseKeyHoldReleaseDisposition::RetireHeldFastNavigation &&
          ResolveBrowseKeyHoldReleaseDisposition(true, false, true) ==
              BrowseKeyHoldReleaseDisposition::RetireHeldFastNavigation,
        "held fast navigation retires FastView on both key-up and lost-key-up recovery");
}

void TestUniformDiscreteNavigation() {
    fasticc::BrowseNavigationState state{};
    std::uint64_t now = 1000u;
    // Independent down/up navigation across forward, reverse and immediate
    // turnarounds cannot manufacture held-key autorepeat, even at 150 ms.
    for (int pass = 0; pass < 3; ++pass) {
        for (int index = 0; index < 63; ++index) {
            const int direction = pass == 1 || (pass == 2 && (index % 2)) ? -1 : 1;
            state = fasticc::AdvanceBrowseNavigation(state, direction, now, 300u, false);
            Check(!state.fast && !state.visualBurst,
                "150 ms independent taps retain normal first-frame semantics");
            Check(state.lastDirection == direction, "turnaround follows the latest intent");
            now += 150u;
        }
    }
    state = fasticc::AdvanceBrowseNavigation(state, 1, now, 300u, true);
    Check(state.fast && state.visualBurst, "real autorepeat remains distinct from uniform taps");
}

void TestNavigationRibbonPhaseContinuity() {
    using fasticc::AdvanceNavigationRibbonPhase;
    using fasticc::ApplyNavigationRibbonDirection;
    using fasticc::CalculateNavigationRibbonOneShotPhase;
    using fasticc::NavigationRibbonPhaseState;
    using fasticc::StartNavigationRibbonPhase;

    const auto Near = [](double actual, double expected, const char* message) {
        Check(std::fabs(actual - expected) < 1.0e-6, message);
    };

    NavigationRibbonPhaseState state = StartNavigationRibbonPhase(1000u);
    state = AdvanceNavigationRibbonPhase(state, 1900u, 1000.0f, 1000u);
    Near(state.phase, 0.9, "persistent ribbon integrates the first monotonic delta");

    // A cadence/travel change at the same sample must preserve the current
    // phase. The old elapsed-time fmod path would recalculate 900/500 here
    // and jump backwards from 0.9 to 0.8 in the equivalent sequence.
    const double beforeSpeedChange = state.phase;
    state = AdvanceNavigationRibbonPhase(state, 1900u, 500.0f, 1000u);
    Near(state.phase, beforeSpeedChange,
        "changing persistent travel speed preserves phase");
    state = AdvanceNavigationRibbonPhase(state, 2000u, 500.0f, 1000u);
    Near(state.phase, 0.1, "new speed applies only to subsequent elapsed time");

    // A blocked UI thread must not replay an entire stale epoch on the next
    // paint. The observed timestamp is consumed while the contribution is
    // bounded to the configured catch-up window.
    state = AdvanceNavigationRibbonPhase(state, 13000u, 500.0f, 250u);
    Near(state.phase, 0.6, "long stop-frame catch-up is bounded and monotonic");
    const double afterPause = state.phase;
    state = AdvanceNavigationRibbonPhase(state, 12900u, 500.0f, 250u);
    Near(state.phase, afterPause, "clock rollback contributes no backwards motion");
    state = AdvanceNavigationRibbonPhase(state, 13000u, 500.0f, 250u);
    Near(state.phase, 0.8, "rollback sample becomes the new time baseline");

    Near(ApplyNavigationRibbonDirection(0.25f, 1), 0.25,
        "forward persistent ribbon keeps accumulated phase");
    Near(ApplyNavigationRibbonDirection(0.25f, -1), 0.75,
        "reverse persistent ribbon mirrors phase without resetting it");
    Near(ApplyNavigationRibbonDirection(1.0f, 1), 1.0,
        "forward one-shot terminal phase remains complete");
    Near(ApplyNavigationRibbonDirection(1.0f, -1), 0.0,
        "reverse one-shot terminal phase mirrors to the start");

    // Releasing and re-holding starts a fresh motion epoch under the caller's
    // explicit state transition; the helper does not retain hidden lifecycle.
    state = StartNavigationRibbonPhase(20000u);
    Near(state.phase, 0.0, "new held epoch resets phase explicitly");

    Near(CalculateNavigationRibbonOneShotPhase(250u, 1000.0f), 0.25,
        "discrete one-shot phase retains linear progress");
    Near(CalculateNavigationRibbonOneShotPhase(1500u, 1000.0f), 1.0,
        "discrete one-shot phase remains clamped at completion");
    Near(CalculateNavigationRibbonOneShotPhase(250u, 0.0f), 1.0,
        "invalid one-shot travel completes safely without wrapping");
}

int main() {
    TestHeldKeyReleaseAndPrefetchPhaseSeparation();
    TestUniformDiscreteNavigation();
    TestNavigationRibbonPhaseContinuity();
    using fasticc::RasterViewportReady;
    Check(RasterViewportReady(1600, 1200, 8000, 6000, 1280, 960), "Fit headroom is terminal");
    Check(!RasterViewportReady(720, 540, 8000, 6000, 1280, 960), "FastView remains fallback");
    Check(RasterViewportReady(600, 800, 600, 800, 1280, 960), "small native needs no overscan updecode");
    Check(RasterViewportReady(625, 2500, 2000, 8000, 1920, 2000), "portrait demand uses both axes");
    Check(!RasterViewportReady(1600, 1200, 8000, 6000, 2560, 1920), "resize makes old proxy insufficient");
    Check(RasterViewportReady(3000, 2000, 6000, 4000, 3800, 2124),
        "4K fit accepts half-IDCT within ten percent");
    Check(!RasterViewportReady(2800, 1867, 6000, 4000, 3800, 2124),
        "4K fit rejects a proxy below the ten-percent threshold");
    Check(!RasterViewportReady(1600, 1200, 0, 0, 1280, 960), "unknown source cannot prove ready");
    Check(!RasterViewportReady(1600, 200, 8000, 6000, 1280, 960), "edge alone cannot prove ready");
    for (unsigned stateBits = 0; stateBits < 32; ++stateBits) {
        const bool ready = (stateBits & 1) != 0;
        const bool neighbours = (stateBits & 2) != 0;
        const bool navigating = (stateBits & 4) != 0;
        const bool foreground = (stateBits & 8) != 0;
        const bool idle = (stateBits & 16) != 0;
        Check(fasticc::CanStartIdleRasterNative(ready, neighbours, navigating, foreground, idle) ==
            (stateBits == 19), "idle Native requires both immediate neighbours and idle resources");
    }
    fasticc::BrowseNavigationState state{0u, 0, 1, false, false};
    state = fasticc::AdvanceBrowseNavigation(state, 1, 1000u, 300u);
    Check(state.lastDirection == 1, "forward direction must be retained");
    Check(state.burstCount == 1 && !state.fast, "first discrete navigation stays on the direct viewport path");
    Check(!state.visualBurst, "first navigation must not show continuous-burst visuals");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1100u, 300u);
    Check(state.burstCount == 2 && !state.fast, "second manual tap remains outside FastView");
    Check(!state.visualBurst,
        "second manual tap must remain one-shot visual feedback, not persistent ribbon");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1200u, 300u);
    Check(state.lastDirection == -1, "rapid reversal must immediately update direction bias");
    Check(state.burstCount == 3 && !state.fast,
        "rapid manual taps must not manufacture held-key fast mode");
    Check(!state.visualBurst, "rapid manual taps must not synthesize a held-key ribbon");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1550u, 300u, true);
    Check(state.fast && state.visualBurst,
        "a real held-key repeat must enable persistent ribbon even after the initial repeat delay");

    state = fasticc::AdvanceBrowseNavigation(state, -1, 1590u, 300u, true);
    Check(state.visualBurst, "subsequent held-key repeats keep persistent ribbon active");

    state = fasticc::AdvanceBrowseNavigation(state, 1, 1600u, 300u, false);
    Check(state.lastDirection == 1, "post-hold tap must update direction bias");
    Check(!state.fast, "manual navigation leaves held-key FastView immediately");
    Check(!state.visualBurst, "a manual tap immediately leaves persistent held-key visuals");

    state = fasticc::AdvanceBrowseNavigation(state, 0, 1900u, 300u);
    Check(state.burstCount == 0 && !state.fast,
        "settle navigation resets burst count and fast mode");
    Check(!state.visualBurst, "settle navigation resets burst visuals");

    // F2.1: Pending navigation intent accumulation and replay
    fasticc::PendingNavigationIntent intent;
    Check(intent.Empty(), "initial intent must be empty");
    intent.Add(1, 10u);
    intent.Add(1, 10u);
    Check(intent.stepDelta == 2 && intent.acceptedCount == 2u && intent.lastDirection == 1,
        "Right, Right must accumulate 2 accepted steps without a fixed-size queue");
    Check(fasticc::ReplayNavigationSteps(0, 10, {1, 1}) == 2u,
        "Right, Right from 0 in 10 items must land on index 2");

    // Right, Right, Left: net +1 while preserving accepted count and last direction.
    intent.Add(-1, 10u);
    Check(intent.stepDelta == 1 && intent.acceptedCount == 3u && intent.lastDirection == -1,
        "Right, Right, Left must retain net target and final direction");
    Check(fasticc::ReplayNavigationSteps(0, 10, {1, 1, -1}) == 1u,
        "Right, Right, Left must resolve to index 1, not -1/9");

    // Wrap boundary replay
    Check(fasticc::ReplayNavigationSteps(0, 10, {-1, 1}) == 0u,
        "Left then Right at 0 wraps left to 9 and then right to 0");
    Check(fasticc::ReplayNavigationSteps(0, 10, {-1}) == 9u,
        "Left from 0 wraps to 9");

    // Generation replacement invalidates previous pending intent
    intent.Add(1, 11u);
    Check(intent.stepDelta == 1 && intent.acceptedCount == 1u &&
          intent.lastDirection == 1 && intent.generation == 11u,
        "new scan generation clears previous generation's intent");

    // Bounded-memory accumulator must never silently drop accepted navigation.
    for (int i = 0; i < 50; ++i) intent.Add(1, 11u);
    Check(intent.stepDelta == 51 && intent.acceptedCount == 51u,
        "more than 32 accepted steps must be represented without loss");

    intent.Clear();
    Check(intent.Empty() && intent.generation == 0u, "Clear resets intent");

    // Zero direction is ignored
    intent.Add(0, 12u);
    Check(intent.Empty(), "zero direction step must be ignored");

    // Startup navigation intent queued before OpenResolvedPath promotes cleanly to scan generation
    intent.AddStartup(1, 3u);
    intent.AddStartup(1, 3u);
    intent.AddStartup(-1, 3u);
    Check(intent.generation == 0u && intent.initialPathGeneration == 3u &&
          intent.stepDelta == 1 && intent.acceptedCount == 3u,
        "startup intent must bind to active initialPathGeneration while scan generation is zero");
    Check(!intent.PromoteStartupToScan(4u, 1u),
        "mismatched initialPathGeneration must not promote startup intent");
    Check(intent.PromoteStartupToScan(3u, 1u),
        "matching initialPathGeneration must promote startup intent to scan generation");
    Check(intent.generation == 1u && intent.initialPathGeneration == 0u &&
          intent.stepDelta == 1 && intent.acceptedCount == 3u,
        "promoted startup intent retains direction and counts on scan generation");
    intent.AddStartup(1, 5u);
    intent.Add(1, 13u);
    Check(intent.generation == 13u && intent.initialPathGeneration == 0u && intent.acceptedCount == 1u,
        "explicit scan-bound navigation supersedes any unpromoted startup intent");

    // Local settled-prefetch offsets count browsable candidates, not raw array slots.
    // Mixed folders must therefore match ExplorerNeighbourPath offset semantics.
    const auto mixedCandidate = [](std::size_t index) {
        return index == 0u || index == 2u || index == 5u || index == 7u;
    };
    Check(fasticc::FindDirectionalCandidateIndexNoWrap(2u, 8u, 1, 1u, mixedCandidate) ==
            std::optional<std::size_t>(5u),
        "local +1 resolves the next browsable candidate across non-image entries");
    Check(fasticc::FindDirectionalCandidateIndexNoWrap(2u, 8u, 1, 2u, mixedCandidate) ==
            std::optional<std::size_t>(7u),
        "local +2 resolves the second browsable candidate, not currentIndex+2");
    Check(fasticc::FindDirectionalCandidateIndexNoWrap(5u, 8u, -1, 2u, mixedCandidate) ==
            std::optional<std::size_t>(0u),
        "local -2 counts filtered candidates consistently");
    Check(!fasticc::FindDirectionalCandidateIndexNoWrap(2u, 8u, -1, 2u, mixedCandidate),
        "non-wrapping settled prefetch stops at the real folder boundary");

    // Bounded replay over filtered candidates must not scale with accepted input count.
    const auto evenCandidate = [](std::size_t index) { return (index % 2u) == 0u; };
    Check(fasticc::AdvanceNavigationCandidateIndex(0u, 10u, 1, 100000u, evenCandidate) == 0u,
        "large positive replay resolves by candidate modulo");
    Check(fasticc::AdvanceNavigationCandidateIndex(0u, 10u, -1, 1u, evenCandidate) == 8u,
        "reverse replay wraps over filtered candidates");
    Check(fasticc::AdvanceNavigationCandidateIndex(1u, 10u, 1, 1u, evenCandidate) == 2u,
        "non-candidate start enters nearest forward candidate on first step");
    Check(fasticc::AdvanceNavigationCandidateIndex(1u, 10u, 1, 6u, evenCandidate) == 2u,
        "non-candidate start plus whole candidate cycles remains deterministic");
    Check(fasticc::AdvanceNavigationCandidateIndex(
              0u, 10u, 1, (std::numeric_limits<std::uint64_t>::max)(), evenCandidate) == 0u,
        "maximum accepted-count replay stays bounded and modulo-correct");

    // Order failure local fallback replay: accepted intent resolves deterministically on local list
    Check(fasticc::ReplayNavigationSteps(2, 5, {1, 1}) == 4u,
        "fallback local Right, Right from index 2 in 5 items lands on 4");
    Check(fasticc::ReplayNavigationSteps(2, 5, {-1, -1}) == 0u,
        "fallback local Left, Left from index 2 in 5 items lands on 0");
    Check(fasticc::ReplayNavigationSteps(2, 5, {-1, -1, -1}) == 4u,
        "fallback local 3x Left from index 2 in 5 items wraps to 4");
    // F3.1: Hardware adaptive prefetch horizon
    constexpr std::uint64_t kGiB = 1024ull * 1024ull * 1024ull;
    constexpr std::uint64_t kMiB = 1024ull * 1024ull;

    // Unsettled must remain adjacent-only (1/1)
    const auto unsettledHorizon = fasticc::CalculateHardwareAdaptivePrefetchHorizon(64ull * kGiB, 32ull * kGiB, false);
    Check(unsettledHorizon.ahead == 1u && unsettledHorizon.behind == 1u,
        "unsettled prefetch must stay adjacent-only (1/1)");

    // 64GB healthy available RAM must yield ahead=8, behind=4 as regression anchor
    const auto horizon64 = fasticc::CalculateHardwareAdaptivePrefetchHorizon(64ull * kGiB, 32ull * kGiB, true);
    Check(horizon64.ahead == 8u && horizon64.behind == 4u,
        "64GB healthy RAM settled working set must be ahead=8, behind=4");

    // 16GB, 32GB, 128GB healthy RAM
    const auto horizon16 = fasticc::CalculateHardwareAdaptivePrefetchHorizon(16ull * kGiB, 8ull * kGiB, true);
    Check(horizon16.ahead == 2u && horizon16.behind == 1u,
        "16GB healthy RAM settled working set must be ahead=2, behind=1");

    const auto horizon32 = fasticc::CalculateHardwareAdaptivePrefetchHorizon(32ull * kGiB, 16ull * kGiB, true);
    Check(horizon32.ahead == 4u && horizon32.behind == 2u,
        "32GB healthy RAM settled working set must be ahead=4, behind=2");

    const auto horizon128 = fasticc::CalculateHardwareAdaptivePrefetchHorizon(128ull * kGiB, 64ull * kGiB, true);
    Check(horizon128.ahead == 12u && horizon128.behind == 6u,
        "128GB healthy RAM settled working set must clamp ahead to 12");

    // Low available RAM contraction
    const auto horizonLow2 = fasticc::CalculateHardwareAdaptivePrefetchHorizon(64ull * kGiB, 1500ull * kMiB, true);
    Check(horizonLow2.ahead <= 2u && horizonLow2.behind == 1u,
        "available RAM < 2GB must contract working set");

    const auto horizonLow1 = fasticc::CalculateHardwareAdaptivePrefetchHorizon(64ull * kGiB, 500ull * kMiB, true);
    Check(horizonLow1.ahead == 1u && horizonLow1.behind == 1u,
        "available RAM < 1GB must contract to 1/1");

    // F3.1: Hardware adaptive CPU soft quota
    // 64GB healthy RAM: clamp to 2GiB
    const auto quota64 = fasticc::CalculateHardwareAdaptiveCpuSoftQuota(64ull * kGiB, 32ull * kGiB);
    Check(quota64 == 2048ull * kMiB, "64GB healthy RAM CPU soft quota must be 2GiB");

    // 16GB healthy RAM: 512MiB
    const auto quota16 = fasticc::CalculateHardwareAdaptiveCpuSoftQuota(16ull * kGiB, 4ull * kGiB);
    Check(quota16 == 512ull * kMiB, "16GB healthy RAM CPU soft quota must be 512MiB");

    // Severe memory pressure: clamp to 384MiB floor
    const auto quotaLow = fasticc::CalculateHardwareAdaptiveCpuSoftQuota(16ull * kGiB, 500ull * kMiB);
    Check(quotaLow == 384ull * kMiB, "severe memory pressure must clamp to 384MiB floor");

    // F3.1 + Stage D: Adaptive cache item limit (accounting for firmware reservation)
    Check(fasticc::CalculateAdaptiveCacheItemLimit(64ull * kGiB) == 48u,
        "64GB RAM item limit must be 48");
    Check(fasticc::CalculateAdaptiveCacheItemLimit(60ull * kGiB) == 48u,
        "60GB firmware-reserved RAM item limit must still hit 48 tier");
    Check(fasticc::CalculateAdaptiveCacheItemLimit(32ull * kGiB) == 32u,
        "32GB RAM item limit must be 32");
    Check(fasticc::CalculateAdaptiveCacheItemLimit(28ull * kGiB) == 32u,
        "28GB firmware-reserved RAM item limit must still hit 32 tier");
    Check(fasticc::CalculateAdaptiveCacheItemLimit(16ull * kGiB) == 16u,
        "16GB RAM item limit must be 16");

    // F3.1: Settled working-set priority: two forward ViewportReady targets
    // first, then the reverse hot ring. This matches repeated one-direction taps.
    const auto settledOffsets = fasticc::BuildSettledWorkingSetOffsets(1, 8, 4);
    Check(settledOffsets.size() == 12u, "8 ahead + 4 behind must produce 12 offsets");
    Check(settledOffsets[0] == 1 && settledOffsets[1] == 2 &&
          settledOffsets[2] == -1 && settledOffsets[3] == -2,
        "forward +1/+2 must precede reverse hot neighbours");
    const auto reverseSettledOffsets = fasticc::BuildSettledWorkingSetOffsets(-1, 4, 3);
    Check(reverseSettledOffsets.size() == 7u, "reverse working set preserves requested horizon");
    Check(reverseSettledOffsets[0] == -1 && reverseSettledOffsets[1] == -2 &&
          reverseSettledOffsets[2] == 1 && reverseSettledOffsets[3] == 2,
        "direction reversal must immediately invert hot-neighbour priority");

#ifdef _WIN32
    // P1-5: QPC-backed UiMotionRuntime clock must stay strictly monotonic and
    // smoothly advance across 4 ms (240Hz) and 7 ms (144Hz) steps without a
    // 15.6 ms staircase plateau.
    {
        using fasticc::UiMotionRuntime;
        const std::uint64_t t0Us = UiMotionRuntime::MonotonicMicrosecondsNow();
        const std::uint64_t t0Ms = UiMotionRuntime::MonotonicMillisecondsNow();
        const double t0Precise = UiMotionRuntime::MonotonicMillisecondsPreciseNow();
        Check(t0Us >= 1u && t0Ms >= 1u && t0Precise > 0.0,
            "QPC monotonic clock must never return zero sentinel");
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const std::uint64_t t1Us = UiMotionRuntime::MonotonicMicrosecondsNow();
        const std::uint64_t t1Ms = UiMotionRuntime::MonotonicMillisecondsNow();
        const double t1Precise = UiMotionRuntime::MonotonicMillisecondsPreciseNow();
        Check(t1Us > t0Us && t1Ms >= t0Ms && t1Precise > t0Precise,
            "QPC monotonic clock must advance across sub-15.6ms sleeps");

        for (const std::uint64_t stepMs : {4u, 7u}) {
            const std::uint64_t startMs = 100000u;
            float previous = 0.0f;
            for (std::uint64_t sample = 1u; sample <= 20u; ++sample) {
                const float progress = UiMotionRuntime::Progress(
                    startMs, 240u, startMs + sample * stepMs);
                Check(progress > previous && progress <= 1.0f,
                    "UiMotionRuntime::Progress must strictly advance on 4ms/7ms ticks");
                previous = progress;
            }
            const std::uint64_t startUs = 100000000ull;
            float previousUs = 0.0f;
            for (std::uint64_t sample = 1u; sample <= 20u; ++sample) {
                const float progress = UiMotionRuntime::ProgressUs(
                    startUs, 240u, startUs + sample * stepMs * 1000ull);
                Check(progress > previousUs && progress <= 1.0f,
                    "UiMotionRuntime::ProgressUs must strictly advance on 4ms/7ms ticks");
                previousUs = progress;
            }
        }
    }
#endif

    std::cout << "PASS: browse navigation state\n";
    return 0;
}
