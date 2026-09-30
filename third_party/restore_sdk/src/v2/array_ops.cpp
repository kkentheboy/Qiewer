#include "v2/array_ops.h"

#include <xtensor/containers/xadapt.hpp>
#include <xtensor/core/xoperation.hpp>
#include <xtensor/views/xview.hpp>

#include <array>
#include <cstddef>

namespace restore::v2 {

void clipAbDeltaInPlace(cv::Mat& dab, float lo, float hi) {
    CV_Assert(dab.type() == CV_32FC2);
    cv::Mat storage = dab.isContinuous() ? dab : dab.clone();
    const std::array<std::size_t, 3> shape{
        static_cast<std::size_t>(storage.rows),
        static_cast<std::size_t>(storage.cols),
        2U
    };
    auto x = xt::adapt(storage.ptr<float>(), storage.total() * 2U, xt::no_ownership(), shape);
    x = xt::where(x < lo, lo, xt::where(x > hi, hi, x));
    if (storage.data != dab.data) storage.copyTo(dab);
}

void composeLabAbDelta(cv::Mat& out_lab,
                       const cv::Mat& dab,
                       bool clip_delta,
                       float lo,
                       float hi) {
    CV_Assert(out_lab.type() == CV_32FC3);
    CV_Assert(dab.type() == CV_32FC2);
    CV_Assert(out_lab.size() == dab.size());

    // cv::Mat ROI views can be strided.  Keep xtensor semantics simple and
    // exact by adapting contiguous storage; copy back only when a clone was needed.
    cv::Mat lab_storage = out_lab.isContinuous() ? out_lab : out_lab.clone();
    cv::Mat dab_storage = dab.isContinuous() ? dab : dab.clone();

    const std::array<std::size_t, 3> lab_shape{
        static_cast<std::size_t>(lab_storage.rows),
        static_cast<std::size_t>(lab_storage.cols),
        3U
    };
    const std::array<std::size_t, 3> dab_shape{
        static_cast<std::size_t>(dab_storage.rows),
        static_cast<std::size_t>(dab_storage.cols),
        2U
    };

    auto lab_x = xt::adapt(lab_storage.ptr<float>(),
                           lab_storage.total() * 3U,
                           xt::no_ownership(),
                           lab_shape);
    auto dab_x = xt::adapt(dab_storage.ptr<float>(),
                           dab_storage.total() * 2U,
                           xt::no_ownership(),
                           dab_shape);

    auto a = xt::view(lab_x, xt::all(), xt::all(), 1);
    auto b = xt::view(lab_x, xt::all(), xt::all(), 2);
    auto da = xt::view(dab_x, xt::all(), xt::all(), 0);
    auto db = xt::view(dab_x, xt::all(), xt::all(), 1);

    if (clip_delta) {
        const auto safe_da = xt::where(da < lo, lo, xt::where(da > hi, hi, da));
        const auto safe_db = xt::where(db < lo, lo, xt::where(db > hi, hi, db));
        a += safe_da;
        b += safe_db;
    } else {
        a += da;
        b += db;
    }

    if (lab_storage.data != out_lab.data) lab_storage.copyTo(out_lab);
}

} // namespace restore::v2
