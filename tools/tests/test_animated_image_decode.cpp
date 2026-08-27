#include "../../src/animated_image_decode.h"

#include <cstdio>
#include <wincodec.h>

namespace {

int g_failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
            ++g_failures; \
        } \
    } while (false)

fasticc::AnimatedImageDecodeRequest AnimatedRequest() {
    fasticc::AnimatedImageDecodeRequest request;
    request.sourceWidth = 800u;
    request.sourceHeight = 600u;
    request.frameCount = 12u;
    request.maximumBytes = 64u * 1024u * 1024u;
    return request;
}

void TestForegroundUsesFullAnimation() {
    const auto plan = fasticc::PlanAnimatedImageDecode(AnimatedRequest());
    CHECK(plan.disposition == fasticc::AnimatedImageDecodeDisposition::FullAnimation);
    CHECK(plan.status == S_OK);
    CHECK(plan.proxyPlan.playable);
    CHECK(!plan.markDisplayProxy);

    int fullCalls = 0;
    int firstCalls = 0;
    const HRESULT result = fasticc::RunAnimatedImageDecode(
        AnimatedRequest(),
        { [&fullCalls](const fasticc::AnimationProxyPlan& proxy, const std::function<bool()>&) {
              ++fullCalls;
              CHECK(proxy.playable);
              return S_OK;
          },
          [&firstCalls](bool, const std::function<bool()>&) {
              ++firstCalls;
              return E_FAIL;
          } });
    CHECK(result == S_OK);
    CHECK(fullCalls == 1);
    CHECK(firstCalls == 0);
}

void TestBackgroundUsesFirstFrameProxy() {
    auto request = AnimatedRequest();
    request.mode = fasticc::AnimatedImageDecodeMode::BackgroundPrefetch;
    const auto plan = fasticc::PlanAnimatedImageDecode(request);
    CHECK(plan.disposition == fasticc::AnimatedImageDecodeDisposition::FirstFrameProxy);
    CHECK(plan.status == S_OK);
    CHECK(plan.markDisplayProxy);

    bool sawProxy = false;
    const HRESULT result = fasticc::RunAnimatedImageDecode(
        request,
        { {}, [&sawProxy](bool markDisplayProxy, const std::function<bool()>&) {
              sawProxy = markDisplayProxy;
              return S_OK;
          } });
    CHECK(result == S_OK);
    CHECK(sawProxy);
}

void TestCancellationAndFailurePropagation() {
    auto cancelled = AnimatedRequest();
    cancelled.shouldCancel = [] { return true; };
    const auto cancelledPlan = fasticc::PlanAnimatedImageDecode(cancelled);
    CHECK(cancelledPlan.disposition == fasticc::AnimatedImageDecodeDisposition::Cancelled);
    CHECK(cancelledPlan.status == HRESULT_FROM_WIN32(ERROR_CANCELLED));

    bool cancelAfterCallback = false;
    auto request = AnimatedRequest();
    request.shouldCancel = [&cancelAfterCallback] { return cancelAfterCallback; };
    fasticc::AnimatedImageDecodePlan completed;
    const HRESULT cancellation = fasticc::RunAnimatedImageDecode(
        request,
        { [&cancelAfterCallback](const fasticc::AnimationProxyPlan&, const std::function<bool()>&) {
              cancelAfterCallback = true;
              return S_OK;
          }, {} },
        &completed);
    CHECK(cancellation == HRESULT_FROM_WIN32(ERROR_CANCELLED));
    CHECK(completed.disposition == fasticc::AnimatedImageDecodeDisposition::Cancelled);

    const HRESULT decoderFailure = fasticc::RunAnimatedImageDecode(
        AnimatedRequest(), { [](const fasticc::AnimationProxyPlan&, const std::function<bool()>&) {
            return WINCODEC_ERR_BADIMAGE;
        }, {} });
    CHECK(decoderFailure == WINCODEC_ERR_BADIMAGE);
}

void TestStaticAndInvalidInputsDoNotDispatch() {
    auto staticImage = AnimatedRequest();
    staticImage.frameCount = 1u;
    CHECK(fasticc::PlanAnimatedImageDecode(staticImage).disposition ==
        fasticc::AnimatedImageDecodeDisposition::NotAnimated);

    auto invalid = AnimatedRequest();
    invalid.maximumBytes = 0u;
    const auto invalidPlan = fasticc::PlanAnimatedImageDecode(invalid);
    CHECK(invalidPlan.disposition == fasticc::AnimatedImageDecodeDisposition::Rejected);
    CHECK(invalidPlan.status == E_INVALIDARG);
    CHECK(fasticc::RunAnimatedImageDecode(invalid, {}) == E_INVALIDARG);
}

}  // namespace

int main() {
    TestForegroundUsesFullAnimation();
    TestBackgroundUsesFirstFrameProxy();
    TestCancellationAndFailurePropagation();
    TestStaticAndInvalidInputsDoNotDispatch();
    return g_failures == 0 ? 0 : 1;
}
