#include "ipc/restore_worker_client_win.h"
#include "restore_engine.h"

#include <opencv2/core.hpp>

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    using fasticc::ipc::restoreworker::RestoreWorkerClient;
    using fasticc::ipc::restoreworker::TransportOutcome;

    assert(RestoreWorkerClient::WorkerExecutableAvailable());

    // 1. Direct instance-owned RestoreWorkerClient test (including pull-handle transfer,
    // crash fail-closed recovery, Trim, and Shutdown).
    {
        RestoreWorkerClient client;
        constexpr std::uint32_t w = 64u;
        constexpr std::uint32_t h = 48u;
        constexpr std::uint32_t stride = w * 3u;
        std::vector<std::uint8_t> input(static_cast<std::size_t>(stride) * h, 128u);
        std::vector<std::uint8_t> output(static_cast<std::size_t>(stride) * h, 0u);
        fasticc::RestoreSdkRunStatus status = fasticc::RestoreSdkRunStatus::Failed;
        fasticc::RestoreSdkDiagnostics diag{};

        const TransportOutcome first = client.ProcessBgr8(
            w, h, stride, input.data(), stride, output.data(), status, diag);
        assert(first == TransportOutcome::Completed);
        assert(status == fasticc::RestoreSdkRunStatus::Success ||
               status == fasticc::RestoreSdkRunStatus::Unavailable);
        const std::uint32_t pid1 = client.WorkerProcessIdForTest();
        assert(pid1 != 0u);
        assert(client.ResourceTransferAttemptsForTest() == 1u);

        // Cancel before transport leaves worker idle and returns Cancelled.
        TransportOutcome cancelOutcome = client.ProcessBgr8(
            w, h, stride, input.data(), stride, output.data(), status, diag,
            []() { return true; });
        assert(cancelOutcome == TransportOutcome::Cancelled);
        assert(status == fasticc::RestoreSdkRunStatus::Cancelled);

        // Trim & crash simulation: terminate worker PID, verify next call cleanly relaunches.
        client.Trim();
        client.TerminateWorkerForTest();
        assert(client.WorkerProcessIdForTest() == 0u);

        const TransportOutcome recovered = client.ProcessBgr8(
            w, h, stride, input.data(), stride, output.data(), status, diag);
        assert(recovered == TransportOutcome::Completed);
        assert(client.WorkerProcessIdForTest() != 0u);
        assert(client.ResourceTransferAttemptsForTest() == 2u);

        client.Shutdown();
        assert(client.WorkerProcessIdForTest() == 0u);
    }

    // 2. RestoreExecutionService integration must keep Qiewer free of restore_sdk.dll
    // when QiewerRestoreWorker.exe is active.
    {
        fasticc::RestoreExecutionService service;
        cv::Mat in(48, 64, CV_8UC3, cv::Scalar(100, 120, 140));
        cv::Mat out;
        fasticc::RestoreSdkDiagnostics diag{};
        const auto runStatus = fasticc::ProcessRestoreSdkBgr8(service, in, out, diag);
        assert(runStatus == fasticc::RestoreSdkRunStatus::Success ||
               runStatus == fasticc::RestoreSdkRunStatus::Unavailable);
        assert(GetModuleHandleW(L"restore_sdk.dll") == nullptr);
        service.Trim();
        service.Shutdown();
    }

    std::cout << "PASS: QiewerRestoreWorkerTests\n";
    return 0;
}
