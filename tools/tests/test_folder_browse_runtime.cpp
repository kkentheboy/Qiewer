#include "folder_browse_runtime.h"
#include "image_format_policy.h"
#include <exdisp.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <wrl/client.h>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <filesystem>
#include <fstream>
#include <memory>

namespace qiewer::integration {
bool ShouldIncludeInBrowse(const std::wstring& path) {
    return fasticc::HasExtension(path, {L".qiewer-special"});
}
bool MayIncludeInBrowseByExtension(std::wstring_view fileName) {
    return fasticc::HasExtension(fileName, {L".qiewer-special"});
}
bool ShouldRunSequenceDetection(const std::wstring&) { return false; }
}
namespace qiewer::preview {
// These tests exercise BMP indexing/identity, without preview/PBR execution.
void PrimePbrDirectoryIndex(const std::vector<std::wstring>&) {}
}

namespace { void Check(bool v, const char* m){ if(!v){ std::cerr << "FAIL: " << m << '\n'; std::exit(1);} } }

namespace {

std::shared_ptr<fasticc::DecodedImage> SimilarityFixtureImage() {
    auto image = std::make_shared<fasticc::DecodedImage>();
    image->width = 2u;
    image->height = 2u;
    image->srgbPixels.resize(16u, 128u);
    return image;
}

bool WaitForSimilarity(
    fasticc::FolderBrowseRuntime& runtime,
    const std::wstring& path,
    std::uint64_t fileSize,
    std::uint64_t modified) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
        if (runtime.FindSimilaritySignature(path, fileSize, modified)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

void TestFolderWorkerStopAndDestructionLifecycle() {
    const auto waitUntil = [](auto&& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!predicate()) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    };

    // Stopping an owner that never started a worker is idempotent.  This is
    // the no-task/repeated-shutdown case used by the direct-destructor path.
    {
        fasticc::FolderBrowseRuntime runtime;
        runtime.RequestInitialPathWorkerStop();
        runtime.RequestInitialPathWorkerStop();
        runtime.JoinInitialPathWorker();
        runtime.RequestScanWorkerStop();
        runtime.RequestScanWorkerStop();
        runtime.JoinScanWorker();
        runtime.RequestOrderWorkerStop();
        runtime.RequestOrderWorkerStop();
        runtime.JoinOrderWorker();
    }

    // A pending request is dropped before a worker is allowed to consume it.
    // The worker then observes the stop flag and exits through the existing
    // queue condition-variable path.
    {
        fasticc::FolderBrowseRuntime runtime;
        fasticc::FolderScanRequest scan;
        scan.generation = 1u;
        scan.path = L"pending-scan";
        runtime.QueueLatestScan(std::move(scan));
        runtime.RequestScanWorkerStop();
        std::atomic<bool> consumed{false};
        runtime.StartScanWorker([&runtime, &consumed]() {
            fasticc::FolderScanRequest request;
            consumed.store(runtime.WaitTakeLatestScan(request), std::memory_order_release);
        });
        runtime.JoinScanWorker();
        Check(!consumed.load(std::memory_order_acquire),
            "stopped scan worker must not consume a pending request");
        runtime.RequestScanWorkerStop();
        runtime.JoinScanWorker();
    }
    {
        fasticc::FolderBrowseRuntime runtime;
        fasticc::InitialPathResolveRequest request;
        request.generation = 1u;
        request.requestedPath = L"pending-initial-path";
        runtime.QueueInitialPathRequest(std::move(request));
        runtime.RequestInitialPathWorkerStop();
        std::atomic<bool> consumed{false};
        runtime.StartInitialPathWorker([&runtime, &consumed]() {
            fasticc::InitialPathResolveRequest request;
            consumed.store(runtime.WaitTakeInitialPathRequest(request), std::memory_order_release);
        });
        runtime.JoinInitialPathWorker();
        Check(!consumed.load(std::memory_order_acquire),
            "stopped initial-path worker must not consume a pending request");
        runtime.RequestInitialPathWorkerStop();
        runtime.JoinInitialPathWorker();
    }

    // The production workers may be active while destruction starts.  These
    // test workers intentionally wait only on their ticket cancellation, so a
    // direct FolderBrowseRuntime destructor proves the required
    // cancellation -> notification -> join ordering without detach/kill.
    {
        auto runtime = std::make_unique<fasticc::FolderBrowseRuntime>();
        fasticc::FolderBrowseRuntime* owner = runtime.get();
        const auto ticket = owner->BeginScanAuthority(L"active-scan");
        fasticc::FolderScanRequest request;
        request.generation = owner->NextScanGeneration();
        request.ticket = ticket;
        request.path = L"active-scan";
        std::atomic<bool> active{false};
        owner->StartScanWorker([owner, &active]() {
            fasticc::FolderScanRequest taken;
            if (!owner->WaitTakeLatestScan(taken)) return;
            active.store(true, std::memory_order_release);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!taken.ticket.cancellation.IsCancelled() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
        });
        owner->QueueLatestScan(std::move(request));
        Check(waitUntil([&]() { return active.load(std::memory_order_acquire); }),
            "active scan worker should take its request before direct destruction");
        const auto started = std::chrono::steady_clock::now();
        runtime.reset();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        Check(elapsed < 1000, "direct destruction must cancel and join an active scan worker promptly");
    }
    {
        auto runtime = std::make_unique<fasticc::FolderBrowseRuntime>();
        fasticc::FolderBrowseRuntime* owner = runtime.get();
        const auto ticket = owner->BeginInitialPathAuthority(L"active-initial-path");
        fasticc::InitialPathResolveRequest request;
        request.generation = owner->NextInitialPathGeneration();
        request.ticket = ticket;
        request.requestedPath = L"active-initial-path";
        std::atomic<bool> active{false};
        owner->StartInitialPathWorker([owner, &active]() {
            fasticc::InitialPathResolveRequest taken;
            if (!owner->WaitTakeInitialPathRequest(taken)) return;
            active.store(true, std::memory_order_release);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (!taken.ticket.cancellation.IsCancelled() && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
        });
        owner->QueueInitialPathRequest(std::move(request));
        Check(waitUntil([&]() { return active.load(std::memory_order_acquire); }),
            "active initial-path worker should take its request before direct destruction");
        const auto started = std::chrono::steady_clock::now();
        runtime.reset();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        Check(elapsed < 1000,
            "direct destruction must cancel and join an active initial-path worker promptly");
    }
}

void TestSimilarityGenerationAndStopLifecycle() {
    fasticc::FolderBrowseRuntime runtime;
    const auto image = SimilarityFixtureImage();
    const std::wstring firstPath = L"C:\\similarity\\first.png";
    const std::wstring secondPath = L"C:\\similarity\\second.png";
    const std::uint64_t generation1 = runtime.SimilarityGeneration();

    std::mutex gateMutex;
    std::condition_variable gateCondition;
    std::size_t generation1Entered = 0u;
    std::size_t generation2Entered = 0u;
    std::size_t releaseGeneration1 = 0u;
    std::size_t releaseGeneration2 = 0u;
    runtime.SetSimilarityBeforeComputeHookForTest([&](std::uint64_t generation) {
        std::unique_lock<std::mutex> lock(gateMutex);
        if (generation == generation1) {
            ++generation1Entered;
            gateCondition.notify_all();
            gateCondition.wait(lock, [&] { return releaseGeneration1 != 0u; });
            --releaseGeneration1;
        } else {
            ++generation2Entered;
            gateCondition.notify_all();
            gateCondition.wait(lock, [&] { return releaseGeneration2 != 0u; });
            --releaseGeneration2;
        }
    });
    runtime.EnsureSimilarityWorkersStarted([] {});
    runtime.QueueSimilarity(firstPath, image, 1u, 1u, generation1);
    runtime.QueueSimilarity(secondPath, image, 2u, 1u, generation1);
    {
        std::unique_lock<std::mutex> lock(gateMutex);
        Check(gateCondition.wait_for(lock, std::chrono::seconds(3), [&] {
            return generation1Entered == 2u;
        }), "both G1 workers should reach the deterministic similarity barrier");
    }

    const std::uint64_t generation2 = runtime.AdvanceSimilarityGeneration();
    runtime.QueueSimilarity(firstPath, image, 1u, 2u, generation2);
    {
        std::unique_lock<std::mutex> lock(gateMutex);
        releaseGeneration1 = 1u;
        gateCondition.notify_all();
        Check(gateCondition.wait_for(lock, std::chrono::seconds(3), [&] {
            return generation2Entered == 1u;
        }), "G2 should enter after one G1 worker completes");
    }

    // G1 completion must not erase G2's registration. Queueing the same G2 key
    // again therefore remains a no-op; the old key-only set accepted a second
    // item after G1 erased the registration.
    runtime.QueueSimilarity(firstPath, image, 1u, 2u, generation2);
    {
        std::lock_guard<std::mutex> lock(gateMutex);
        releaseGeneration1 = 1u;
        releaseGeneration2 = 2u;
        gateCondition.notify_all();
    }
    Check(WaitForSimilarity(runtime, firstPath, 1u, 2u),
        "G2 same-key work should complete after G1 completion");
    {
        std::unique_lock<std::mutex> lock(gateMutex);
        // Allow an old implementation's duplicate queued G2 item to reach the
        // second worker before asserting the generation-tagged registration.
        gateCondition.wait_for(lock, std::chrono::milliseconds(500), [&] {
            return generation2Entered >= 2u;
        });
        Check(generation2Entered == 1u,
            "G1 completion must not admit a duplicate G2 same-key registration");
    }
    runtime.SetSimilarityBeforeComputeHookForTest(std::function<void(std::uint64_t)>{});
    runtime.RequestSimilarityWorkersStop();
    runtime.JoinSimilarityWorkers();

    // Stopping with work still queued must clear both the queue and the
    // generation-tagged dedup registration so the same key can be restarted.
    fasticc::FolderBrowseRuntime restarted;
    const auto restartImage = SimilarityFixtureImage();
    const std::wstring restartPath = L"C:\\similarity\\restart.png";
    const auto restartGeneration = restarted.SimilarityGeneration();
    restarted.QueueSimilarity(restartPath, restartImage, 9u, 9u, restartGeneration);
    restarted.RequestSimilarityWorkersStop();
    restarted.EnsureSimilarityWorkersStarted([] {});
    restarted.QueueSimilarity(restartPath, restartImage, 9u, 9u, restartGeneration);
    Check(WaitForSimilarity(restarted, restartPath, 9u, 9u),
        "stop/restart must clear queued-key registration");
    restarted.RequestSimilarityWorkersStop();
    restarted.JoinSimilarityWorkers();
}

}  // namespace

int main(){
    TestFolderWorkerStopAndDestructionLifecycle();
    TestSimilarityGenerationAndStopLifecycle();
    // Deletion projects the scan's exact directory policy, even when the
    // other case-distinct JPG/RAW record appears first in scan order.
    {
        const std::vector<fasticc::PhotoAsset> assets{
            {L"C:\\fixture\\img.jpg", L"C:\\fixture\\img.raw"},
            {L"C:\\fixture\\IMG.jpg", L"C:\\fixture\\IMG.raw"}};
        const auto sensitive = [](const std::wstring& path) {
            return fasticc::MakeLogicalPathKey(path, L"C:\\", fasticc::PathCasePolicy::Sensitive);
        };
        const auto paths = fasticc::PhotoAssetPathsForDisplay(assets, L"C:\\fixture\\IMG.jpg", sensitive);
        Check(paths.size() == 2u && paths[1] == L"C:\\fixture\\IMG.raw", "sensitive deletion pairs the exact RAW");
        const auto insensitive = [](const std::wstring& path) {
            return fasticc::MakeLogicalPathKey(path, L"C:\\", fasticc::PathCasePolicy::Insensitive);
        };
        const auto folded = fasticc::PhotoAssetPathsForDisplay(assets, L"C:\\fixture\\IMG.jpg", insensitive);
        Check(folded.size() == 2u && folded[1] == L"C:\\fixture\\img.raw", "ordinary directory retains folded pairing");
        Check(fasticc::PhotoAssetPathsForDisplay(assets, L"", sensitive).empty(), "empty selection has no deletion paths");
    }
    const auto environment = [](const wchar_t* name) {
        wchar_t value[32768]{};
        const auto count = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
        return count > 0u && count < std::size(value) ? std::wstring(value) : std::wstring{};
    };
    if (const auto path = environment(L"QIEWER_TEST_ORDER_PATH"); !path.empty()) {
        fasticc::ExplorerOrderWindowRequest request;
        request.currentPath = path;
        request.directory = std::filesystem::path(path).parent_path().wstring();
        const auto source = environment(L"QIEWER_TEST_ORDER_HWND");
        request.sourceWindowHandle = source.empty() ? 0u : std::stoull(source);
        if (!environment(L"QIEWER_TEST_ORDER_DIRECTORY").empty()) {
            request.sourceWindowHandle = 0u;
            request.discoverDirectorySource = true;
            const auto discovered = fasticc::AcquireExplorerOrderWindow(request);
            if (!environment(L"QIEWER_TEST_ORDER_AMBIGUOUS").empty()) {
                Check(discovered.reason == fasticc::ExplorerOrderWindowReason::SourceWindowAmbiguous,
                    "internal Open cannot guess between two matching Explorer directories");
                std::cout << "DIRECTORY_SOURCE_AMBIGUOUS=PASS\n";
            } else {
                Check(discovered.usable() && discovered.items.size() <= 512u &&
                    discovered.items[discovered.currentWindowOffset].displayPath == request.currentPath,
                    "internal Open locates its current item even far from Explorer selection");
                std::cout << "DIRECTORY_SOURCE_CURRENT_LOCATED=PASS\n";
            }
            return 0;
        }
        const auto window = fasticc::AcquireExplorerOrderWindow(request);
        std::wcout << fasticc::ExplorerOrderWindowReasonName(window.reason) << L" reason=" <<
            fasticc::ExplorerOrderWindowReasonDetail(window.reason) << L" total=" << window.totalItemCount <<
            L" reads=" << window.items.size() << L" begin=" << window.windowStartIndex <<
            L" end=" << window.windowEndIndex << L" current=" << window.currentExplorerIndex << L'\n';
        if (!environment(L"QIEWER_TEST_ORDER_CLOSED").empty()) {
            Check(!window.usable(), "closed source must fall back without borrowed order");
            std::wcout << L"ORDER_FALLBACK_LOCAL reason=" << fasticc::ExplorerOrderWindowReasonDetail(window.reason) << L'\n';
            return 0;
        }
        Check(window.usable(), "actual verified Explorer window must be usable");
        const HRESULT orderCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Check(SUCCEEDED(orderCom), "view-order comparison apartment initializes");
        {
            using Microsoft::WRL::ComPtr;
            ComPtr<IShellWindows> windows;
            Check(SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                IID_PPV_ARGS(&windows))), "view-order comparison finds Shell windows");
            long count = 0; windows->get_Count(&count);
            ComPtr<IFolderView> view;
            for (long i = 0; i < count && !view; ++i) {
                VARIANT index{}; index.vt = VT_I4; index.lVal = i;
                ComPtr<IDispatch> dispatch; ComPtr<IWebBrowserApp> browser;
                if (FAILED(windows->Item(index, &dispatch)) || FAILED(dispatch.As(&browser))) continue;
                SHANDLE_PTR hwnd = 0;
                if (FAILED(browser->get_HWND(&hwnd)) || static_cast<std::uintptr_t>(hwnd) != request.sourceWindowHandle) continue;
                ComPtr<IServiceProvider> provider; ComPtr<IShellBrowser> shellBrowser; ComPtr<IShellView> shellView;
                if (SUCCEEDED(dispatch.As(&provider)) &&
                    SUCCEEDED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) &&
                    SUCCEEDED(shellBrowser->QueryActiveShellView(&shellView))) shellView.As(&view);
            }
            ComPtr<IShellItemArray> ordered;
            Check(view && SUCCEEDED(view->Items(SVGIO_ALLVIEW | SVGIO_FLAG_VIEWORDER,
                IID_PPV_ARGS(&ordered))), "explicit visible item order is available");
            for (const auto& item : window.items) {
                ComPtr<IShellItem> expected;
                PWSTR visiblePath = nullptr;
                Check(SUCCEEDED(ordered->GetItemAt(static_cast<DWORD>(item.explorerIndex), &expected)) &&
                    SUCCEEDED(expected->GetDisplayName(SIGDN_FILESYSPATH, &visiblePath)), "view-order path is available");
                const bool same = visiblePath && item.displayPath == visiblePath;
                if (!same) std::wcerr << L"actual=" << item.displayPath << L" visible=" << (visiblePath ? visiblePath : L"null") << L'\n';
                CoTaskMemFree(visiblePath);
                Check(same, "bounded order must match Explorer visible order, including sort direction");
            }
            std::cout << "VISIBLE_ORDER_MATCH=PASS\n";
        }
        CoUninitialize();
        Check(window.items.size() <= 512u, "live order acquisition is bounded");
        Check(window.items[window.currentWindowOffset].displayPath == request.currentPath, "current path is reverse-validated");
        Check(window.items[window.currentWindowOffset].regularFile &&
            !window.items[window.currentWindowOffset].logicalPathKey.empty(), "window retains typed key and file kind");
        auto invalidSource = request;
        invalidSource.directory = std::filesystem::path(request.directory).parent_path().wstring();
        Check(fasticc::AcquireExplorerOrderWindow(invalidSource).reason ==
            fasticc::ExplorerOrderWindowReason::SourceDirectoryMismatch, "different directory cannot borrow source view");
        invalidSource = request;
        invalidSource.currentPath += L".other";
        Check(fasticc::AcquireExplorerOrderWindow(invalidSource).reason ==
            fasticc::ExplorerOrderWindowReason::CurrentItemMismatch, "different focused item cannot borrow source view");
        invalidSource = request; invalidSource.sourceWindowHandle = 1;
        Check(!fasticc::AcquireExplorerOrderWindow(invalidSource).usable(), "missing source window falls back");
        auto probe = request;
        probe.extend = true; probe.validateOnly = true;
        probe.previousWindowStartIndex = window.windowStartIndex;
        probe.previousWindowEndIndex = window.windowEndIndex;
        probe.previousCenterIndex = window.currentExplorerIndex;
        probe.previousCenterPath = request.currentPath;
        probe.previousSortSignature = window.sortSignature;
        probe.previousTotalItemCount = window.totalItemCount;
        probe.sourceAnchorPath = window.sourceAnchorPath;
        probe.sourceAnchorIndex = window.sourceAnchorIndex;
        const auto metadata = fasticc::AcquireExplorerOrderWindow(probe);
        Check(metadata.reason == fasticc::ExplorerOrderWindowReason::OrderWindowHit && metadata.items.empty(),
            "unchanged source validates without reading another path window");
        std::cout << "METADATA_ONLY_VALIDATION=PASS\n";
        if (window.windowEndIndex < window.totalItemCount) {
            request.extend = true; request.extendForward = true;
            request.previousWindowStartIndex = window.windowStartIndex;
            request.previousWindowEndIndex = window.windowEndIndex;
            request.previousCenterIndex = window.items.back().explorerIndex;
            request.previousCenterPath = window.items.back().displayPath;
            request.previousSortSignature = window.sortSignature;
            request.previousTotalItemCount = window.totalItemCount;
            request.sourceAnchorPath = request.currentPath;
            request.sourceAnchorIndex = window.currentExplorerIndex;
            const auto extension = fasticc::AcquireExplorerOrderWindow(request);
            Check(extension.usable(), "cross-window extension must be usable while Explorer focus stays at startup file");
            Check(extension.items.size() <= 256u && extension.windowStartIndex == window.windowEndIndex,
                "extension reads only the next bounded batch");
            std::cout << "ORDER_WINDOW_EXTEND reads=" << extension.items.size() << '\n';
            if (!environment(L"QIEWER_TEST_ORDER_MUTATE_SORT").empty()) {
                const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                Check(SUCCEEDED(com), "live sort probe apartment initializes");
                {
                    using Microsoft::WRL::ComPtr;
                    ComPtr<IShellWindows> windows;
                    Check(SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                        IID_PPV_ARGS(&windows))), "test host finds Shell windows");
                    long count = 0; windows->get_Count(&count);
                    ComPtr<IFolderView2> view;
                    for (long i = 0; i < count && !view; ++i) {
                        VARIANT index{}; index.vt = VT_I4; index.lVal = i;
                        ComPtr<IDispatch> dispatch; ComPtr<IWebBrowserApp> browser;
                        if (FAILED(windows->Item(index, &dispatch)) || FAILED(dispatch.As(&browser))) continue;
                        SHANDLE_PTR hwnd = 0;
                        if (FAILED(browser->get_HWND(&hwnd)) || static_cast<std::uintptr_t>(hwnd) != request.sourceWindowHandle) continue;
                        ComPtr<IServiceProvider> provider; ComPtr<IShellBrowser> shellBrowser; ComPtr<IShellView> shellView;
                        if (SUCCEEDED(dispatch.As(&provider)) &&
                            SUCCEEDED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) &&
                            SUCCEEDED(shellBrowser->QueryActiveShellView(&shellView))) shellView.As(&view);
                    }
                    Check(view != nullptr, "test host binds only its exact source view");
                    int countSort = 0;
                    Check(SUCCEEDED(view->GetSortColumnCount(&countSort)) && countSort > 0 && countSort <= 32,
                        "test fixture has a restorable sort");
                    std::vector<SORTCOLUMN> original(static_cast<std::size_t>(countSort));
                    Check(SUCCEEDED(view->GetSortColumns(original.data(), countSort)), "capture original test sort");
                    auto changed = original;
                    changed[0].direction = changed[0].direction == SORT_ASCENDING ? SORT_DESCENDING : SORT_ASCENDING;
                    const HRESULT set = view->SetSortColumns(changed.data(), countSort);
                    auto validation = request; validation.validateOnly = true;
                    const auto afterSort = fasticc::AcquireExplorerOrderWindow(validation);
                    auto refresh = request;
                    refresh.extend = false; refresh.refreshCurrent = true;
                    refresh.currentPath = request.previousCenterPath;
                    const auto refreshed = fasticc::AcquireExplorerOrderWindow(refresh);
                    const HRESULT restore = view->SetSortColumns(original.data(), countSort);
                    Check(SUCCEEDED(restore), "restore owned Explorer test sort before checking outcome");
                    Check(SUCCEEDED(set) && afterSort.reason == fasticc::ExplorerOrderWindowReason::SortChanged,
                        "actual Explorer sorting change stops extension");
                    Check(refreshed.usable() && refreshed.items[refreshed.currentWindowOffset].displayPath == refresh.currentPath,
                        "sort reversal reacquires around viewer current without changing Explorer selection");
                    std::cout << "LIVE_SORT_CHANGED_REJECT=PASS REACQUIRE_CURRENT=PASS\n";
                }
                CoUninitialize();
            }
            request.previousSortSignature += L"changed";
            Check(fasticc::AcquireExplorerOrderWindow(request).reason == fasticc::ExplorerOrderWindowReason::SortChanged,
                "changed sort signature rejects old extension");
        }
        return 0;
    }
    for (const std::size_t count : {1u, 17u, 512u, 513u, 5000u, 50000u}) {
        for (std::size_t index = 0; index < count; index += std::max<std::size_t>(1u, count / 97u)) {
            const auto window = fasticc::ComputeExplorerOrderWindowRange(count, index);
            Check(window.beginIndex <= index && window.endIndex > index && window.endIndex <= count,
                "window always contains current index without crossing folder bounds");
            Check(window.endIndex - window.beginIndex == std::min<std::size_t>(512u, count),
                "head/tail spare quota fills opposite side without full enumeration");
        }
    }
    Check(fasticc::ComputeExplorerOrderWindowRange(0, 0).endIndex == 0, "empty view rejects current index");
    Check(fasticc::ComputeExplorerOrderWindowRange(5000, 5000).endIndex == 0, "out-of-range anchor rejects");
    fasticc::ExplorerOrderWindowRequest absent;
    Check(fasticc::AcquireExplorerOrderWindow(absent).reason == fasticc::ExplorerOrderWindowReason::NoSourceWindow,
        "no Explorer provenance falls back locally");
    fasticc::FolderBrowseRuntime runtime;
    const auto scan = runtime.BeginScanAuthority(L"folder-A");
    Check(runtime.CanCommitScan(scan), "scan ticket should start current");
    const auto generation = runtime.NextScanGeneration();
    Check(generation == 1u && runtime.CurrentScanGeneration() == 1u, "scan generation is runtime-owned");
    fasticc::ExplorerOrderWork orderA; orderA.generation = generation; orderA.ticket = scan;
    orderA.request.currentPath = L"a.jpg";
    runtime.QueueOrderWork(orderA);
    orderA.request.currentPath = L"b.jpg"; runtime.QueueOrderWork(orderA);
    fasticc::ExplorerOrderWork takenOrder;
    Check(runtime.WaitTakeOrderWork(takenOrder) && takenOrder.request.currentPath == L"b.jpg",
        "order executor is latest-only while preserving original folder generation/ticket");
    Check(takenOrder.generation == generation && runtime.CanCommitScan(takenOrder.ticket), "order has no second generation authority");
    runtime.SetPendingFolderPath(L"folder-A");
    runtime.SetFolderScanPending(true);
    Check(runtime.PendingFolderPath() == L"folder-A" && runtime.FolderScanPending(), "folder pending state is runtime-owned");

    // An explicit external collection uses the existing folder scan ticket as
    // its cancellation authority.  It does not mint a second generation or
    // retain stale deferred/order/companion projections from the old source.
    const auto oldScanTicket = runtime.BeginScanAuthority(L"folder-A-before-drop");
    Check(runtime.CanCommitScan(oldScanTicket), "old scan ticket starts current before explicit source install");
    runtime.SetDeferredFolderScan(L"folder-A", generation);
    Check(runtime.MarkDeferredFolderScanMessageQueued(), "old deferred scan should be queued before explicit install");
    runtime.SetOrderSource(77u);
    runtime.SetDirectoryOrderSource(true);
    fasticc::ExplorerOrderWork previousSourceOrder;
    previousSourceOrder.generation = generation;
    previousSourceOrder.ticket = oldScanTicket;
    previousSourceOrder.request.currentPath = L"old-order.jpg";
    runtime.SetOrderContext(previousSourceOrder);
    runtime.QueueOrderWork(previousSourceOrder);
    const auto staleKey = runtime.KeyForPath(L"C:\\old-drop\\old.jpg");
    std::unordered_map<fasticc::LogicalPathKey, std::size_t> staleNavigation{
        {staleKey, 3u}};
    runtime.ReplaceNavigationIndex(std::move(staleNavigation));
    runtime.RequestRawJpegGroupProjectionRefresh();
    const auto staleRawKey = runtime.KeyForPath(L"C:\\old-drop\\old.raw");
    const auto staleRawStem = runtime.KeyForPath(L"C:\\old-drop\\old");
    runtime.ReplaceCompanionIndex(
        std::unordered_set<fasticc::LogicalPathKey>{staleRawKey},
        std::unordered_map<fasticc::LogicalPathKey, std::wstring>{{staleRawStem, L"old.jpg"}});
    const std::vector<std::wstring> explicitPaths{
        L"C:\\drop\\third.jpg", L"C:\\drop\\first.png", L"C:\\drop\\second.webp"};
    Check(runtime.InstallExplicitInputSource(explicitPaths),
        "non-empty explicit input source should install");
    Check(!runtime.CanCommitScan(oldScanTicket),
        "explicit source install must cancel the previous scan ticket");
    Check(runtime.HasExplicitInputSource() && runtime.ExplicitInputSource() == explicitPaths,
        "explicit source preserves the accepted order");
    Check(runtime.PendingFolderPath().empty() && !runtime.FolderScanPending() &&
        !runtime.TakeDeferredFolderScan() && runtime.OrderContext().request.currentPath.empty() &&
        runtime.OrderSource() == 0u && !runtime.TakeDirectoryOrderSource() &&
        !runtime.FindNavigationIndex(staleKey) &&
        !runtime.RawJpegGroupProjectionRefreshPending() &&
        !runtime.IsRawRasterCompanion(staleRawKey),
        "explicit source install clears stale scan/order/deferred/companion projections");
    Check(!runtime.InstallExplicitInputSource(std::vector<std::wstring>{}),
        "empty explicit source install must be rejected");
    Check(runtime.ExplicitInputSource() == explicitPaths,
        "empty explicit source install must preserve the committed source");
    Check(runtime.ReplaceExplicitInputSourcePath(1u, L"C:\\drop\\first-replaced.png") &&
        runtime.ExplicitInputSource()[1] == L"C:\\drop\\first-replaced.png",
        "explicit source path replacement preserves collection position");
    Check(!runtime.ReplaceExplicitInputSourcePath(1u, L""),
        "empty explicit source replacement must be rejected");
    Check(runtime.RemoveExplicitInputSourcePath(0u) && runtime.ExplicitInputSource().size() == 2u &&
        runtime.ExplicitInputSource()[0] == L"C:\\drop\\first-replaced.png",
        "explicit source path removal shifts the existing projection");
    runtime.ClearExplicitInputSource();
    Check(!runtime.HasExplicitInputSource() && runtime.ExplicitInputSource().empty(),
        "explicit source clear removes only the committed collection projection");
    Check(!runtime.RemoveExplicitInputSourcePath(0u),
        "removing from an empty explicit source must be rejected");

    fasticc::InitialPathResolveRequest inputRequest;
    inputRequest.requestedPath = explicitPaths.front();
    inputRequest.orderedInputPaths = explicitPaths;
    inputRequest.inputCount = 5u;
    inputRequest.rawJpegGroupBrowse = true;
    inputRequest.rawJpegPreferRaw = true;
    Check(inputRequest.orderedInputPaths == explicitPaths && inputRequest.inputCount == 5u,
        "initial path request carries ordered input paths and raw input count");
    Check(inputRequest.rawJpegGroupBrowse && inputRequest.rawJpegPreferRaw,
        "initial path request carries RAW/JPEG selection policy");

    // The RAW/JPEG browse projection is derived from one committed physical
    // order.  Keep this pure fixture independent from filesystem enumeration
    // so non-adjacent members, case policy, and ambiguous cardinality remain
    // explicit regression coverage.
    fasticc::FolderBrowseRuntime groupRuntime;
    const std::vector<std::wstring> groupPaths{
        L"C:\\qiewer-group\\scene.JPG",             // 0: pair with 4
        L"C:\\qiewer-group\\orphan.txt",            // 1: singleton
        L"C:\\qiewer-group\\multi.arw",             // 2: multi-RAW bucket
        L"C:\\other-qiewer-group\\scene.ARW",       // 3: cross-directory
        L"C:\\qiewer-group\\scene.ARW",             // 4: non-adjacent pair member
        L"C:\\qiewer-group\\multi.cr2",             // 5: multi-RAW bucket
        L"C:\\qiewer-group\\multi.jpg",             // 6: multi-JPEG bucket
        L"C:\\qiewer-group\\multi.jpeg",            // 7: multi-JPEG bucket
        L"C:\\qiewer-group\\tail.JPEG",             // 8: pair with 10
        L"C:\\other-qiewer-group\\tail.arw",        // 9: cross-directory
        L"C:\\qiewer-group\\tail.arw",              // 10: non-adjacent pair member
        L"C:\\qiewer-group\\raw-only.arw",          // 11: singleton
    };
    groupRuntime.RebuildRawJpegGroupProjection(
        groupPaths, fasticc::PathCasePolicy::Insensitive, true, false, false);
    Check(groupRuntime.RawJpegGroupProjectionUsable(), "complete RAW/JPEG projection is usable");
    Check(groupRuntime.FirstGroupRepresentative() == std::optional<std::size_t>(0u) &&
        groupRuntime.LastGroupRepresentative() == std::optional<std::size_t>(11u),
        "group representatives follow first physical positions");
    Check(groupRuntime.SameGroupIndices(0u) == std::vector<std::size_t>({0u, 4u}) &&
        groupRuntime.SameGroupIndices(4u) == std::vector<std::size_t>({0u, 4u}),
        "non-adjacent RAW/JPEG members map to one physical group");
    Check(groupRuntime.OtherMember(0u) == std::optional<std::size_t>(4u) &&
        groupRuntime.OtherMember(4u) == std::optional<std::size_t>(0u),
        "other member returns the opposite physical file index");
    Check(groupRuntime.SameGroupIndices(2u).size() == 1u &&
        groupRuntime.SameGroupIndices(5u).size() == 1u &&
        groupRuntime.SameGroupIndices(6u).size() == 1u &&
        groupRuntime.SameGroupIndices(7u).size() == 1u,
        "multiple RAW or JPEG variants remain independent singletons");
    Check(groupRuntime.SameGroupIndices(3u).size() == 1u &&
        groupRuntime.SameGroupIndices(9u).size() == 1u,
        "same-stem members in different directories never pair");
    Check(!groupRuntime.OtherMember(1u) && !groupRuntime.OtherMember(2u),
        "singleton group has no other member");
    Check(groupRuntime.ResolveGroupStep(0u, 1) == std::optional<std::size_t>(1u) &&
        groupRuntime.ResolveGroupStep(1u, -1) == std::optional<std::size_t>(0u) &&
        groupRuntime.ResolveGroupStep(0u, -1) == std::optional<std::size_t>(11u) &&
        groupRuntime.ResolveGroupStep(11u, 1) == std::optional<std::size_t>(0u) &&
        groupRuntime.ResolveGroupStep(4u, 0) == std::optional<std::size_t>(0u),
        "group step keeps physical group order while preferring the JPG member");
    Check(groupRuntime.PreferredRawJpegMember(0u) == std::optional<std::size_t>(0u) &&
        groupRuntime.PreferredRawJpegMember(4u) == std::optional<std::size_t>(0u) &&
        !groupRuntime.RawJpegPreferRaw() &&
        !groupRuntime.PreferredRawJpegMember(1u),
        "default RAW/JPEG preference selects JPG and leaves singletons unchanged");
    const std::vector<std::size_t> explorerFullOrder{4u, 1u, 0u, 2u, 5u, 6u, 7u, 8u, 3u, 10u, 9u, 11u};
    Check(groupRuntime.ResolveGroupStepInOrder(4u, 1, explorerFullOrder) ==
            std::optional<std::size_t>(1u) &&
        groupRuntime.ResolveGroupStepInOrder(0u, 1, explorerFullOrder) ==
            std::optional<std::size_t>(1u) &&
        groupRuntime.ResolveGroupStepInOrder(0u, 0, explorerFullOrder) ==
            std::optional<std::size_t>(0u),
        "complete Explorer window groups both non-adjacent members and prefers JPG");
    Check(!groupRuntime.ResolveGroupStepInOrder(4u, -1, explorerFullOrder) &&
        !groupRuntime.ResolveGroupStepInOrder(11u, 1, explorerFullOrder) &&
        groupRuntime.ResolveGroupStepInOrder(11u, 1, explorerFullOrder, true) ==
            std::optional<std::size_t>(0u) &&
        !groupRuntime.ResolveGroupStepInOrder(99u, 1, explorerFullOrder),
        "Explorer window edges and an absent current item do not guess without wrap");
    const std::vector<std::size_t> explorerPartialOrder{4u, 1u, 2u, 5u, 6u, 7u, 8u, 3u, 9u, 11u};
    Check(groupRuntime.ResolveGroupStepInOrder(4u, 1, explorerPartialOrder) ==
            std::optional<std::size_t>(1u) &&
        groupRuntime.ResolveGroupStepInOrder(4u, 0, explorerPartialOrder) ==
            std::optional<std::size_t>(4u) &&
        groupRuntime.ResolveGroupStepInOrder(8u, 1, explorerPartialOrder) ==
            std::optional<std::size_t>(3u) &&
        !groupRuntime.ResolveGroupStepInOrder(0u, 1, explorerPartialOrder) &&
        !groupRuntime.ResolveGroupStepInOrder(10u, 1, explorerPartialOrder),
        "partial Explorer window keeps a single known member as a singleton");
    auto explorerReversedOrder = explorerFullOrder;
    std::reverse(explorerReversedOrder.begin(), explorerReversedOrder.end());
    Check(groupRuntime.ResolveGroupStepInOrder(8u, 0, explorerReversedOrder) ==
            std::optional<std::size_t>(8u) &&
        groupRuntime.ResolveGroupStepInOrder(8u, 1, explorerReversedOrder) ==
            std::optional<std::size_t>(3u) &&
        groupRuntime.ResolveGroupStepInOrder(4u, 0, explorerReversedOrder) ==
            std::optional<std::size_t>(0u),
        "reversed Explorer order preserves group order while selecting the preferred JPG");
    groupRuntime.SetRawJpegPreferRaw(true);
    Check(groupRuntime.PreferredRawJpegMember(0u) == std::optional<std::size_t>(4u) &&
        groupRuntime.PreferredRawJpegMember(4u) == std::optional<std::size_t>(4u) &&
        groupRuntime.RawJpegPreferRaw() &&
        groupRuntime.ResolveGroupStep(4u, 0) == std::optional<std::size_t>(4u) &&
        groupRuntime.ResolveGroupStepInOrder(0u, 0, explorerFullOrder) ==
            std::optional<std::size_t>(4u) &&
        groupRuntime.ResolveGroupStepInOrder(8u, 0, explorerReversedOrder) ==
            std::optional<std::size_t>(10u),
        "RAW preference selects RAW for complete pairs in every order");
    groupRuntime.ClearRawJpegGroupProjection();
    Check(!groupRuntime.RawJpegGroupProjectionUsable() &&
        !groupRuntime.PreferredRawJpegMember(0u),
        "clearing a group projection removes member mappings");
    groupRuntime.RebuildRawJpegGroupProjection(
        groupPaths, fasticc::PathCasePolicy::Insensitive, true, false, false);
    Check(groupRuntime.PreferredRawJpegMember(0u) == std::optional<std::size_t>(4u),
        "clearing and rebuilding preserves the live RAW preference");
    groupRuntime.SetRawJpegPreferRaw(false);
    std::cout << "RAW_JPEG_GROUP_EXPLORER_WINDOW=PASS\n";
    const std::vector<std::wstring> casePaths{
        L"C:\\qiewer-case\\Frame.JPG",
        L"C:\\qiewer-case\\frame.ARW",
    };
    groupRuntime.RebuildRawJpegGroupProjection(
        casePaths, fasticc::PathCasePolicy::Sensitive, true, false, false);
    Check(groupRuntime.SameGroupIndices(0u).size() == 1u &&
        groupRuntime.SameGroupIndices(1u).size() == 1u,
        "sensitive case policy keeps case-only stems separate");
    groupRuntime.RebuildRawJpegGroupProjection(
        casePaths, fasticc::PathCasePolicy::Insensitive, true, false, false);
    Check(groupRuntime.SameGroupIndices(0u) == std::vector<std::size_t>({0u, 1u}),
        "insensitive case policy pairs case-only stems");
    groupRuntime.RebuildRawJpegGroupProjection(
        casePaths, fasticc::PathCasePolicy::Unknown, true, false, false);
    Check(groupRuntime.SameGroupIndices(0u).size() == 1u &&
        groupRuntime.SameGroupIndices(1u).size() == 1u,
        "unknown case policy never guesses a RAW/JPEG pair");
    groupRuntime.RebuildRawJpegGroupProjection(
        groupPaths, fasticc::PathCasePolicy::Insensitive, false, false, false);
    Check(!groupRuntime.RawJpegGroupProjectionUsable() &&
        !groupRuntime.FirstGroupRepresentative() && groupRuntime.SameGroupIndices(0u).empty(),
        "incomplete scan cannot claim a unique group mapping");
    groupRuntime.RebuildRawJpegGroupProjection(
        groupPaths, fasticc::PathCasePolicy::Insensitive, true, true, false);
    Check(!groupRuntime.RawJpegGroupProjectionUsable() && !groupRuntime.OtherMember(0u),
        "provisional scan cannot claim a unique group mapping");
    groupRuntime.RebuildRawJpegGroupProjection(
        groupPaths, fasticc::PathCasePolicy::Insensitive, true, false, true);
    Check(!groupRuntime.RawJpegGroupProjectionUsable() && !groupRuntime.LastGroupRepresentative(),
        "truncated scan cannot claim a unique group mapping");
    std::cout << "RAW_JPEG_GROUP_PROJECTION=PASS\n";

    fasticc::FolderScanRequest request{};
    request.generation = generation;
    request.path = L"folder-A";
    runtime.QueueLatestScan(request);
    fasticc::FolderScanRequest taken{};
    Check(runtime.WaitTakeLatestScan(taken), "queued scan should be retrievable");
    Check(taken.generation == generation && taken.path == L"folder-A", "scan queue preserves request");

    runtime.SetDeferredFolderScan(L"folder-A", generation);
    Check(runtime.MarkDeferredFolderScanMessageQueued(), "deferred message should mark once");
    Check(!runtime.MarkDeferredFolderScanMessageQueued(), "deferred message should not double-mark");
    const auto deferred = runtime.TakeDeferredFolderScan();
    Check(deferred && deferred->first == L"folder-A" && deferred->second == generation, "deferred scan should transfer atomically");

    const auto rawKey = runtime.KeyForPath(L"a.raw");
    const auto stemKey = runtime.KeyForPath(L"a");
    Check(rawKey.CasePolicy() == fasticc::PathCasePolicy::Unknown &&
        stemKey.CasePolicy() == fasticc::PathCasePolicy::Unknown,
        "unknown case policy stays explicit in the owner-only companion fixture");
    std::unordered_set<fasticc::LogicalPathKey> raw{rawKey};
    std::unordered_map<fasticc::LogicalPathKey,std::wstring> companions{{stemKey,L"a.jpg"}};
    runtime.ReplaceCompanionIndex(std::move(raw), std::move(companions));
    Check(runtime.IsRawRasterCompanion(rawKey), "raw companion index is runtime-owned");
    const auto companion = runtime.FindRasterCompanionByStem(stemKey);
    Check(companion && *companion == L"a.jpg", "companion lookup should be read-only");

    const auto key = fasticc::MakeLogicalPathKey(L"C:\\folder\\a.jpg", L"C:\\", fasticc::PathCasePolicy::Insensitive);
    fasticc::FolderFileFingerprint record;
    record.path = key.DisplayPath(); record.logicalPathKey = key;
    record.fileSize = 123u; record.modified = 456u;
    runtime.UpsertFolderFingerprint(key, record);
    const auto sharpS = fasticc::MakeLogicalPathKey(L"C:\\folder\\ß.jpg", L"C:\\", fasticc::PathCasePolicy::Insensitive);
    auto sharpSRecord = record; sharpSRecord.path = sharpS.DisplayPath(); sharpSRecord.logicalPathKey = sharpS;
    runtime.UpsertFolderFingerprint(sharpS, sharpSRecord);
    const auto alias = runtime.KeyForPath(L"c:/FOLDER/./A.jpg");
    Check(alias == key, "background folder policy makes case/dot aliases direct keys");
    fasticc::ThumbnailFileMetadata thumbnailMetadata{};
    thumbnailMetadata.fileSize = 123u;
    thumbnailMetadata.width = 4080u; thumbnailMetadata.height = 3060u;
    thumbnailMetadata.dimensionsKnown = true;
    runtime.UpsertThumbnailMetadata(key, thumbnailMetadata);
    Check(runtime.FindThumbnailMetadata(L"c:/FOLDER/./A.jpg")->width == 4080u,
        "scan-key metadata is shared with normalized display-path lookups");
    thumbnailMetadata.height = 2040u;
    runtime.UpsertThumbnailMetadata(key.DisplayPath(), thumbnailMetadata);
    Check(runtime.FindThumbnailMetadata(alias)->height == 2040u,
        "display-path metadata updates remain visible through the captured scan key");
    const auto fingerprint = runtime.FindFolderFingerprint(alias);
    Check(fingerprint && fingerprint->fileSize == 123u && fingerprint->modified == 456u, "fingerprint index is runtime-owned");
    Check(!fingerprint->identity.valid, "enumeration metadata does not invent identity");
    record.identity.valid = true; record.identity.hasStableFileId = true;
    record.identity.fileIndex = 42u;
    runtime.UpsertFolderFingerprint(key, record);
    Check(runtime.FindFolderFingerprint(alias)->identity.fileIndex == 42u, "identity snapshot is preserved");
    runtime.InvalidateFolderIdentity(alias);
    Check(!runtime.FindFolderFingerprint(key)->identity.valid, "watcher invalidation removes identity eligibility");
    const auto sensitiveA = fasticc::MakeLogicalPathKey(L"C:\\sensitive\\A.jpg", L"C:\\", fasticc::PathCasePolicy::Sensitive);
    const auto sensitivea = fasticc::MakeLogicalPathKey(L"C:\\sensitive\\a.jpg", L"C:\\", fasticc::PathCasePolicy::Sensitive);
    record.logicalPathKey = sensitiveA; runtime.UpsertFolderFingerprint(sensitiveA, record);
    record.fileSize = 999u; record.logicalPathKey = sensitivea; runtime.UpsertFolderFingerprint(sensitivea, record);
    Check(runtime.KeyForPath(sensitiveA.DisplayPath()) != runtime.KeyForPath(sensitivea.DisplayPath()), "sensitive file keys stay separate");
    runtime.UpsertThumbnailMetadata(sensitiveA, thumbnailMetadata);
    Check(!runtime.FindThumbnailMetadata(sensitivea), "scan-key metadata keeps case-sensitive names separate");
    Check(runtime.FindFolderFingerprint(sensitiveA)->fileSize == 123u && runtime.FindFolderFingerprint(sensitivea)->fileSize == 999u, "two sensitive records never overwrite");

    // Exercise the production directory scan as well as the owner index.
    const auto fixture = std::filesystem::path(fasticc::FullPath(L".")) / L"test_artifacts" / L"b1-folder-scan";
    std::error_code fixtureEc;
    std::filesystem::remove_all(fixture, fixtureEc);
    std::filesystem::create_directories(fixture);
    const HANDLE directoryHandle = CreateFileW(fixture.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    FILE_CASE_SENSITIVE_INFO flags{FILE_CS_FLAG_CASE_SENSITIVE_DIR};
    const bool caseSensitive = directoryHandle != INVALID_HANDLE_VALUE &&
        SetFileInformationByHandle(directoryHandle, FileCaseSensitiveInfo, &flags, sizeof(flags));
    const DWORD policyError = caseSensitive ? ERROR_SUCCESS : GetLastError();
    if (directoryHandle != INVALID_HANDLE_VALUE) CloseHandle(directoryHandle);
    const auto writeBmp = [&](const wchar_t* filename, unsigned char pixel) {
        const unsigned char header[] = { 'B','M',58,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,1,0,0,0,1,0,0,0,1,0,24,0,0,0,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };
        std::ofstream output(fixture / filename, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(header), sizeof(header));
        const unsigned char row[] = {pixel,0,0,0};
        output.write(reinterpret_cast<const char*>(row), sizeof(row));
        Check(output.good(), "BMP fixture write");
    };
    writeBmp(L"A.bmp", 255u);
    if (caseSensitive) writeBmp(L"a.bmp", 0u);
    const auto requested = (fixture / (caseSensitive ? L"a.bmp" : L"A.bmp")).wstring();
    const auto scanned = fasticc::ScanImageFolder(requested, false, fasticc::BrowseSortMode::NameAscending);
    Check(scanned.scanSucceeded && !scanned.cancelled, "production folder scan succeeds");
    Check(scanned.files.size() == (caseSensitive ? 2u : 1u), "production scan retains separate sensitive files");
    Check(scanned.files[scanned.currentIndex] == requested, "current index preserves exact sensitive selection");
    fasticc::FolderBrowseRuntime scannedOwner;
    for (const auto& entry : scanned.fingerprints) {
        Check(entry.identity.valid && !entry.logicalPathKey.empty() &&
            entry.source == fasticc::FolderFingerprintSource::FullScan,
            "full scan acquires trusted identity, logical key, and FullScan provenance");
        scannedOwner.UpsertFolderFingerprint(entry.logicalPathKey, entry);
        Check(scannedOwner.FindFolderFingerprint(scannedOwner.KeyForPath(entry.path))->identity.fileIndex == entry.identity.fileIndex,
            "scan-to-owner mapping preserves physical file identity");
    }
    const auto scanCwd = std::filesystem::current_path();
    const auto relativeRequested = std::filesystem::relative(requested, scanCwd).wstring();
    bool cwdChanged = false;
    const auto relativeScan = fasticc::ScanImageFolder(relativeRequested, false, fasticc::BrowseSortMode::NameAscending, [&] {
        if (!cwdChanged) { std::filesystem::current_path(fixture); cwdChanged = true; }
        return false;
    });
    std::filesystem::current_path(scanCwd);
    Check(cwdChanged && relativeScan.scanSucceeded && relativeScan.files == scanned.files,
        "relative scan fixes execution paths before cwd changes");
    for (const auto& entry : relativeScan.fingerprints)
        Check(entry.identity.valid && std::filesystem::path(entry.path).is_absolute(),
            "relative scan acquires identities using captured absolute paths");
    const auto relativeNavigation = fasticc::ScanImageFolderNavigationList(relativeRequested, false, fasticc::BrowseSortMode::NameAscending);
    Check(relativeNavigation.scanSucceeded && relativeNavigation.files == scanned.files,
        "relative navigation resolves paths with the captured working directory");
    const auto navigation = fasticc::ScanImageFolderNavigationList(requested, false, fasticc::BrowseSortMode::NameAscending);
    Check(navigation.scanSucceeded && navigation.files.size() == scanned.files.size(), "fast navigation scan preserves logical files");
    for (const auto& entry : navigation.fingerprints)
        Check(!entry.identity.valid &&
            entry.source == fasticc::FolderFingerprintSource::Unverified,
            "fast enumeration does not fabricate trusted identity or FullScan provenance");
    std::cout << "PRODUCTION_FOLDER_SCAN=PASS CASE_SENSITIVE=" << (caseSensitive ? "PASS" : "NOT_TESTED")
        << " error=" << policyError << '\n';

    // Two RAW formats with one raster stem are ambiguous. Both RAW files
    // remain independently visible and neither is silently auto-paired.
    const auto multiRawFolder = fixture / L"multiple-raw";
    std::filesystem::create_directories(multiRawFolder);
    const auto multiRaster = multiRawFolder / L"scene.jpg";
    const auto multiRawArw = multiRawFolder / L"scene.arw";
    const auto multiRawCr2 = multiRawFolder / L"scene.cr2";
    const auto uniqueRaster = multiRawFolder / L"unique.jpg";
    const auto uniqueRaw = multiRawFolder / L"unique.arw";
    { std::ofstream f(multiRaster); f << "jpg"; }
    { std::ofstream f(multiRawArw); f << "raw"; }
    { std::ofstream f(multiRawCr2); f << "raw"; }
    { std::ofstream f(uniqueRaster); f << "jpg"; }
    { std::ofstream f(uniqueRaw); f << "raw"; }
    const auto uniquePolicy = fasticc::QueryFolderPathCasePolicy(multiRawFolder.wstring());
    const std::wstring expectedUniqueRaster = uniquePolicy == fasticc::PathCasePolicy::Unknown
        ? uniqueRaw.wstring() : uniqueRaster.wstring();
    const std::wstring expectedUniqueRaw = uniquePolicy == fasticc::PathCasePolicy::Unknown
        ? uniqueRaster.wstring() : uniqueRaw.wstring();
    Check(fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
        uniqueRaw.wstring(), false) == expectedUniqueRaster &&
        fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
            uniqueRaster.wstring(), true) == expectedUniqueRaw,
        "initial RAW/JPEG resolution selects the unique preferred member in both directions");
    Check(fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
        multiRawArw.wstring(), false) == multiRawArw.wstring() &&
        fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
            uniqueRaw.wstring(), false, [] { return true; }) == uniqueRaw.wstring(),
        "initial RAW/JPEG resolution preserves ambiguous and cancelled requests");
    const auto ambiguousFull = fasticc::ScanImageFolder(
        multiRaster.wstring(), true, fasticc::BrowseSortMode::NameAscending);
    Check(ambiguousFull.scanSucceeded, "multi RAW folder scan succeeds");
    const auto rasterAsset = std::find_if(
        ambiguousFull.assets.begin(), ambiguousFull.assets.end(),
        [&](const auto& item) { return item.displayPath == multiRaster.wstring(); });
    Check(rasterAsset != ambiguousFull.assets.end() && rasterAsset->rawPath.empty(),
        "ambiguous multi RAW stem is never silently paired");
    const auto uniqueFullAsset = std::find_if(
        ambiguousFull.assets.begin(), ambiguousFull.assets.end(),
        [&](const auto& item) { return item.displayPath == uniqueRaster.wstring(); });
    Check(uniqueFullAsset != ambiguousFull.assets.end() &&
        uniqueFullAsset->rawPath == uniqueRaw.wstring() &&
        uniqueFullAsset->displayIdentity.valid && uniqueFullAsset->displayIdentity.hasStableFileId &&
        uniqueFullAsset->rawIdentity.valid && uniqueFullAsset->rawIdentity.hasStableFileId,
        "full unique RAW pair retains both captured member identities");
    Check(std::find(ambiguousFull.rawRasterCompanionPaths.begin(),
            ambiguousFull.rawRasterCompanionPaths.end(), uniqueRaster.wstring()) !=
        ambiguousFull.rawRasterCompanionPaths.end(),
        "full scan companion index contains the unique raster member");
    Check(std::find(ambiguousFull.rawRasterCompanionPaths.begin(),
            ambiguousFull.rawRasterCompanionPaths.end(), multiRaster.wstring()) ==
        ambiguousFull.rawRasterCompanionPaths.end(),
        "full scan companion index excludes the ambiguous raster member");
    fasticc::FolderBrowseRuntime companionRuntime;
    std::unordered_set<fasticc::LogicalPathKey> companionRawPaths;
    std::unordered_map<fasticc::LogicalPathKey, std::wstring> companionByStem;
    for (const auto& indexedCompanion : ambiguousFull.rawRasterCompanionPaths) {
        const auto companionKey = fasticc::MakeLogicalPathKey(
            indexedCompanion, ambiguousFull.capturedWorkingDirectory, ambiguousFull.pathCasePolicy);
        const auto value = std::filesystem::path(indexedCompanion);
        const auto stem = fasticc::MakeLogicalPathKey(
            (value.parent_path() / value.stem()).wstring(),
            ambiguousFull.capturedWorkingDirectory, ambiguousFull.pathCasePolicy);
        companionRawPaths.insert(companionKey);
        companionByStem.emplace(stem, indexedCompanion);
    }
    companionRuntime.ReplaceCompanionIndex(
        std::move(companionRawPaths), std::move(companionByStem));
    const auto uniqueRasterKey = fasticc::MakeLogicalPathKey(
        uniqueRaster.wstring(), ambiguousFull.capturedWorkingDirectory,
        ambiguousFull.pathCasePolicy);
    const auto uniqueRasterStem = fasticc::MakeLogicalPathKey(
        (uniqueRaster.parent_path() / uniqueRaster.stem()).wstring(),
        ambiguousFull.capturedWorkingDirectory, ambiguousFull.pathCasePolicy);
    const auto multiRasterKey = fasticc::MakeLogicalPathKey(
        multiRaster.wstring(), ambiguousFull.capturedWorkingDirectory,
        ambiguousFull.pathCasePolicy);
    const auto multiRasterStem = fasticc::MakeLogicalPathKey(
        (multiRaster.parent_path() / multiRaster.stem()).wstring(),
        ambiguousFull.capturedWorkingDirectory, ambiguousFull.pathCasePolicy);
    Check(companionRuntime.IsRawRasterCompanion(uniqueRasterKey),
        "owner companion index retains the unique raster member");
    Check(!companionRuntime.IsRawRasterCompanion(multiRasterKey),
        "owner companion index excludes the ambiguous raster member");
    const auto indexedUniqueCompanion =
        companionRuntime.FindRasterCompanionByStem(uniqueRasterStem);
    Check(indexedUniqueCompanion && *indexedUniqueCompanion == uniqueRaster.wstring(),
        "owner companion index resolves the unique raster stem");
    Check(!companionRuntime.FindRasterCompanionByStem(multiRasterStem),
        "owner companion index has no ambiguous raster stem");
    for (const auto& rawPath : {multiRawArw.wstring(), multiRawCr2.wstring()}) {
        Check(std::find(ambiguousFull.files.begin(), ambiguousFull.files.end(), rawPath) !=
            ambiguousFull.files.end(), "multi RAW member remains visible in full scan");
    }
    const auto ambiguousQuick = fasticc::ScanImageFolderNavigationList(
        multiRaster.wstring(), true, fasticc::BrowseSortMode::NameAscending);
    Check(ambiguousQuick.scanSucceeded, "fast multi RAW scan succeeds");
    for (const auto& rawPath : {multiRawArw.wstring(), multiRawCr2.wstring()}) {
        Check(std::find(ambiguousQuick.files.begin(), ambiguousQuick.files.end(), rawPath) !=
            ambiguousQuick.files.end(), "multi RAW member remains visible in fast scan");
    }
    const auto quickRasterAsset = std::find_if(
        ambiguousQuick.assets.begin(), ambiguousQuick.assets.end(),
        [&](const auto& item) { return item.displayPath == multiRaster.wstring(); });
    Check(quickRasterAsset != ambiguousQuick.assets.end() &&
        quickRasterAsset->rawPath.empty() && !quickRasterAsset->displayIdentity.valid &&
        !quickRasterAsset->rawIdentity.valid,
        "fast ambiguous RAW asset has no pairing or delete-authorizing identities");
    Check(ambiguousQuick.rawRasterCompanionPaths.empty(),
        "fast ambiguous RAW scan does not publish an authoritative companion index");

    // A project-owned case-sensitive directory is optional on Windows.  When
    // the filesystem accepts the flag, verify the real scan path both pairs a
    // same-stem RAW and keeps a case-only stem distinct; otherwise report the
    // condition as NOT_TESTED rather than treating an insensitive scan as
    // Sensitive evidence.
    const auto actualFixturePolicy = fasticc::QueryFolderPathCasePolicy(fixture.wstring());
    if (actualFixturePolicy == fasticc::PathCasePolicy::Sensitive) {
        const auto sensitiveRaster = fixture / L"SensitiveScene.JPG";
        const auto sensitiveRaw = fixture / L"SensitiveScene.ARW";
        const auto sensitiveCaseRaster = fixture / L"CaseOnly.JPG";
        const auto sensitiveCaseRaw = fixture / L"caseonly.ARW";
        { std::ofstream f(sensitiveRaster); f << "jpg"; }
        { std::ofstream f(sensitiveRaw); f << "raw"; }
        { std::ofstream f(sensitiveCaseRaster); f << "jpg"; }
        { std::ofstream f(sensitiveCaseRaw); f << "raw"; }
        const auto sensitiveScan = fasticc::ScanImageFolder(
            sensitiveRaster.wstring(), true, fasticc::BrowseSortMode::NameAscending);
        Check(sensitiveScan.scanSucceeded &&
            sensitiveScan.pathCasePolicy == fasticc::PathCasePolicy::Sensitive,
            "Sensitive RAW fixture reports its actual case policy");
        const auto sensitiveAsset = std::find_if(
            sensitiveScan.assets.begin(), sensitiveScan.assets.end(),
            [&](const auto& item) { return item.displayPath == sensitiveRaster.wstring(); });
        Check(sensitiveAsset != sensitiveScan.assets.end() &&
            sensitiveAsset->rawPath == sensitiveRaw.wstring() &&
            sensitiveAsset->displayIdentity.valid && sensitiveAsset->displayIdentity.hasStableFileId &&
            sensitiveAsset->rawIdentity.valid && sensitiveAsset->rawIdentity.hasStableFileId &&
            fasticc::SameFileIdentity(
                sensitiveAsset->displayIdentity,
                fasticc::QueryFileIdentity(sensitiveRaster.wstring())) &&
            fasticc::SameFileIdentity(
                sensitiveAsset->rawIdentity,
                fasticc::QueryFileIdentity(sensitiveRaw.wstring())),
            "Sensitive full scan pairs same-stem RAW with both captured identities");
        Check(std::find(sensitiveScan.rawRasterCompanionPaths.begin(),
                sensitiveScan.rawRasterCompanionPaths.end(), sensitiveRaster.wstring()) !=
            sensitiveScan.rawRasterCompanionPaths.end(),
            "Sensitive companion index contains the same-stem raster");
        const auto sensitiveCaseAsset = std::find_if(
            sensitiveScan.assets.begin(), sensitiveScan.assets.end(),
            [&](const auto& item) { return item.displayPath == sensitiveCaseRaster.wstring(); });
        Check(sensitiveCaseAsset != sensitiveScan.assets.end() &&
            sensitiveCaseAsset->rawPath.empty(),
            "Sensitive case-only stem does not alias a RAW companion");
        Check(std::find(sensitiveScan.rawRasterCompanionPaths.begin(),
                sensitiveScan.rawRasterCompanionPaths.end(), sensitiveCaseRaster.wstring()) ==
            sensitiveScan.rawRasterCompanionPaths.end(),
            "Sensitive companion index excludes the case-only stem");
        std::cout << "SENSITIVE_RAW_PAIRING=PASS\n";
    } else {
        std::cout << "SENSITIVE_RAW_PAIRING=NOT_TESTED policy=" <<
            static_cast<int>(actualFixturePolicy) << " setup_error=" << policyError << '\n';
    }

    // Use a separate project-owned directory for the ordinary Windows
    // insensitive case.  The test is conditional so an unusual host that
    // reports Sensitive/Unknown cannot produce a false Insensitive pass.
    const auto insensitiveRawFolder = fixture.parent_path() / L"b1-folder-insensitive-raw";
    std::error_code insensitiveEc;
    std::filesystem::remove_all(insensitiveRawFolder, insensitiveEc);
    std::filesystem::create_directories(insensitiveRawFolder);
    const auto actualInsensitivePolicy =
        fasticc::QueryFolderPathCasePolicy(insensitiveRawFolder.wstring());
    if (actualInsensitivePolicy == fasticc::PathCasePolicy::Insensitive) {
        const auto insensitiveRaster = insensitiveRawFolder / L"InsensitiveScene.JPG";
        const auto insensitiveRaw = insensitiveRawFolder / L"insensitivescene.ARW";
        { std::ofstream f(insensitiveRaster); f << "jpg"; }
        { std::ofstream f(insensitiveRaw); f << "raw"; }
        const auto insensitiveScan = fasticc::ScanImageFolder(
            insensitiveRaster.wstring(), true, fasticc::BrowseSortMode::NameAscending);
        Check(insensitiveScan.scanSucceeded &&
            insensitiveScan.pathCasePolicy == fasticc::PathCasePolicy::Insensitive,
            "Insensitive RAW fixture reports its actual case policy");
        const auto insensitiveAsset = std::find_if(
            insensitiveScan.assets.begin(), insensitiveScan.assets.end(),
            [&](const auto& item) { return item.displayPath == insensitiveRaster.wstring(); });
        Check(insensitiveAsset != insensitiveScan.assets.end() &&
            insensitiveAsset->rawPath == insensitiveRaw.wstring() &&
            insensitiveAsset->displayIdentity.valid && insensitiveAsset->displayIdentity.hasStableFileId &&
            insensitiveAsset->rawIdentity.valid && insensitiveAsset->rawIdentity.hasStableFileId &&
            fasticc::SameFileIdentity(
                insensitiveAsset->displayIdentity,
                fasticc::QueryFileIdentity(insensitiveRaster.wstring())) &&
            fasticc::SameFileIdentity(
                insensitiveAsset->rawIdentity,
                fasticc::QueryFileIdentity(insensitiveRaw.wstring())),
            "Insensitive full scan pairs a case-only RAW stem with both captured identities");
        Check(std::find(insensitiveScan.rawRasterCompanionPaths.begin(),
                insensitiveScan.rawRasterCompanionPaths.end(), insensitiveRaster.wstring()) !=
            insensitiveScan.rawRasterCompanionPaths.end(),
            "Insensitive companion index contains the case-only raster pair");
        std::cout << "INSENSITIVE_RAW_PAIRING=PASS\n";
    } else {
        std::cout << "INSENSITIVE_RAW_PAIRING=NOT_TESTED policy=" <<
            static_cast<int>(actualInsensitivePolicy) << '\n';
    }

    const auto initial = runtime.BeginInitialPathAuthority(L"image-A");
    Check(runtime.CanCommitInitialPath(initial), "initial-path ticket should start current");
    const auto initialGeneration = runtime.NextInitialPathGeneration();
    runtime.MarkInitialPathResolvePending(initialGeneration);
    Check(runtime.InitialPathResolvePending() && runtime.InitialPathFeedbackGeneration() == initialGeneration,
        "initial-path feedback state is runtime-owned");
    runtime.ClearInitialPathResolvePending();
    // D1 production-route coverage: unknown extensions still reach the full-path
    // special-route predicate instead of being discarded by the filename prefilter.
    const auto specialPath = fixture / L"kept.qiewer-special";
    { std::ofstream special(specialPath, std::ios::binary | std::ios::trunc); special << "special"; }
    const auto specialNavigation = fasticc::ScanImageFolderNavigationList(
        requested, false, fasticc::BrowseSortMode::NameAscending);
    Check(std::find(specialNavigation.files.begin(), specialNavigation.files.end(), specialPath.wstring()) !=
        specialNavigation.files.end(), "D1 filename prefilter preserves special full-path browse routes");

    // Non-gating controlled-directory timing evidence. Correctness remains the gate.
    const auto d1Fixture = std::filesystem::path(fasticc::FullPath(L".")) / L"test_artifacts" / L"d1-mixed-scan";
    std::filesystem::remove_all(d1Fixture);
    std::filesystem::create_directories(d1Fixture);
    for (int i = 0; i < 160; ++i) {
        std::ofstream(d1Fixture / (L"photo_" + std::to_wstring(i) + L".jpg")) << "jpg";
        std::ofstream(d1Fixture / (L"photo_" + std::to_wstring(i) + L".arw")) << "raw";
        std::ofstream(d1Fixture / (L"noise_" + std::to_wstring(i) + L".tmp")) << "tmp";
        std::ofstream(d1Fixture / (L"note_" + std::to_wstring(i) + L".txt")) << "txt";
    }
    { std::ofstream special(d1Fixture / L"plugin.qiewer-special"); special << "special"; }
    const auto d1Current = (d1Fixture / L"photo_0.jpg").wstring();

    // Stage 4 before/after evidence for the exact classification hotspot.
    // The legacy side reproduces the old owning path/extension/ToLower work.
    // This controlled fixture contains only JPG/ARW, unsupported text/temp, and
    // the synthetic special route, so the benchmark does not become a second
    // production format whitelist.
    struct D1ClassifierSample { long long microseconds = 0; std::size_t accepted = 0u; };
    const auto measureClassifierScan = [&](bool legacy) {
        const auto started = std::chrono::steady_clock::now();
        std::size_t accepted = 0u;
        const std::wstring pattern = (d1Fixture / L"*").wstring();
        WIN32_FIND_DATAW data{};
        HANDLE search = FindFirstFileExW(
            pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
            FIND_FIRST_EX_LARGE_FETCH);
        if (search == INVALID_HANDLE_VALUE && GetLastError() == ERROR_INVALID_PARAMETER) {
            search = FindFirstFileExW(
                pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
        }
        Check(search != INVALID_HANDLE_VALUE, "D1 classifier benchmark opens controlled directory");
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) continue;
            if (legacy) {
                const std::wstring candidate = (d1Fixture / data.cFileName).wstring();
                const std::wstring extension =
                    fasticc::ToLower(std::filesystem::path(candidate).extension().wstring());
                const bool knownFixtureImage = extension == L".jpg" || extension == L".arw";
                if (knownFixtureImage || qiewer::integration::ShouldIncludeInBrowse(candidate)) ++accepted;
            } else {
                const std::wstring_view fileName(data.cFileName);
                const bool knownImage = fasticc::IsImageExtension(fileName);
                const bool specialRouteCandidate = !knownImage &&
                    qiewer::integration::MayIncludeInBrowseByExtension(fileName);
                if (knownImage || specialRouteCandidate) {
                    // Mirror production: construct the full candidate only after
                    // the filename prefilter accepts it; special routes still use
                    // the authoritative full-path predicate.
                    const std::wstring candidate = (d1Fixture / data.cFileName).wstring();
                    Check(!candidate.empty(), "D1 accepted item constructs a full candidate");
                    if (knownImage || qiewer::integration::ShouldIncludeInBrowse(candidate)) ++accepted;
                }
            }
        } while (FindNextFileW(search, &data));
        const DWORD enumerationError = GetLastError();
        FindClose(search);
        Check(enumerationError == ERROR_NO_MORE_FILES, "D1 classifier benchmark enumerates completely");
        return D1ClassifierSample{
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - started).count(), accepted};
    };
    long long legacyClassifierUs = 0;
    long long viewClassifierUs = 0;
    std::size_t classifierAccepted = 0u;
    for (int round = 0; round < 6; ++round) {
        const auto first = measureClassifierScan((round % 2) == 0);
        const auto second = measureClassifierScan((round % 2) != 0);
        const auto legacySample = (round % 2) == 0 ? first : second;
        const auto viewSample = (round % 2) == 0 ? second : first;
        Check(legacySample.accepted == viewSample.accepted,
            "D1 legacy/view classifiers accept the same controlled files");
        legacyClassifierUs += legacySample.microseconds;
        viewClassifierUs += viewSample.microseconds;
        classifierAccepted = viewSample.accepted;
    }
    Check(classifierAccepted == 321u,
        "D1 classifier fixture contains 320 ordinary images plus one special route");
    std::cout << "D1_SCAN_CLASSIFIER_BENCH legacy_avg_us=" << (legacyClassifierUs / 6)
              << " view_avg_us=" << (viewClassifierUs / 6)
              << " files_on_disk=641 accepted_before_companion=" << classifierAccepted << '\n';
    const auto scanStarted = std::chrono::steady_clock::now();
    const auto d1Measured = fasticc::ScanImageFolderNavigationList(
        d1Current, true, fasticc::BrowseSortMode::NameAscending);
    const auto scanUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - scanStarted).count();
    Check(d1Measured.scanSucceeded && !d1Measured.cancelled, "D1 controlled mixed scan succeeds");
    Check(d1Measured.files.size() == 161u,
        "D1 mixed scan keeps JPG companions plus special route and filters ordinary noise");
    bool d1CancelSeen = false;
    const auto d1Cancelled = fasticc::ScanImageFolderNavigationList(
        d1Current, false, fasticc::BrowseSortMode::NameAscending, [&] {
            d1CancelSeen = true;
            return true;
        });
    Check(d1CancelSeen && d1Cancelled.cancelled && !d1Cancelled.scanSucceeded,
        "D1 controlled mixed scan preserves cancellation");
    std::cout << "D1_FOLDER_SCAN measured_us=" << scanUs
              << " files_on_disk=641 accepted=" << d1Measured.files.size() << '\n';

    // F2.2: Verify stale order work cancellation and ticket retirement
    {
        fasticc::FolderBrowseRuntime testRuntime;
        const auto ticket1 = testRuntime.BeginScanAuthority(L"folder-1");
        Check(testRuntime.CanCommitScan(ticket1), "ticket1 starts current");
        const auto gen1 = testRuntime.NextScanGeneration();

        fasticc::ExplorerOrderWork staleOrder;
        staleOrder.generation = gen1;
        staleOrder.ticket = ticket1;
        staleOrder.request.currentPath = L"pic1.jpg";

        // New scan begins on directory switch / reload
        const auto ticket2 = testRuntime.BeginScanAuthority(L"folder-2");
        const auto gen2 = testRuntime.NextScanGeneration();
        Check(!testRuntime.CanCommitScan(ticket1), "advancing scan authority invalidates old ticket1");
        Check(testRuntime.CanCommitScan(ticket2), "ticket2 is now current authority");
        Check(!testRuntime.CanCommitScan(staleOrder.ticket), "stale order work ticket cannot commit");
        Check(staleOrder.generation != gen2, "stale order work generation does not match current");
    }

    // F6: pending order queue is latest-wins and preserves work serial authority.
    {
        fasticc::FolderBrowseRuntime serialRuntime;
        fasticc::ExplorerOrderWork oldWork;
        oldWork.generation = 7u;
        oldWork.serial = 41u;
        fasticc::ExplorerOrderWork latestWork;
        latestWork.generation = 7u;
        latestWork.serial = 42u;
        serialRuntime.QueueOrderWork(std::move(oldWork));
        serialRuntime.QueueOrderWork(std::move(latestWork));
        fasticc::ExplorerOrderWork latestTakenOrder;
        Check(serialRuntime.WaitTakeOrderWork(latestTakenOrder), "latest order work is available");
        Check(latestTakenOrder.serial == 42u, "pending Explorer order queue must retain only the latest serial");
    }

    // F2.3: ExplorerOrderWindow usability and refresh candidate retention
    {
        fasticc::ExplorerOrderWindow blankWindow;
        Check(!blankWindow.usable(), "blank window is not usable");
        blankWindow.authoritative = true;
        blankWindow.totalItemCount = 10;
        blankWindow.items.push_back({L"1.jpg", 0});
        blankWindow.sourceWindowHandle = 0x1234;
        Check(blankWindow.usable(), "window with items and valid count is usable");

        fasticc::ExplorerOrderWindowRequest refreshRequest;
        refreshRequest.refreshCurrent = true;
        refreshRequest.sourceWindowHandle = blankWindow.sourceWindowHandle;
        refreshRequest.previousSortSignature = L"sort-sig-test";
        refreshRequest.sourceAnchorPath = L"C:\\test\\1.jpg";
        refreshRequest.sourceAnchorIndex = 0;
        Check(refreshRequest.refreshCurrent, "refresh request preserves refreshCurrent flag");
        Check(refreshRequest.sourceWindowHandle == 0x1234, "refresh preserves verified candidate source window");
        Check(refreshRequest.previousSortSignature == L"sort-sig-test", "refresh preserves sort signature candidate");
        Check(refreshRequest.sourceAnchorPath == L"C:\\test\\1.jpg", "refresh preserves anchor path");
    }

    // F2.4: Desktop physical directory detection
    {
        Check(!fasticc::IsDesktopPhysicalDirectory(L""), "empty path is not desktop");
        Check(!fasticc::IsDesktopPhysicalDirectory(L"C:\\Windows"), "C:\\Windows is not desktop");
        PWSTR desktopPathRaw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr, &desktopPathRaw)) && desktopPathRaw) {
            const std::wstring desktopPath = desktopPathRaw;
            CoTaskMemFree(desktopPathRaw);
            Check(fasticc::IsDesktopPhysicalDirectory(desktopPath), "user desktop path is recognized as desktop");
        }
        PWSTR publicDesktopRaw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_PublicDesktop, KF_FLAG_DEFAULT, nullptr, &publicDesktopRaw)) && publicDesktopRaw) {
            const std::wstring publicDesktop = publicDesktopRaw;
            CoTaskMemFree(publicDesktopRaw);
            Check(fasticc::IsDesktopPhysicalDirectory(publicDesktop), "public desktop path is recognized as desktop");
        }
    }

    runtime.SetClosing(true);
    Check(!runtime.CanCommitScan(scan), "closing must invalidate scan commit");
    Check(!runtime.CanCommitInitialPath(initial), "closing must invalidate initial-path commit");

    // Large-folder navigation enumeration (>512 files) builds usable browse-only
    // RAW/JPEG groups without fabricating identities, while excluding an
    // injected missing currentPath from manufacturing a fake 1-to-1 pair.
    {
        fasticc::FolderBrowseRuntime enumGroupRuntime;
        const std::vector<std::wstring> enumPaths{
            L"C:\\qiewer-enum\\001.jpg",   // 0: pair with 1
            L"C:\\qiewer-enum\\001.arw",   // 1
            L"C:\\qiewer-enum\\002.arw",   // 2: existing RAW on disk
            L"C:\\qiewer-enum\\002.jpg",   // 3: injected missing currentPath
        };
        enumGroupRuntime.RebuildRawJpegGroupProjectionForNavigationEnumeration(
            enumPaths, fasticc::PathCasePolicy::Insensitive, true, false, 3u);
        Check(enumGroupRuntime.RawJpegGroupProjectionUsable() &&
            !enumGroupRuntime.NavigationEnumerationTruncated() &&
            enumGroupRuntime.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Unknown,
            "complete non-truncated enumeration builds browse-only group projection without full projection policy");
        Check(enumGroupRuntime.OtherMember(0u) == std::optional<std::size_t>(1u) &&
            !enumGroupRuntime.OtherMember(2u) &&
            !enumGroupRuntime.OtherMember(3u),
            "injected missing currentPath cannot pair with an existing RAW on disk");
        Check(enumGroupRuntime.ResolveGroupStep(3u, 1) == std::optional<std::size_t>(0u) &&
            enumGroupRuntime.ResolveGroupStep(2u, 1) == std::optional<std::size_t>(3u),
            "injected missing singleton still participates in group navigation order");

        enumGroupRuntime.RebuildRawJpegGroupProjectionForNavigationEnumeration(
            enumPaths, fasticc::PathCasePolicy::Insensitive, false, true);
        Check(!enumGroupRuntime.RawJpegGroupProjectionUsable() &&
            enumGroupRuntime.NavigationEnumerationTruncated(),
            "truncated enumeration stays ungrouped and marks truncation");

        const auto largeDir = fixture.parent_path() / L"b1-large-nav-enum";
        std::filesystem::remove_all(largeDir, fixtureEc);
        std::filesystem::create_directories(largeDir);
        for (int i = 0; i < 550; ++i) {
            std::ofstream(largeDir / (L"img_" + std::to_wstring(1000 + i) + L".jpg")) << "jpg";
        }
        const auto pairJpg = largeDir / L"pair_stem.jpg";
        const auto pairRaw = largeDir / L"pair_stem.arw";
        const auto orphanRaw = largeDir / L"missing_pair.arw";
        const auto missingJpg = largeDir / L"missing_pair.jpg";
        const auto multiDotJpg = largeDir / L"a.b.jpg";
        const auto multiDotRaw = largeDir / L"a.b.cr3";
        const auto multiDotExtraJpg = largeDir / L"a.b.c.jpg";
        const auto multiDotExtraRaw = largeDir / L"a.b.c.arw";
        const auto multiJpgA = largeDir / L"dup.jpg";
        const auto multiJpgB = largeDir / L"dup.jpeg";
        const auto multiJpgRaw = largeDir / L"dup.arw";
        for (const auto& file : {pairJpg, pairRaw, orphanRaw, multiDotJpg, multiDotRaw,
                multiDotExtraJpg, multiDotExtraRaw, multiJpgA, multiJpgB, multiJpgRaw}) {
            std::ofstream(file) << "data";
        }

        const auto largeNav = fasticc::ScanImageFolderNavigationList(
            pairJpg.wstring(), false, fasticc::BrowseSortMode::FollowExplorer);
        Check(largeNav.scanSucceeded && largeNav.directoryEnumerationComplete &&
            !largeNav.truncated && !largeNav.currentPathInjected &&
            largeNav.injectedCurrentIndex == (std::numeric_limits<std::size_t>::max)() &&
            largeNav.files.size() >= 560u,
            "large folder navigation scan completes enumeration without truncation");
        fasticc::FolderBrowseRuntime largeRuntime;
        largeRuntime.RebuildRawJpegGroupProjectionForNavigationEnumeration(
            largeNav.files, largeNav.pathCasePolicy, largeNav.directoryEnumerationComplete,
            largeNav.truncated, largeNav.injectedCurrentIndex);
        Check(largeRuntime.RawJpegGroupProjectionUsable(),
            "large folder navigation enumeration builds usable group projection");

        const auto injectedNav = fasticc::ScanImageFolderNavigationList(
            missingJpg.wstring(), false, fasticc::BrowseSortMode::FollowExplorer);
        Check(injectedNav.scanSucceeded && injectedNav.directoryEnumerationComplete &&
            injectedNav.currentPathInjected &&
            injectedNav.injectedCurrentIndex < injectedNav.files.size(),
            "navigation scan records injected index when currentPath is absent from disk");
        largeRuntime.RebuildRawJpegGroupProjectionForNavigationEnumeration(
            injectedNav.files, injectedNav.pathCasePolicy, injectedNav.directoryEnumerationComplete,
            injectedNav.truncated, injectedNav.injectedCurrentIndex);
        Check(!largeRuntime.OtherMember(injectedNav.injectedCurrentIndex),
            "injected missing file from disk scan cannot form a fake RAW/JPG pair");

        const auto largePolicy = fasticc::QueryFolderPathCasePolicy(largeDir.wstring());
        if (largePolicy != fasticc::PathCasePolicy::Unknown) {
            Check(fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
                multiDotJpg.wstring(), true) == multiDotRaw.wstring(),
                "targeted stem lookup resolves multi-dot stem to exact RAW companion");
            Check(fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
                multiDotExtraRaw.wstring(), false) == multiDotExtraJpg.wstring(),
                "targeted stem lookup resolves longer dotted stem separately");
            Check(fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
                multiJpgRaw.wstring(), false) == multiJpgRaw.wstring(),
                "targeted stem lookup preserves multi-JPEG ambiguity");
        }
        std::filesystem::remove_all(largeDir, fixtureEc);
    }

    {
        fasticc::FolderBrowseRuntime stateRuntime;
        const auto gen1 = stateRuntime.NextScanGeneration();
        Check(stateRuntime.CurrentEnumerationState() == fasticc::FolderEnumerationState::Pending,
            "initial enumeration state starts at Pending");
        Check(!stateRuntime.HasFullScanIdentityAuthority(),
            "pending state cannot authorize full scan identity");
        Check(!stateRuntime.HasNavigationEnumerationCommitted(gen1),
            "pending state has not committed navigation enumeration");

        stateRuntime.CommitEnumerationState(gen1, fasticc::FolderEnumerationState::FilenameComplete);
        Check(stateRuntime.CurrentEnumerationState() == fasticc::FolderEnumerationState::FilenameComplete,
            "state transitions to FilenameComplete");
        Check(stateRuntime.HasNavigationEnumerationCommitted(gen1),
            "FilenameComplete marks navigation enumeration committed");
        Check(!stateRuntime.HasFullScanIdentityAuthority(),
            "FilenameComplete alone cannot authorize full scan identity");

        stateRuntime.CommitEnumerationState(gen1, fasticc::FolderEnumerationState::MergeConflict);
        Check(stateRuntime.CurrentEnumerationState() == fasticc::FolderEnumerationState::MergeConflict,
            "state transitions to MergeConflict");
        Check(stateRuntime.HasNavigationEnumerationCommitted(gen1),
            "MergeConflict marks navigation enumeration committed");
        Check(!stateRuntime.NavigationEnumerationTruncated(),
            "MergeConflict is distinct from Truncated");
        Check(!stateRuntime.HasFullScanIdentityAuthority(),
            "MergeConflict cannot authorize full scan identity");

        stateRuntime.CommitEnumerationState(gen1, fasticc::FolderEnumerationState::Truncated);
        Check(stateRuntime.NavigationEnumerationTruncated(),
            "Truncated state sets NavigationEnumerationTruncated");
        stateRuntime.ClearRawJpegGroupProjection();
        Check(stateRuntime.NavigationEnumerationTruncated(),
            "ClearRawJpegGroupProjection does not erase Truncated state");

        stateRuntime.CommitEnumerationState(gen1, fasticc::FolderEnumerationState::IdentityVerified);
        stateRuntime.SetCompleteFolderProjection(fasticc::PathCasePolicy::Insensitive);
        Check(stateRuntime.HasFullScanIdentityAuthority(),
            "IdentityVerified state grants full scan identity authority");

        // Thumbnail scan generation preserves ordinary IdentityVerified and policy.
        const auto thumbGen = stateRuntime.NextThumbnailScanGeneration();
        Check(thumbGen > gen1 &&
            stateRuntime.HasFullScanIdentityAuthority() &&
            stateRuntime.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Insensitive,
            "NextThumbnailScanGeneration preserves ordinary full scan identity authority and policy");

        // Stale generation commit is ignored
        stateRuntime.CommitEnumerationState(gen1, fasticc::FolderEnumerationState::Pending);
        Check(stateRuntime.HasFullScanIdentityAuthority(),
            "stale generation commit cannot overwrite current identity authority");

        const auto gen2 = stateRuntime.NextScanGeneration();
        Check(!stateRuntime.HasNavigationEnumerationCommitted(gen2),
            "new generation has not committed navigation enumeration");
        Check(stateRuntime.CurrentEnumerationState() == fasticc::FolderEnumerationState::Pending,
            "advancing scan generation resets enumeration state to Pending");
        Check(!stateRuntime.HasFullScanIdentityAuthority(),
            "advancing scan generation revokes identity authority until next full scan");
        Check(stateRuntime.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Unknown,
            "advancing scan generation revokes complete folder projection policy");

        // Thumbnail scan generation must not upgrade Pending to IdentityVerified.
        const auto thumbPendingGen = stateRuntime.NextThumbnailScanGeneration();
        Check(thumbPendingGen > gen2 &&
            stateRuntime.CurrentEnumerationState() == fasticc::FolderEnumerationState::Pending &&
            !stateRuntime.HasFullScanIdentityAuthority(),
            "NextThumbnailScanGeneration never upgrades Pending to IdentityVerified");

        // Fingerprint provenance protection in UpsertFolderFingerprint:
        // default source is Unverified; same-identity decode preserves FullScan;
        // changed identity revokes FullScan.
        const auto fpKey = fasticc::MakeLogicalPathKey(
            L"C:\\folder\\prov.jpg", L"C:\\", fasticc::PathCasePolicy::Insensitive);
        fasticc::FolderFileFingerprint unverifiedFp;
        Check(unverifiedFp.source == fasticc::FolderFingerprintSource::Unverified,
            "FolderFileFingerprint defaults to Unverified source");
        unverifiedFp.path = fpKey.DisplayPath();
        unverifiedFp.logicalPathKey = fpKey;
        unverifiedFp.identity.valid = true;
        unverifiedFp.identity.hasStableFileId = true;
        unverifiedFp.identity.fileIndex = 100u;
        unverifiedFp.identity.fileSize = 500u;
        stateRuntime.UpsertFolderFingerprint(fpKey, unverifiedFp);
        Check(stateRuntime.FindFolderFingerprint(fpKey)->source == fasticc::FolderFingerprintSource::Unverified,
            "UpsertFolderFingerprint preserves Unverified provenance when no FullScan exists");

        auto fullFp = unverifiedFp;
        fullFp.source = fasticc::FolderFingerprintSource::FullScan;
        fullFp.created = 777u;
        stateRuntime.UpsertFolderFingerprint(fpKey, fullFp);
        Check(stateRuntime.FindFolderFingerprint(fpKey)->source == fasticc::FolderFingerprintSource::FullScan,
            "FullScan fingerprint records FullScan provenance");

        // Scenario E: normal decode / prefetch with same identity retains FullScan
        stateRuntime.UpsertFolderFingerprint(fpKey, unverifiedFp);
        const auto retainedFp = stateRuntime.FindFolderFingerprint(fpKey);
        Check(retainedFp &&
            retainedFp->source == fasticc::FolderFingerprintSource::FullScan &&
            retainedFp->created == 777u,
            "same-identity decode/prefetch preserves FullScan provenance and creation timestamp");

        // Scenario D: changed identity revokes FullScan provenance
        auto changedFp = unverifiedFp;
        changedFp.identity.fileIndex = 101u;
        stateRuntime.UpsertFolderFingerprint(fpKey, changedFp);
        const auto revokedFp = stateRuntime.FindFolderFingerprint(fpKey);
        Check(revokedFp &&
            revokedFp->source == fasticc::FolderFingerprintSource::Unverified &&
            revokedFp->identity.fileIndex == 101u,
            "changed identity revokes FullScan provenance instead of upgrading");
    }

    std::cout << "PASS: folder browse runtime\n";
    return 0;
}
