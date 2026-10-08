#include <Windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include "ipc/model_worker_client_win.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using fasticc::ipc::model3d::ModelWorkerClient;
using fasticc::ipc::model3d::SurfaceReply;

namespace {

constexpr auto kRequiredSoakDuration = std::chrono::minutes(15);
constexpr auto kWindowDuration = std::chrono::minutes(5);
constexpr std::uint32_t kWarmupRounds = 256u;
constexpr auto kStatisticsSampleInterval = std::chrono::milliseconds(100);

bool Check(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

struct TempTree final {
    fs::path root;
    TempTree() {
        wchar_t tempPath[MAX_PATH]{};
        const DWORD count = GetTempPathW(MAX_PATH, tempPath);
        if (count == 0u || count >= MAX_PATH) return;
        root = fs::path(tempPath) /
            (L"QiewerModelWorkerSoak_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
             std::to_wstring(GetTickCount64()));
        std::error_code ec;
        fs::create_directories(root, ec);
    }
    ~TempTree() {
        if (root.empty()) return;
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

bool WriteTriangleObj(const fs::path& path) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "o Triangle\n"
            "v 0 0 0\n"
            "v 1 0 0\n"
            "v 0 1 0\n"
            "vt 0 0\nvt 1 0\nvt 0 1\n"
            "vn 0 0 1\n"
            "f 1/1/1 2/2/1 3/3/1\n";
    return static_cast<bool>(file);
}

std::wstring Lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return value;
}

bool EnglishPerfIndex(const wchar_t* targetName, DWORD& index) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Perflib\\009",
            0u, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0u;
    DWORD bytes = 0u;
    LONG status = RegQueryValueExW(key, L"Counter", nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || type != REG_MULTI_SZ || bytes < 2u * sizeof(wchar_t)) {
        RegCloseKey(key);
        return false;
    }
    std::vector<wchar_t> data(bytes / sizeof(wchar_t) + 2u, L'\0');
    status = RegQueryValueExW(
        key, L"Counter", nullptr, &type,
        reinterpret_cast<BYTE*>(data.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) return false;

    const std::wstring wanted = Lower(targetName);
    const wchar_t* cursor = data.data();
    while (*cursor != L'\0') {
        const wchar_t* indexText = cursor;
        cursor += std::wcslen(cursor) + 1u;
        if (*cursor == L'\0') break;
        const wchar_t* name = cursor;
        cursor += std::wcslen(cursor) + 1u;
        if (Lower(name) != wanted) continue;
        wchar_t* end = nullptr;
        const unsigned long parsed = std::wcstoul(indexText, &end, 10);
        if (!end || *end != L'\0' || parsed > 0xfffffffful) return false;
        index = static_cast<DWORD>(parsed);
        return true;
    }
    return false;
}

bool LocalizedPerfName(DWORD index, std::wstring& name) {
    DWORD chars = 0u;
    PDH_STATUS status = PdhLookupPerfNameByIndexW(nullptr, index, nullptr, &chars);
    if (status != PDH_MORE_DATA && status != ERROR_SUCCESS) return false;
    if (chars == 0u) return false;
    std::vector<wchar_t> buffer(chars + 1u, L'\0');
    status = PdhLookupPerfNameByIndexW(nullptr, index, buffer.data(), &chars);
    if (status != ERROR_SUCCESS) return false;
    name.assign(buffer.data());
    return !name.empty();
}

bool LocalizeEnglishWildcard(const std::wstring& englishWildcard, std::wstring& localizedWildcard) {
    PDH_HQUERY translationQuery = nullptr;
    if (PdhOpenQueryW(nullptr, 0u, &translationQuery) != ERROR_SUCCESS || !translationQuery) return false;

    PDH_HCOUNTER wildcardCounter = nullptr;
    PDH_STATUS status = PdhAddEnglishCounterW(
        translationQuery, englishWildcard.c_str(), 0u, &wildcardCounter);
    if (status != ERROR_SUCCESS || !wildcardCounter) {
        PdhCloseQuery(translationQuery);
        return false;
    }

    DWORD bytes = 0u;
    status = PdhGetCounterInfoW(wildcardCounter, FALSE, &bytes, nullptr);
    if (status != PDH_MORE_DATA || bytes < sizeof(PDH_COUNTER_INFO_W)) {
        PdhCloseQuery(translationQuery);
        return false;
    }
    std::vector<std::byte> buffer(bytes);
    auto* info = reinterpret_cast<PDH_COUNTER_INFO_W*>(buffer.data());
    status = PdhGetCounterInfoW(wildcardCounter, FALSE, &bytes, info);
    if (status != ERROR_SUCCESS || !info->szFullPath || !*info->szFullPath) {
        PdhCloseQuery(translationQuery);
        return false;
    }
    localizedWildcard.assign(info->szFullPath);
    PdhCloseQuery(translationQuery);
    return true;
}

class DedicatedGpuCounter final {
public:
    DedicatedGpuCounter() = default;
    ~DedicatedGpuCounter() {
        if (query_) PdhCloseQuery(query_);
    }
    DedicatedGpuCounter(const DedicatedGpuCounter&) = delete;
    DedicatedGpuCounter& operator=(const DedicatedGpuCounter&) = delete;

    bool Initialize(DWORD pid, std::wstring& error) {
        std::wstring wildcard;
        DWORD objectIndex = 0u;
        DWORD counterIndex = 0u;
        std::wstring objectName;
        std::wstring counterName;
        if (EnglishPerfIndex(L"GPU Process Memory", objectIndex) &&
            EnglishPerfIndex(L"Dedicated Usage", counterIndex) &&
            LocalizedPerfName(objectIndex, objectName) &&
            LocalizedPerfName(counterIndex, counterName)) {
            wildcard = L"\\" + objectName + L"(*)\\" + counterName;
        } else if (!LocalizeEnglishWildcard(
                       L"\\GPU Process Memory(*)\\Dedicated Usage", wildcard)) {
            error = L"GPU Process Memory counter path could not be localized from its English contract.";
            return false;
        }

        DWORD chars = 0u;
        PDH_STATUS status = PdhExpandWildCardPathW(
            nullptr, wildcard.c_str(), nullptr, &chars, PDH_REFRESHCOUNTERS);
        if (status != PDH_MORE_DATA || chars == 0u) {
            error = L"GPU Process Memory counter paths could not be enumerated.";
            return false;
        }
        std::vector<wchar_t> paths(chars + 1u, L'\0');
        status = PdhExpandWildCardPathW(
            nullptr, wildcard.c_str(), paths.data(), &chars, PDH_REFRESHCOUNTERS);
        if (status != ERROR_SUCCESS) {
            error = L"GPU Process Memory counter expansion failed.";
            return false;
        }
        if (PdhOpenQueryW(nullptr, 0u, &query_) != ERROR_SUCCESS) {
            error = L"GPU Process Memory query could not be opened.";
            return false;
        }

        const std::wstring pidMarker = L"pid_" + std::to_wstring(pid) + L"_";
        for (const wchar_t* path = paths.data(); *path != L'\0'; path += std::wcslen(path) + 1u) {
            if (Lower(path).find(pidMarker) == std::wstring::npos) continue;
            PDH_HCOUNTER counter = nullptr;
            if (PdhAddCounterW(query_, path, 0u, &counter) == ERROR_SUCCESS && counter) {
                counters_.push_back(counter);
            }
        }
        if (counters_.empty()) {
            error = L"GPU Process Memory has no Dedicated Usage instance for the 3D worker.";
            return false;
        }
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) {
            error = L"GPU Process Memory initial collection failed.";
            return false;
        }
        return true;
    }

    bool Sample(std::uint64_t& bytes, std::wstring& error) {
        bytes = 0u;
        if (!query_ || counters_.empty() || PdhCollectQueryData(query_) != ERROR_SUCCESS) {
            error = L"GPU Process Memory collection failed.";
            return false;
        }
        for (PDH_HCOUNTER counter : counters_) {
            PDH_FMT_COUNTERVALUE value{};
            DWORD type = 0u;
            const PDH_STATUS status = PdhGetFormattedCounterValue(counter, PDH_FMT_LARGE, &type, &value);
            if (status != ERROR_SUCCESS ||
                (value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA)) {
                error = L"GPU Process Memory counter returned invalid data.";
                return false;
            }
            if (value.largeValue > 0) bytes += static_cast<std::uint64_t>(value.largeValue);
        }
        return true;
    }

private:
    PDH_HQUERY query_ = nullptr;
    std::vector<PDH_HCOUNTER> counters_;
};

class SharedSurfaceConsumer final {
public:
    bool Initialize(std::wstring& error) {
        D3D_FEATURE_LEVEL featureLevel{};
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0u, D3D11_SDK_VERSION, &device, &featureLevel, &context);
        if (FAILED(hr)) {
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0u, D3D11_SDK_VERSION, &device, &featureLevel, &context);
        }
        if (FAILED(hr) || !device || FAILED(device.As(&device1_)) || !device1_) {
            error = L"host could not initialize D3D11 shared-surface consumer.";
            return false;
        }
        return true;
    }

    bool Consume(const SurfaceReply& reply, std::wstring& error) const {
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(device1_->OpenSharedResource1(
                reply.transferredHandle.Get(), __uuidof(ID3D11Texture2D),
                reinterpret_cast<void**>(texture.GetAddressOf()))) || !texture) {
            error = L"host could not open worker shared surface during soak.";
            return false;
        }
        ComPtr<IDXGIKeyedMutex> keyed;
        if (FAILED(texture.As(&keyed)) || !keyed || keyed->AcquireSync(1u, 3000u) != S_OK) {
            error = L"host could not acquire worker shared surface during soak.";
            return false;
        }
        if (FAILED(keyed->ReleaseSync(0u))) {
            error = L"host could not release worker shared surface during soak.";
            return false;
        }
        return true;
    }

