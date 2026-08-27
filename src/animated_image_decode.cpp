#include "animated_image_decode.h"

namespace fasticc {
namespace {

bool IsCancelled(const std::function<bool()>& shouldCancel) {
    return shouldCancel && shouldCancel();
}

HRESULT CancelledHr() {
    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

}  // namespace

AnimatedImageDecodePlan PlanAnimatedImageDecode(const AnimatedImageDecodeRequest& request) {
    AnimatedImageDecodePlan plan;
    if (IsCancelled(request.shouldCancel)) {
        plan.disposition = AnimatedImageDecodeDisposition::Cancelled;
        plan.status = CancelledHr();
        return plan;
    }
    if (request.frameCount <= 1u) {
        return plan;
    }
    if (request.sourceWidth == 0u || request.sourceHeight == 0u || request.maximumBytes == 0u) {
        plan.disposition = AnimatedImageDecodeDisposition::Rejected;
        plan.status = E_INVALIDARG;
        return plan;
    }
    if (request.mode == AnimatedImageDecodeMode::BackgroundPrefetch) {
        plan.disposition = AnimatedImageDecodeDisposition::FirstFrameProxy;
        plan.markDisplayProxy = true;
        plan.status = S_OK;
        return plan;
    }

    plan.proxyPlan = BuildAnimationProxyPlan(
        request.sourceWidth,
        request.sourceHeight,
        request.frameCount,
        request.maximumBytes,
        request.maximumEdge,
        request.minimumScale);
    if (!plan.proxyPlan.playable) {
        plan.disposition = AnimatedImageDecodeDisposition::Rejected;
        plan.status = S_FALSE;
        return plan;
    }
    plan.disposition = AnimatedImageDecodeDisposition::FullAnimation;
    plan.status = S_OK;
    return plan;
}

HRESULT RunAnimatedImageDecode(
    const AnimatedImageDecodeRequest& request,
    const AnimatedImageDecodeCallbacks& callbacks,
    AnimatedImageDecodePlan* completedPlan) {
    AnimatedImageDecodePlan plan = PlanAnimatedImageDecode(request);
    if (completedPlan) *completedPlan = plan;
    if (plan.disposition == AnimatedImageDecodeDisposition::Cancelled ||
        plan.disposition == AnimatedImageDecodeDisposition::Rejected ||
        plan.disposition == AnimatedImageDecodeDisposition::NotAnimated) {
        return plan.status;
    }

    HRESULT result = E_NOTIMPL;
    if (plan.disposition == AnimatedImageDecodeDisposition::FullAnimation) {
        if (callbacks.decodeFullAnimation) {
            result = callbacks.decodeFullAnimation(plan.proxyPlan, request.shouldCancel);
        }
    } else if (plan.disposition == AnimatedImageDecodeDisposition::FirstFrameProxy) {
        if (callbacks.decodeFirstFrame) {
            result = callbacks.decodeFirstFrame(plan.markDisplayProxy, request.shouldCancel);
        }
    }
    if (IsCancelled(request.shouldCancel)) {
        plan.disposition = AnimatedImageDecodeDisposition::Cancelled;
        plan.status = CancelledHr();
        if (completedPlan) *completedPlan = plan;
        return plan.status;
    }
    plan.status = result;
    if (completedPlan) *completedPlan = plan;
    return result;
}

}  // namespace fasticc
