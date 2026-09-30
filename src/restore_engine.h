#pragma once

#include <opencv2/core.hpp>

#include <functional>
#include <memory>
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

// Explicit owner for one Restore SDK context. The SDK itself remains
// single-threaded internally, but its lifetime now belongs to the caller that
// owns this service rather than to a process-global hidden singleton.
class RestoreExecutionService final {
public:
    RestoreExecutionService();
    ~RestoreExecutionService();
    RestoreExecutionService(const RestoreExecutionService&) = delete;
    RestoreExecutionService& operator=(const RestoreExecutionService&) = delete;

    RestoreSdkRunStatus Process(
        const cv::Mat& inputBgr8,
        cv::Mat& outputBgr8,
        RestoreSdkDiagnostics& diagnostics,
        const std::function<bool()>& shouldCancel = {});
    void Trim() noexcept;
    void Shutdown() noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

RestoreSdkRunStatus ProcessRestoreSdkBgr8(
    RestoreExecutionService& service,
    const cv::Mat& inputBgr8,
    cv::Mat& outputBgr8,
    RestoreSdkDiagnostics& diagnostics,
    const std::function<bool()>& shouldCancel = {});

} // namespace fasticc