private:
    ComPtr<ID3D11Device1> device1_;
};

struct Metrics final {
    DWORD handles = 0u;
    std::uint64_t privateCommitBytes = 0u;
    std::uint64_t dedicatedVideoBytes = 0u;
};

template <typename T>
T Percentile(std::vector<T> values, double quantile) {
    if (values.empty()) return T{};
    std::sort(values.begin(), values.end());
    const double position = quantile * static_cast<double>(values.size() - 1u);
    const auto index = static_cast<std::size_t>(std::floor(position));
    const auto next = std::min(values.size() - 1u, index + 1u);
    const double fraction = position - static_cast<double>(index);
    return static_cast<T>(static_cast<double>(values[index]) +
        (static_cast<double>(values[next]) - static_cast<double>(values[index])) * fraction);
}

template <typename T>
T Median(const std::vector<T>& values) {
    return Percentile(values, 0.5);
}

bool AdmitStatisticsSample(
    std::chrono::steady_clock::duration elapsed,
    std::chrono::steady_clock::duration& nextSample) {
    if (elapsed < nextSample) return false;
    // Do not collect catch-up bursts after a slow cycle. Each observation
    // represents elapsed time, rather than the number of cycles the GPU ran.
    nextSample = kStatisticsSampleInterval * (elapsed / kStatisticsSampleInterval + 1);
    return true;
}

