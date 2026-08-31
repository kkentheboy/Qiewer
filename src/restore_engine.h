#pragma once

#include <opencv2/core.hpp>

#include <functional>
#include <string>

namespace fasticc {

enum class RestoreSdkRunStatus {
    Success,
    Cancelled,
    Unavailable,
    Failed,
};

struct RestoreSdkDiagnostics {
    double totalMs = 0.0;
    std::string mode;
    std::string repairRoute;
    std::string backendUsed;
    std::string deviceName;
    std::string error;
};

RestoreSdkRunStatus ProcessRestoreSdkBgr8(
    const cv::Mat& inputBgr8,
    cv::Mat& outputBgr8,
    RestoreSdkDiagnostics& diagnostics,
    const std::function<bool()>& shouldCancel = {});

void TrimRestoreSdkCaches() noexcept;

} // namespace fasticc
