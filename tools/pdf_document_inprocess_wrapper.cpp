#define PdfDocumentSession PdfDocumentSessionInProcess
#define IsPdfDocumentPath IsPdfDocumentPathInProcess
#define LoadPdfDocumentDescriptor LoadPdfDocumentDescriptorInProcess
#define RenderPdfPagePreview RenderPdfPagePreviewInProcess
#define RenderPdfPagePreviewBatch RenderPdfPagePreviewBatchInProcess
#define RenderPdfPagePng RenderPdfPagePngInProcess
#define RenderPdfPagesPng RenderPdfPagesPngInProcess
#include "../src/pdf_document.cpp"

#include <iostream>

namespace fasticc {

// Test-only code in the existing facade wrapper. A real native document held
// by another MTA models the completion tail that outlives IAsyncInfo's terminal
// notification. No production hook or DLL export call is needed.
bool TestPdfNativeRetirement(const std::wstring& path, DWORD tailDelay = 150u) {
    std::wstring error;
    auto first = PdfDocumentSessionInProcess::Open(path, error);
    auto last = PdfDocumentSessionInProcess::Open(path, error);
    std::shared_ptr<DecodedImage> image;
    if (!first || !last || !last->RenderPreview(0u, 192u, image, error)) return false;
    const ULONGLONG firstStarted = GetTickCount64();
    first.reset();
    const ULONGLONG firstElapsed = GetTickCount64() - firstStarted;
    // Another session stays usable; closing one owner must not consume the
    // final-owner drain timeout waiting for that live document.
    if (firstElapsed >= 1000u || !last->RenderPreview(0u, 192u, image, error)) return false;

    std::promise<bool> ready;
    auto readyFuture = ready.get_future();
    std::atomic<bool> release{false};
    std::atomic<bool> tailReleased{false};
    std::thread nativeTail([&]() {
        const HRESULT initialized = RoInitialize(RO_INIT_MULTITHREADED);
        bool announced = false;
        bool releasedObjects = false;
        try {
            winrt::Windows::Storage::Streams::IRandomAccessStream input{nullptr};
            winrt::check_hresult(CreateRandomAccessStreamOnFile(path.c_str(), 0u,
                winrt::guid_of<decltype(input)>(), winrt::put_abi(input)));
            auto operation = winrt::Windows::Data::Pdf::PdfDocument::LoadFromStreamAsync(input);
            auto document = operation.get();
            operation.Close();
            operation = nullptr;
            ready.set_value(true);
            announced = true;
            while (!release.load(std::memory_order_acquire)) Sleep(1u);
            document = nullptr;
            input.Close();
            input = nullptr;
            releasedObjects = true;
        } catch (...) {
            if (!announced) ready.set_value(false);
        }
        if (SUCCEEDED(initialized)) RoUninitialize();
        if (releasedObjects) tailReleased.store(true, std::memory_order_release);
    });
    if (!readyFuture.get()) {
        nativeTail.join();
        return false;
    }
    std::thread releaseTail([&]() {
        // Release only after the final owner's destructor actually begins.
        // This makes the late reference unavoidable even on a slow machine.
        while (gPdfApartmentOwners.load(std::memory_order_acquire) != 0u) Sleep(1u);
        Sleep(tailDelay);
        release.store(true, std::memory_order_release);
    });
    const ULONGLONG lastStarted = GetTickCount64();
    last.reset();
    const ULONGLONG lastElapsed = GetTickCount64() - lastStarted;
    releaseTail.join();
    nativeTail.join();
    const bool released = tailReleased.load(std::memory_order_acquire);
    const ULONGLONG retiredDeadline = GetTickCount64() + 2000u;
    while (GetModuleHandleW(L"Windows.Data.Pdf.dll") && GetTickCount64() < retiredDeadline) Sleep(10u);
    const bool retired = released && GetModuleHandleW(L"Windows.Data.Pdf.dll") == nullptr;
    // Leave the test process clean even when testing the old one-shot reclaim.
    const HRESULT cleanupApartment = RoInitialize(RO_INIT_MULTITHREADED);
    CoFreeUnusedLibrariesEx(0u, 0u);
    if (SUCCEEDED(cleanupApartment)) RoUninitialize();
    std::wcout << L"PDF native retirement: overlappingOwnerMs=" << firstElapsed
        << L" lastOwnerMs=" << lastElapsed << L" tailReleased=" << released
        << L" retired=" << retired << L"\n";
    return retired && lastElapsed >= 100u &&
        lastElapsed < (tailDelay > 2000u ? 2300u : 2000u);
}

// A deliberately non-cooperative async action keeps Started after Cancel.
// Unlike the notification-delay case below, this covers native work that has
// not reached terminal status at the original two-second drain deadline.
struct NonCooperativePdfTestOperation {
    struct State {
        std::atomic<bool> finished{false};
        std::atomic<bool> cancelled{false};
        std::atomic<unsigned> closes{0u};
        bool failCompletionRegistration = false;
        std::function<void()> complete;
    };
    std::shared_ptr<State> state = std::make_shared<State>();
    template <typename T> void Completed(T callback) const {
        if (state->failCompletionRegistration) winrt::throw_hresult(E_FAIL);
        state->complete = [callback]() { callback(nullptr, nullptr); };
    }
    winrt::Windows::Foundation::AsyncStatus Status() const {
        return state->finished.load(std::memory_order_acquire)
            ? winrt::Windows::Foundation::AsyncStatus::Completed
            : winrt::Windows::Foundation::AsyncStatus::Started;
    }
    void Cancel() const { state->cancelled.store(true, std::memory_order_release); }
    void Close() const { ++state->closes; }
    HRESULT ErrorCode() const { return E_FAIL; }
};

bool TestPdfCompletionRegistrationFailure() {
    NonCooperativePdfTestOperation operation;
    operation.state->finished.store(true, std::memory_order_release);
    operation.state->failCompletionRegistration = true;
    auto event = std::make_shared<WaitEventState>();
    if (!event->handle) return false;
    PdfNativeRetirement retirement;
    auto resource = std::make_shared<int>(1);
    std::weak_ptr<int> lifetime = resource;
    const HRESULT hr = WaitForOperationUntilReturn(operation, 30u, nullptr, event);
    // Use the same failure/retirement boundary as WaitForOperation. A terminal
    // status without an installed completion observer cannot release the page.
    if (FAILED(hr) && !PdfNativeRetirement::Finished(operation, event))
        retirement.Retain(operation, event, [held = resource]() { (void)held; });
    resource.reset();
    const bool retained = hr == E_FAIL && !event->registered &&
        retirement.pending.load(std::memory_order_acquire) &&
        !lifetime.expired() && operation.state->closes == 0u;
    // Test teardown obtains actual notification proof on the simulated action.
    // Production does not invent proof or retry an unobservable native action.
    operation.state->failCompletionRegistration = false;
    operation.Completed([event](auto const&, auto const&) { SetEvent(event->handle); });
    event->registered = true;
    const bool heldBeforeNotification = !PdfNativeRetirement::Finished(operation, event);
    operation.state->complete();
    retirement.Drain();
    const bool released = lifetime.expired() && operation.state->closes == 1u;
    std::wcout << L"PDF failed completion registration: retained=" << retained
        << L" heldBeforeNotification=" << heldBeforeNotification
        << L" released=" << released << L"\n";
    return retained && heldBeforeNotification && released;
}

bool TestPdfNonCooperativeOperation() {
    if (!TestPdfCompletionRegistrationFailure()) return false;
    RoScope ro;
    NonCooperativePdfTestOperation operation;
    PdfNativeRetirement retirement;
    auto resource = std::make_shared<int>(1);
    std::weak_ptr<int> resourceLifetime = resource;
    const auto started = GetTickCount64();
    const HRESULT hr = WaitForOperation(operation, 30u, nullptr, retirement,
        [held = resource]() { (void)held; });
    const auto elapsed = GetTickCount64() - started;
    resource.reset();
    const bool retained = retirement.pending.load(std::memory_order_acquire) &&
        !resourceLifetime.expired() && operation.state->cancelled && operation.state->closes == 0u;
    operation.state->finished.store(true, std::memory_order_release);
    operation.state->complete();
    retirement.Drain();
    const bool released = resourceLifetime.expired() && operation.state->closes == 1u;
    std::wcout << L"PDF non-cooperative operation: elapsedMs=" << elapsed
        << L" retained=" << retained << L" released=" << released << L"\n";
    return hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT) && elapsed >= 2000u &&
        elapsed < 3000u && retained && released;
}