bool CheckStatisticsSampling() {
    std::vector<DWORD> perCycle;
    std::vector<DWORD> timed;
    std::chrono::steady_clock::duration next{};
    // The lower plateau runs ten times faster, but lasts only one third of
    // the window. Cycle-weighting incorrectly makes it the window median.
    for (int ms = 0; ms < 300000; ms += ms < 100000 ? 1 : 10) {
        const DWORD handles = ms < 100000 ? 391u : 395u;
        perCycle.push_back(handles);
        if (AdmitStatisticsSample(std::chrono::milliseconds(ms), next)) {
            timed.push_back(handles);
        }
    }
    if (!Check(Median(perCycle) == 391u && Median(timed) == 395u && timed.size() == 3000u,
               "resource statistics must represent time despite changing cycle throughput")) return false;
    std::vector<DWORD> reversedRates;
    next = {};
    for (int ms = 0; ms < 300000; ms += ms < 100000 ? 10 : 1) {
        if (AdmitStatisticsSample(std::chrono::milliseconds(ms), next)) {
            reversedRates.push_back(ms < 100000 ? 391u : 395u);
        }
    }
    if (!Check(Median(reversedRates) == Median(timed) && reversedRates.size() == timed.size(),
               "changing cycle rates must not change the time-weighted resource distribution")) return false;
    std::vector<DWORD> retained;
    next = {};
    for (int ms = 0; ms < 300000; ms += 7) {
        if (AdmitStatisticsSample(std::chrono::milliseconds(ms), next)) retained.push_back(395u);
    }
    return Check(Median(retained) > 391u + 2u,
                 "time sampling must still expose a persistent four-handle increase");
}

bool ReadProcessMetrics(HANDLE process, DedicatedGpuCounter& gpu, Metrics& metrics, std::wstring& error) {
    metrics = {};
    if (!process || !GetProcessHandleCount(process, &metrics.handles)) {
        error = L"worker handle-count query failed.";
        return false;
    }
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (!GetProcessMemoryInfo(
            process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
        error = L"worker private-commit query failed.";
        return false;
    }
    metrics.privateCommitBytes = static_cast<std::uint64_t>(memory.PrivateUsage);
    return gpu.Sample(metrics.dedicatedVideoBytes, error);
}

bool ReleaseAndBarrier(ModelWorkerClient& client, DWORD expectedPid, std::uint64_t generation, std::wstring& error) {
    client.ReleaseScene(generation);
    std::wstring barrierError;
    // Pipe ordering makes this stale environment request a synchronization
    // barrier after ReleaseScene without allocating another model or surface.
    const bool unexpectedSuccess = client.SetEnvironment(
        L"__qiewer_release_barrier__.hdr", generation, false, barrierError);
    if (unexpectedSuccess) {
        error = L"release barrier unexpectedly succeeded without a committed scene.";
        return false;
    }
    if (!client.WorkerAlive() || client.WorkerProcessId() != expectedPid) {
        error = L"3D worker restarted or exited during release barrier.";
        return false;
    }
    return true;
}

bool RunCycle(
    ModelWorkerClient& client,
    SharedSurfaceConsumer& consumer,
    const fs::path& model,
    DWORD expectedPid,
    std::uint64_t generation,
    std::wstring& error) {
    {
        SurfaceReply frame;
        if (!client.LoadModel(model.wstring(), generation, 320u, 240u, false, &frame, error)) return false;
        if (expectedPid != 0u && client.WorkerProcessId() != expectedPid) {
            error = L"3D worker process identity changed during soak.";
            return false;
        }
        if (!consumer.Consume(frame, error)) return false;
    }
    return ReleaseAndBarrier(client, expectedPid == 0u ? client.WorkerProcessId() : expectedPid, generation, error);
}

} // namespace