// Exercise the real executor and its deferred Stop path. The controlled
// completion notification stays pending past two seconds while real native
// document/page/stream resources are retained. This is a completion fault
// simulation, not a claim that the Windows PDF driver was made to hang.
bool TestPdfPendingNativeCompletion(const std::wstring& path) {
    if (!SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", L"1") ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", L"60") ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_TEST_COMPLETION_HOLD_MS", L"4200")) return false;
    const auto ownersBefore = gPdfApartmentOwners.load(std::memory_order_acquire);
    std::wstring error;
    auto session = PdfDocumentSessionInProcess::Open(path, error);
    std::shared_ptr<DecodedImage> image;
    const auto started = GetTickCount64();
    const bool rendered = session && session->RenderPreview(0u, 192u, image, error);
    const auto elapsed = GetTickCount64() - started;
    SetEnvironmentVariableW(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", nullptr);
    SetEnvironmentVariableW(L"QIEWER_PDF_TEST_COMPLETION_HOLD_MS", nullptr);
    const bool retained = gPdfApartmentOwners.load(std::memory_order_acquire) > ownersBefore;
    // Rejected work must return without publishing into the retired session.
    std::shared_ptr<DecodedImage> rejected;
    const bool admittedAfterTimeout = session && session->RenderPreview(0u, 192u, rejected, error);
    const auto closeStarted = GetTickCount64();
    session.reset();
    const auto closeElapsed = GetTickCount64() - closeStarted;
    const bool retainedAfterClose = gPdfApartmentOwners.load(std::memory_order_acquire) > ownersBefore;
    auto reopened = PdfDocumentSessionInProcess::Open(path, error);
    const bool reopenOk = reopened && reopened->RenderPreview(0u, 192u, image, error);
    reopened.reset();
    const auto deadline = GetTickCount64() + 7000u;
    while ((gPdfApartmentOwners.load(std::memory_order_acquire) != ownersBefore ||
        GetModuleHandleW(L"Windows.Data.Pdf.dll")) && GetTickCount64() < deadline) Sleep(10u);
    const bool retired = gPdfApartmentOwners.load(std::memory_order_acquire) == ownersBefore &&
        !GetModuleHandleW(L"Windows.Data.Pdf.dll");
    const auto ownersAfter = gPdfApartmentOwners.load(std::memory_order_acquire);
    const bool moduleLoaded = GetModuleHandleW(L"Windows.Data.Pdf.dll") != nullptr;
    SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", nullptr);
    std::wcout << L"PDF pending native completion: timeoutMs=" << elapsed
        << L" closeMs=" << closeElapsed << L" retained=" << retained
        << L" retainedAfterClose=" << retainedAfterClose << L" reopened=" << reopenOk
        << L" retired=" << retired << L" owners=" << ownersBefore << L"->" << ownersAfter
        << L" moduleLoaded=" << moduleLoaded << L"\n";
    return !rendered && !admittedAfterTimeout && !rejected && elapsed >= 2000u &&
        elapsed < 3000u && closeElapsed < 300u && retained && retainedAfterClose && reopenOk && retired;
}

bool TestPdfNativeRetirementBeyondGrace(const std::wstring& path) {
    return TestPdfNativeRetirement(path, 2400u);
}

} // namespace fasticc