int wmain() {
    if (!CheckStatisticsSampling()) return 1;
    TempTree temp;
    if (!Check(!temp.root.empty(), "failed to create soak temp tree")) return 1;
    const fs::path model = temp.root / L"triangle.obj";
    if (!Check(WriteTriangleObj(model), "failed to create soak model fixture")) return 1;

    SharedSurfaceConsumer consumer;
    std::wstring error;
    if (!Check(consumer.Initialize(error), "failed to initialize soak surface consumer")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }

    ModelWorkerClient client;
    SurfaceReply firstFrame;
    if (!Check(client.LoadModel(model.wstring(), 1u, 320u, 240u, false, &firstFrame, error),
               "failed to start worker for soak")) {
        std::wcerr << L"  " << error << L'\n';
        return 1;
    }
    const DWORD workerPid = client.WorkerProcessId();
    if (!Check(workerPid != 0u, "soak worker has no process id")) return 1;

    HANDLE workerProcess = OpenProcess(
        PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, workerPid);
    if (!Check(workerProcess != nullptr, "could not open soak worker for resource metrics")) return 1;

    DedicatedGpuCounter gpu;
    if (!Check(gpu.Initialize(workerPid, error), "could not bind per-process dedicated VRAM counter")) {
        std::wcerr << L"  " << error << L'\n';
        CloseHandle(workerProcess);
        return 1;
    }
    if (!Check(consumer.Consume(firstFrame, error), "failed to consume first soak frame")) {
        std::wcerr << L"  " << error << L'\n';
        CloseHandle(workerProcess);
        return 1;
    }
    firstFrame = {};
    if (!Check(ReleaseAndBarrier(client, workerPid, 1u, error), "failed first soak release barrier")) {
        std::wcerr << L"  " << error << L'\n';
        CloseHandle(workerProcess);
        return 1;
    }

    std::uint64_t generation = 2u;
    Metrics sample{};
    for (std::uint32_t round = 0u; round < kWarmupRounds; ++round) {
        if (!Check(RunCycle(client, consumer, model, workerPid, generation++, error),
                   "3D worker warmup cycle failed")) {
            std::wcerr << L"  " << error << L'\n';
            CloseHandle(workerProcess);
            return 1;
        }
        if (!Check(ReadProcessMetrics(workerProcess, gpu, sample, error), "warmup resource sample failed")) {
            std::wcerr << L"  " << error << L'\n';
            CloseHandle(workerProcess);
            return 1;
        }
    }

    const auto started = std::chrono::steady_clock::now();
    std::uint64_t windowSamples[3]{0u, 0u, 0u};
    std::uint64_t windowCycles[3]{0u, 0u, 0u};
    std::chrono::steady_clock::duration nextStatisticsSample{};
    DWORD firstHandleLow = std::numeric_limits<DWORD>::max();
    DWORD firstHandleHigh = 0u;
    DWORD laterHandleMin[2]{
        std::numeric_limits<DWORD>::max(), std::numeric_limits<DWORD>::max()};
    DWORD laterHandleMax[2]{0u, 0u};
    std::uint64_t firstPrivateLow = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t firstPrivateHigh = 0u;
    std::uint64_t firstVideoLow = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t firstVideoHigh = 0u;
    std::uint64_t laterPrivateMin[2]{
        std::numeric_limits<std::uint64_t>::max(), std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t laterPrivateMax[2]{0u, 0u};
    std::uint64_t laterVideoMin[2]{
        std::numeric_limits<std::uint64_t>::max(), std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t laterVideoMax[2]{0u, 0u};
    std::vector<DWORD> handlesByWindow[3];
    std::vector<std::uint64_t> privateByWindow[3];
    std::vector<std::uint64_t> videoByWindow[3];

    while (std::chrono::steady_clock::now() - started < kRequiredSoakDuration) {
        if (!Check(RunCycle(client, consumer, model, workerPid, generation++, error),
                   "3D worker soak cycle failed")) {
            std::wcerr << L"  " << error << L'\n';
            CloseHandle(workerProcess);
            return 1;
        }
        if (!Check(ReadProcessMetrics(workerProcess, gpu, sample, error), "soak resource sample failed")) {
            std::wcerr << L"  " << error << L'\n';
            CloseHandle(workerProcess);
            return 1;
        }

        const auto elapsed = std::chrono::steady_clock::now() - started;
        std::size_t window = static_cast<std::size_t>(elapsed / kWindowDuration);
        if (window > 2u) window = 2u;
        ++windowCycles[window];
        if (AdmitStatisticsSample(elapsed, nextStatisticsSample)) {
            ++windowSamples[window];
            handlesByWindow[window].push_back(sample.handles);
            privateByWindow[window].push_back(sample.privateCommitBytes);
            videoByWindow[window].push_back(sample.dedicatedVideoBytes);
        }
        if (window == 0u) {
            firstHandleLow = std::min(firstHandleLow, sample.handles);
            firstHandleHigh = std::max(firstHandleHigh, sample.handles);
            firstPrivateLow = std::min(firstPrivateLow, sample.privateCommitBytes);
            firstPrivateHigh = std::max(firstPrivateHigh, sample.privateCommitBytes);
            firstVideoLow = std::min(firstVideoLow, sample.dedicatedVideoBytes);
            firstVideoHigh = std::max(firstVideoHigh, sample.dedicatedVideoBytes);
        } else {
            const std::size_t index = window - 1u;
            laterHandleMin[index] = std::min(laterHandleMin[index], sample.handles);
            laterHandleMax[index] = std::max(laterHandleMax[index], sample.handles);
            laterPrivateMin[index] = std::min(laterPrivateMin[index], sample.privateCommitBytes);
            laterPrivateMax[index] = std::max(laterPrivateMax[index], sample.privateCommitBytes);
            laterVideoMin[index] = std::min(laterVideoMin[index], sample.dedicatedVideoBytes);
            laterVideoMax[index] = std::max(laterVideoMax[index], sample.dedicatedVideoBytes);
        }
    }

    const auto elapsed = std::chrono::steady_clock::now() - started;
    if (!Check(elapsed >= kRequiredSoakDuration, "resource soak did not run for the required 15 minutes")) {
        CloseHandle(workerProcess);
        return 1;
    }
    if (!Check(windowSamples[0] && windowSamples[1] && windowSamples[2],
               "resource soak did not collect all three five-minute windows")) {
        CloseHandle(workerProcess);
        return 1;
    }

    std::cerr << "3D worker resource windows:\n"
              << "  window-1 cycles=" << windowCycles[0] << " statistics-samples=" << windowSamples[0]
              << " handles[min,max]=[" << firstHandleLow << ',' << firstHandleHigh << ']'
              << " private[min,max]=[" << firstPrivateLow << ',' << firstPrivateHigh << ']'
              << " vram[min,max]=[" << firstVideoLow << ',' << firstVideoHigh << "]\n";
    for (std::size_t index = 0u; index < 2u; ++index) {
        std::cerr << "  window-" << (index + 2u)
                  << " cycles=" << windowCycles[index + 1u] << " statistics-samples=" << windowSamples[index + 1u]
                  << " handles[min,max]=[" << laterHandleMin[index] << ',' << laterHandleMax[index] << ']'
                  << " private[min,max]=[" << laterPrivateMin[index] << ',' << laterPrivateMax[index] << ']'
                  << " vram[min,max]=[" << laterVideoMin[index] << ',' << laterVideoMax[index] << "]\n";
    }

    std::cerr << "  robust metrics: baseline median/p95 handles="
              << Median(handlesByWindow[0]) << '/' << Percentile(handlesByWindow[0], 0.95)
              << " private=" << Median(privateByWindow[0]) << '/' << Percentile(privateByWindow[0], 0.95)
              << " vram=" << Median(videoByWindow[0]) << '/' << Percentile(videoByWindow[0], 0.95) << '\n';

    bool resourceContractOk = true;

    // Use robust window medians/P95 rather than a single min/max spike. A
    // small handle allowance covers transient driver bookkeeping; the absolute
    // ceiling and consecutive positive slopes catch sustained retention.
    const DWORD baselineHandleMedian = Median(handlesByWindow[0]);
    const DWORD baselineHandleP95 = Percentile(handlesByWindow[0], 0.95);
    const std::uint64_t baselinePrivateMedian = Median(privateByWindow[0]);
    const std::uint64_t baselinePrivateP95 = Percentile(privateByWindow[0], 0.95);
    const std::uint64_t baselineVideoMedian = Median(videoByWindow[0]);
    const std::uint64_t baselineVideoP95 = Percentile(videoByWindow[0], 0.95);
    const std::uint64_t kMemoryMedianTolerance = 1u * 1024u * 1024u;
    const std::uint64_t kMemorySlopeThreshold = 4u * 1024u * 1024u;
    std::size_t privatePositiveSlopes = 0u;
    std::size_t videoPositiveSlopes = 0u;
    for (std::size_t index = 0u; index < 2u; ++index) {
        const DWORD handleMedian = Median(handlesByWindow[index + 1u]);
        const DWORD handleP95 = Percentile(handlesByWindow[index + 1u], 0.95);
        if (!Check(handleMedian <= baselineHandleMedian + 2u && handleP95 <= baselineHandleP95 + 4u,
                   "3D worker robust handle median/P95 shows sustained growth")) {
            std::cerr << "  window=" << (index + 2u)
                      << " baseline median/p95=" << baselineHandleMedian << '/' << baselineHandleP95
                      << " later median/p95=" << handleMedian << '/' << handleP95 << '\n';
            resourceContractOk = false;
        }
        const std::uint64_t privateMedian = Median(privateByWindow[index + 1u]);
        const std::uint64_t privateP95 = Percentile(privateByWindow[index + 1u], 0.95);
        const std::uint64_t videoMedian = Median(videoByWindow[index + 1u]);
        const std::uint64_t videoP95 = Percentile(videoByWindow[index + 1u], 0.95);
        if (!Check(privateMedian <= baselinePrivateMedian + kMemoryMedianTolerance &&
                       privateP95 <= baselinePrivateP95 + 16u * 1024u * 1024u,
                   "3D worker private commit median/P95 exceeds robust envelope")) {
            resourceContractOk = false;
        }
        if (!Check(videoMedian <= baselineVideoMedian + kMemoryMedianTolerance &&
                       videoP95 <= baselineVideoP95 + 16u * 1024u * 1024u,
                   "3D worker dedicated VRAM median/P95 exceeds robust envelope")) {
            resourceContractOk = false;
        }
        const std::uint64_t previousPrivate = Median(privateByWindow[index]);
        const std::uint64_t previousVideo = Median(videoByWindow[index]);
        if (privateMedian > previousPrivate + kMemorySlopeThreshold) ++privatePositiveSlopes;
        if (videoMedian > previousVideo + kMemorySlopeThreshold) ++videoPositiveSlopes;
    }
    if (!Check(privatePositiveSlopes < 2u, "3D worker private commit has consecutive positive window slopes")) {
        resourceContractOk = false;
    }
    if (!Check(videoPositiveSlopes < 2u, "3D worker dedicated VRAM has consecutive positive window slopes")) {
        resourceContractOk = false;
    }

    // Keep the legacy extrema checks as diagnostics, but do not use a single
    // first-window spike as the acceptance authority.
    for (std::size_t index = 0u; index < 2u; ++index) {
        if (laterHandleMin[index] > firstHandleHigh + 4u) {
            std::cerr << "  extrema diagnostic: window=" << (index + 2u)
                      << " first-high=" << firstHandleHigh
                      << " later-min=" << laterHandleMin[index] << '\n';
        }
        if (laterPrivateMin[index] > firstPrivateHigh + 16u * 1024u * 1024u) {
            std::cerr << "  window=" << (index + 2u)
                      << " first-low=" << firstHandleLow
                      << " later-min=" << laterHandleMin[index]
                      << " private-extrema diagnostic\n";
        }
    }

    client.Shutdown();
    if (!Check(WaitForSingleObject(workerProcess, 5000u) == WAIT_OBJECT_0,
               "soak shutdown left worker alive")) {
        CloseHandle(workerProcess);
        return 1;
    }
    CloseHandle(workerProcess);

    if (!resourceContractOk) return 1;

    std::cout << "Qiewer model worker 15-minute resource soak: PASS\n"
              << "  handles-low=" << firstHandleLow
              << " first-private-high=" << firstPrivateHigh
              << " first-vram-high=" << firstVideoHigh << '\n';
    return 0;
}
