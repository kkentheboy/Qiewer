#include "pdf_document.h"
#include "pdf_session_runtime.h"
#include "pdf_text_search.h"
#include "ipc/pdf_worker_client_win.h"
#include <Windows.h>
#include <TlHelp32.h>
#include <processsnapshot.h>
#include <map>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>
namespace {
std::string BuildPdf(std::uint32_t pageCount, std::uint32_t pageWidth = 240u,
    std::uint32_t pageHeight = 180u) {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>"); objects.emplace_back();
    std::string kids;
    const auto font=std::to_string(3u+2u*pageCount);
    for (std::uint32_t page=0; page<pageCount; ++page) {
        const auto object=3u+2u*page;
        kids+=std::to_string(object)+" 0 R ";
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " +
            std::to_string(pageWidth) + " " + std::to_string(pageHeight) +
            "] /Resources << /Font << /F1 " + font +
            " 0 R >> >> /Contents " + std::to_string(object + 1u) + " 0 R >>");
        const std::string stream="BT /F1 16 Tf 32 100 Td (Facade Page "+std::to_string(page+1u)+") Tj ET\n";
        objects.push_back("<< /Length "+std::to_string(stream.size())+" >>\nstream\n"+stream+"endstream");
    }
    objects[1]="<< /Type /Pages /Kids ["+kids+"] /Count "+std::to_string(pageCount)+" >>";
    objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    std::string pdf = "%PDF-1.4\n"; std::vector<std::size_t> offsets(objects.size() + 1u, 0u);
    for (std::size_t i = 0; i < objects.size(); ++i) { offsets[i + 1u] = pdf.size(); pdf += std::to_string(i + 1u) + " 0 obj\n" + objects[i] + "\nendobj\n"; }
    const std::size_t xref = pdf.size(); pdf += "xref\n0 " + std::to_string(objects.size() + 1u) + "\n0000000000 65535 f \n"; char row[32]{};
    for (std::size_t i = 1; i < offsets.size(); ++i) { sprintf_s(row, "%010llu 00000 n \n", static_cast<unsigned long long>(offsets[i])); pdf += row; }
    pdf += "trailer\n<< /Size " + std::to_string(objects.size() + 1u) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n"; return pdf;
}
bool WriteFixture(const std::filesystem::path& path, std::uint32_t pageCount=1u,
    std::uint32_t pageWidth = 240u, std::uint32_t pageHeight = 180u) {
    const auto bytes = BuildPdf(pageCount, pageWidth, pageHeight);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return out.good();
}
int Fail(const wchar_t* message, const std::wstring& detail = {}) { std::wcerr << L"FAIL: " << message; if (!detail.empty()) std::wcerr << L": " << detail; std::wcerr << L"\n"; return 1; }

std::vector<char> ReadBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::vector<char>(std::istreambuf_iterator<char>(input), {});
}

bool WriteBytes(const std::filesystem::path& path, const std::vector<char>& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return output.good();
}

bool WriteBytesCreateNew(const std::filesystem::path& path, const std::vector<char>& bytes) {
    if (bytes.size() > static_cast<std::size_t>(0xffffffffu)) return false;
    const HANDLE file = CreateFileW(
        path.wstring().c_str(), GENERIC_WRITE, 0u, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0u;
    const DWORD bytesToWrite = static_cast<DWORD>(bytes.size());
    const bool writtenOk = bytesToWrite == 0u ||
        (WriteFile(file, bytes.data(), bytesToWrite, &written, nullptr) &&
            written == bytesToWrite);
    CloseHandle(file);
    return writtenOk;
}

struct CancellationState final {
    std::atomic<bool> cancelled{false};
    std::atomic<std::uint32_t> polls{0u};
};

fasticc::PdfCancellationProbe ProbeCancellingAfter(
    const std::shared_ptr<CancellationState>& state, std::uint32_t threshold) {
    return fasticc::PdfCancellationProbe([state, threshold]() {
        const auto poll = state->polls.fetch_add(1u, std::memory_order_relaxed) + 1u;
        if (poll >= threshold) state->cancelled.store(true, std::memory_order_relaxed);
        return state->cancelled.load(std::memory_order_relaxed);
    });
}

bool HasPdfTemporaryFiles(const std::filesystem::path& directory) {
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        const auto name = entry.path().filename().wstring();
        if (name.find(L".qiewer-pdf-tmp-") != std::wstring::npos ||
            name.find(L".qiewer-pdf-worker-tmp-") != std::wstring::npos ||
            name.find(L".qiewer-pdf-inner-tmp") != std::wstring::npos) return true;
    }
    return false;
}

std::uint32_t CurrentProcessThreadCount() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0u);
    if (snapshot == INVALID_HANDLE_VALUE) return 0u;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    std::uint32_t count = 0u;
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++count;
            entry.dwSize = sizeof(entry);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
}

class ScopedEnvironment final {
public:
    ScopedEnvironment(const wchar_t* name, const wchar_t* value) : name_(name) {
        wchar_t previous[32768]{};
        const DWORD length = GetEnvironmentVariableW(
            name, previous, static_cast<DWORD>(std::size(previous)));
        existed_ = length != 0u && length < std::size(previous);
        if (existed_) previous_ = previous;
        ok_ = SetEnvironmentVariableW(name, value) != FALSE;
    }

    ~ScopedEnvironment() {
        SetEnvironmentVariableW(name_.c_str(), existed_ ? previous_.c_str() : nullptr);
    }

    bool ok() const noexcept { return ok_; }

private:
    std::wstring name_;
    std::wstring previous_;
    bool existed_ = false;
    bool ok_ = false;
};

bool TestPageCacheNavigation(const std::filesystem::path& path) {
    // The in-process rollback uses Windows.Data.Pdf without a backend page
    // cache, so every RenderPreview call below is a real page render.
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER",L"0")) return false;
    std::wstring error;
    auto session=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!session || session->PageCount()<33u) return false;
    const auto pageCount=session->PageCount();
    fasticc::PdfSessionRuntime runtime;
    auto generation=runtime.BeginDocumentOpen(path.wstring(),0u);
    fasticc::PdfDocumentDescriptor document{path.wstring(),std::vector<fasticc::PdfPageDescriptor>(pageCount)};
    for (std::uint32_t page=0; page<pageCount; ++page)
        if (!session->PageDescriptor(page,document.pages[page],error)) return false;
    runtime.CompleteDocumentOpen(session,document,0u);
    std::uint32_t renders=0u, hits=0u;
    const auto navigate=[&](std::uint32_t page, std::uint32_t edge) {
        auto image=runtime.FindPageCache(page);
        if (image && fasticc::PdfSessionRuntime::PageImageMeetsPreview(*image,edge,document.pages[page])) {
            ++hits;
            runtime.CommitCachedPage(page);
        } else {
            ++renders;
            if (!session->RenderPreview(page,edge,image,error,nullptr,true) || !image) return false;
            runtime.CommitPageIndex(page);
            runtime.StorePageCache(page,image,generation);
        }
        return fasticc::PdfSessionRuntime::PageImageMeetsPreview(*image,edge,document.pages[page]);
    };
    for (std::uint32_t page=0; page<=32u; ++page) if (!navigate(page,192u)) return false;
    if (renders!=33u || hits!=0u || runtime.FindPageCache(0u)) return false;
    for (std::uint32_t page=32u; page>0u; --page) if (!navigate(page,192u)) return false;
    if (renders!=33u || hits!=32u) return false;
    if (!navigate(0u,192u) || renders!=34u) return false;
    if (!navigate(16u,384u) || renders!=35u) return false;
    const auto high=runtime.FindPageCache(16u);
    std::shared_ptr<fasticc::DecodedImage> low;
    if (!session->RenderPreview(16u,192u,low,error,nullptr,true) || !low) return false;
    ++renders;
    runtime.StorePageCache(16u,low,generation);
    if (runtime.FindPageCache(16u)!=high || !navigate(16u,384u) || renders!=36u || hits!=33u) return false;
    // A new open of the same path is a new document generation, not a cache hit.
    const auto oldGeneration=generation;
    generation=runtime.BeginDocumentOpen(path.wstring(),0u);
    runtime.CompleteDocumentOpen(session,document,0u);
    runtime.StorePageCache(0u,high,oldGeneration);
    if (runtime.FindPageCache(0u) || !navigate(0u,192u) || renders!=37u || hits!=33u) return false;
    runtime.ExitDocumentSession();
    if (runtime.FindPageCache(0u)) return false;
    std::wcout << L"PASS: " << pageCount << L"-page real PDF, pages 1-33 forward: 33 renders; 33-2 back: 32 cache hits / 0 renders; evicted page: 1 render; quality upgrade/downgrade and reopen: total " << renders << L" renders / " << hits << L" hits\n";
    return true;
}

bool TestPdfShortReturnReuse(const std::filesystem::path& fixtureA, const std::filesystem::path& fixtureB) {
    for (int useWorker : {0, 1}) {
        if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", useWorker ? nullptr : L"0")) return false;

        fasticc::FileIdentityRecord idA = fasticc::QueryFileIdentity(fixtureA.wstring());
        if (!idA.valid) return false;

        std::wstring error;
        std::uint32_t openCountA = 0u, renderCountA = 0u;

        fasticc::PdfSessionRuntime runtime;

        // 1. Open PDF A at page 17, non-default zoom/pan
        auto genA = runtime.BeginDocumentOpen(fixtureA.wstring(), 17u);
        auto sessionA = fasticc::PdfDocumentSession::Open(fixtureA.wstring(), error);
        if (!sessionA || sessionA->PageCount() <= 17u) return false;
        ++openCountA;

        fasticc::PdfDocumentDescriptor docA{fixtureA.wstring(), std::vector<fasticc::PdfPageDescriptor>(sessionA->PageCount())};
        for (std::uint32_t p = 0; p < sessionA->PageCount(); ++p) {
            if (!sessionA->PageDescriptor(p, docA.pages[p], error)) return false;
        }
        runtime.CompleteDocumentOpen(sessionA, docA, 17u, idA);
        runtime.SetFit(false);
        runtime.SetZoom(2.25f);

        // Render page 17
        std::shared_ptr<fasticc::DecodedImage> img17;
        if (!sessionA->RenderPreview(17u, 192u, img17, error, nullptr, true) || !img17) return false;
        ++renderCountA;
        runtime.StorePageCache(17u, img17, genA);

        // 2. Navigate away from PDF A -> saves inactive record with identity and pan
        runtime.ExitDocumentSession(true, &idA, 120.0f, -60.0f);
        sessionA.reset();
        if (runtime.DocumentActive() || runtime.Session()) return false;
        if (runtime.InactiveRecordCount() != 1u) return false;

        // 3. Open PDF B
        auto genB = runtime.BeginDocumentOpen(fixtureB.wstring(), 0u);
        auto sessionB = fasticc::PdfDocumentSession::Open(fixtureB.wstring(), error);
        if (!sessionB) return false;
        fasticc::PdfDocumentDescriptor docB{fixtureB.wstring(), std::vector<fasticc::PdfPageDescriptor>(sessionB->PageCount())};
        runtime.CompleteDocumentOpen(sessionB, docB, 0u, fasticc::QueryFileIdentity(fixtureB.wstring()));
        std::shared_ptr<fasticc::DecodedImage> imgB0;
        if (!sessionB->RenderPreview(0u, 192u, imgB0, error, nullptr, true) || !imgB0) return false;
        runtime.StorePageCache(0u, imgB0, genB);
        runtime.ExitDocumentSession(false);
        sessionB.reset();

        // 4. Return to PDF A!
        auto peeked = runtime.PeekInactiveRecord(fixtureA.wstring(), idA);
        if (!peeked.has_value()) {
            std::wcerr << L"DEBUG: peeked is nullopt! idA.valid=" << idA.valid
                       << L" idA.key=" << idA.logicalPathKey.Value()
                       << L" resolveKey=" << fasticc::PdfSessionRuntime::ResolvePathKey(fixtureA.wstring()).Value() << L"\n";
        }
        if (!peeked.has_value() || peeked->pageIndex != 17u) return false;

        // Backend re-opens PDF A
        auto sessionA2 = fasticc::PdfDocumentSession::Open(fixtureA.wstring(), error);
        if (!sessionA2) return false;
        ++openCountA;

        auto candIt = peeked->pages.find(17u);
        if (candIt == peeked->pages.end() || !candIt->second.image) return false;

        std::shared_ptr<fasticc::DecodedImage> reusedImage;
        if (fasticc::PdfSessionRuntime::PageImageMeetsPreview(*candIt->second.image, 192u, docA.pages[17u])) {
            reusedImage = candIt->second.image;
            // SKIPPED RenderPreview! renderCountA does not increase!
        } else {
            if (!sessionA2->RenderPreview(17u, 192u, reusedImage, error, nullptr, true)) return false;
            ++renderCountA;
        }

        if (renderCountA != 1u || openCountA != 2u) return false;

        runtime.BeginDocumentOpen(fixtureA.wstring(), 17u);
        runtime.CompleteDocumentOpen(sessionA2, docA, 17u, idA);

        std::uint32_t rPage = 0u; float rZoom = 1.0f; bool rFit = true; float rPanX = 0.0f, rPanY = 0.0f;
        if (!runtime.RestoreInactiveDocument(fixtureA.wstring(), idA, sessionA2->PageCount(),
            rPage, rZoom, rFit, rPanX, rPanY)) return false;

        if (rPage != 17u || rZoom != 2.25f || rFit != false || rPanX != 120.0f || rPanY != -60.0f) return false;
        if (runtime.FindPageCache(17u) != img17) return false;
        if (runtime.FindPageCache(0u)) return false;

        runtime.ExitDocumentSession(false);
    }
    std::wcout << L"PASS: B5 short-return page/view/CPU reuse verified (open count increased, render count stayed 1)\n";
    return true;
}

bool TestFreshWorkerOpenAndLateRelease(const std::filesystem::path& path) {
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER",nullptr) || !WriteFixture(path,25u)) return false;
    std::wstring error;
    auto old=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!old || old->PageCount()!=25u) return false;
    // An explicit open of the same path must obtain fresh backend metadata.
    // Resetting the prior backend releases its handle before replacing the fixture.
    auto other=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!other || other->PageCount()!=25u) return false;
    other.reset();
    const auto before=fasticc::QueryFileIdentity(path.wstring());
    const auto replacement=path.wstring()+L".replacement";
    if (!WriteFixture(replacement,5u) || !MoveFileExW(replacement.c_str(),path.c_str(),
        MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return false;
    const auto after=fasticc::QueryFileIdentity(path.wstring());
    if (fasticc::SameFileIdentity(before,after)) return false;
    auto fresh=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!fresh || fresh->PageCount()!=5u) return false;
    old.reset(); // Releasing an older wrapper cannot close the fresh document's transport.
    std::atomic<bool> cancelledOpen{true};
    std::uint32_t cancelledPageCount=0u;
    if (fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Open(
        path.wstring(),cancelledPageCount,error,&cancelledOpen) !=
        fasticc::ipc::pdfworker::CallStatus::Cancelled) return false;
    // C5: Verify PdfCancellationProbe directly cancels Open and RenderPreview without mirror thread.
    fasticc::PdfCancellationProbe cancellingProbe([]() { return true; });
    std::uint32_t probeCancelledPageCount = 0u;
    if (fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Open(
        path.wstring(), probeCancelledPageCount, error, cancellingProbe) !=
        fasticc::ipc::pdfworker::CallStatus::Cancelled) return false;
    std::shared_ptr<fasticc::DecodedImage> cancelledProbeImage;
    std::wstring probeError;
    if (fresh->RenderPreview(0u, 192u, cancelledProbeImage, probeError, cancellingProbe, true)) return false;
    std::shared_ptr<fasticc::DecodedImage> image;
    if (!fresh->RenderPreview(4u,192u,image,error,nullptr,true) || !image) return false;
    if (!fasticc::ipc::pdfworker::PdfWorkerClient::Shared().CrashProbeForTest(error)) return false;
    if (!fresh->RenderPreview(4u,192u,image,error,nullptr,true) || !image) return false;
    fresh.reset();
    if (!WriteFixture(replacement,3u) || !MoveFileExW(replacement.c_str(),path.c_str(),
        MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return false;
    fresh=fasticc::PdfDocumentSession::Open(path.wstring(),error);
    if (!fresh || fresh->PageCount()!=3u) return false;
    std::wcout << L"PASS: same-path worker reopen sees replaced PDF; final release frees file; late old release preserves current session\n";
    return true;
}

bool TestWorkerLeaseInterleave(
    const std::filesystem::path& pathA, const std::filesystem::path& pathB) {
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", nullptr) ||
        !WriteFixture(pathA, 3u) || !WriteFixture(pathB, 2u)) return false;

    auto& client = fasticc::ipc::pdfworker::PdfWorkerClient::Shared();
    client.Shutdown();
    std::wstring error;
    auto sessionA = fasticc::PdfDocumentSession::Open(pathA.wstring(), error);
    if (!sessionA || sessionA->PageCount() != 3u) return false;
    const auto pidA = client.WorkerProcessIdForTest();
    if (pidA == 0u) return false;

    // A stays alive while B explicitly opens a different document.  The
    // explicit open is allowed to replace execution-local backend state, but
    // B's later release must not retire A's transport lease.
    auto sessionB = fasticc::PdfDocumentSession::Open(pathB.wstring(), error);
    if (!sessionB || sessionB->PageCount() != 2u) return false;
    const auto pidB = client.WorkerProcessIdForTest();
    if (pidB == 0u) return false;

    std::shared_ptr<fasticc::DecodedImage> imageB;
    if (!sessionB->RenderPreview(0u, 192u, imageB, error, nullptr, true) || !imageB) return false;
    std::vector<std::wstring> textB;
    if (client.ExtractTextPages(pathB.wstring(), textB, error, nullptr, 1u) !=
            fasticc::ipc::pdfworker::CallStatus::Success || textB.empty()) return false;

    sessionB.reset();
    if (client.WorkerProcessIdForTest() != pidB) return false;

    // A's request switches the worker backend back to A while the same
    // process/transport remains leased by the surviving wrapper.
    std::shared_ptr<fasticc::DecodedImage> imageA;
    if (!sessionA->RenderPreview(0u, 192u, imageA, error, nullptr, true) || !imageA) return false;
    std::vector<std::wstring> textA;
    if (client.ExtractTextPages(pathA.wstring(), textA, error, nullptr, 1u) !=
            fasticc::ipc::pdfworker::CallStatus::Success || textA.empty()) return false;
    if (client.WorkerProcessIdForTest() != pidB) return false;

    sessionA.reset();
    const bool retired = client.WorkerProcessIdForTest() == 0u;
    client.Shutdown();
    if (retired) {
        std::wcout << L"PASS: PDF A/B lease interleave preserves A and retires worker after final release\n";
    }
    return retired;
}

using PdfHandleSnapshot = std::map<std::uintptr_t, std::wstring>;

bool CapturePdfHandleSnapshot(HANDLE process, PdfHandleSnapshot& handles) {
    HPSS snapshot = nullptr;
    const DWORD captured = PssCaptureSnapshot(process,
        PSS_CAPTURE_HANDLES | PSS_CAPTURE_HANDLE_NAME_INFORMATION |
        PSS_CREATE_USE_VM_ALLOCATIONS, 0u, &snapshot);
    if (captured != ERROR_SUCCESS) {
        std::wcout << L"PDF handle snapshot capture error=" << captured << L"\n";
        return false;
    }
    HPSSWALK marker = nullptr;
    DWORD status = PssWalkMarkerCreate(nullptr, &marker);
    if (status == ERROR_SUCCESS) {
        PSS_HANDLE_ENTRY entry{};
        while ((status = PssWalkSnapshot(snapshot, PSS_WALK_HANDLES, marker,
                &entry, sizeof(entry))) == ERROR_SUCCESS) {
            std::wstring type = entry.TypeName ? std::wstring(entry.TypeName,
                entry.TypeNameLength / sizeof(wchar_t)) : L"<unknown>";
            while (!type.empty() && type.back() == L'\0') type.pop_back();
            handles.emplace(reinterpret_cast<std::uintptr_t>(entry.Handle), std::move(type));
        }
        PssWalkMarkerFree(marker);
    }
    const DWORD freed = PssFreeSnapshot(GetCurrentProcess(), snapshot);
    if (status != ERROR_NO_MORE_ITEMS || freed != ERROR_SUCCESS) {
        std::wcout << L"PDF handle snapshot walk/free error=" << status << L"/" << freed << L"\n";
        return false;
    }
    return true;
}

void PrintPdfHandleDelta(const wchar_t* label, const PdfHandleSnapshot& before,
    const PdfHandleSnapshot& after) {
    std::map<std::wstring, long> counts;
    for (const auto& [handle, type] : before) { (void)handle; --counts[type]; }
    for (const auto& [handle, type] : after) { (void)handle; ++counts[type]; }
    std::wcout << L"PDF handle type delta (" << label << L"):";
    for (const auto& [type, count] : counts) {
        if (count != 0) std::wcout << L" " << type << L"=" << count;
    }
    std::wcout << L"\n";
    for (const auto& [handle, type] : after) {
        const auto old = before.find(handle);
        if (old == before.end() || old->second != type)
            std::wcout << L"  added handle=" << handle << L" type=" << type << L"\n";
    }
}

bool TestWorkerSharedResourceChurn(const std::filesystem::path& path,
    bool diagnose = false, bool injectMappingLeak = false, bool* exceededAllowance = nullptr) {
    using fasticc::ipc::pdfworker::CallStatus;
    if (exceededAllowance) *exceededAllowance = false;
    auto& client = fasticc::ipc::pdfworker::PdfWorkerClient::Shared();
    client.Shutdown();
    std::wstring error;
    std::uint32_t pageCount = 0u;
    if (client.Open(path.wstring(), pageCount, error, nullptr, 1u) != CallStatus::Success ||
        pageCount == 0u) return false;
    const HANDLE worker = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ |
        PROCESS_DUP_HANDLE, FALSE, client.WorkerProcessIdForTest());
    if (!worker) return false;
    // The measured loop visits pages 0..100 (modulo pageCount). Warm that
    // exact bounded page set, not only page zero, before sampling its initial
    // count. Cold diagnostics identified retained Timer/Semaphore pairs with
    // no File/Section growth; those are not per-request mapping leases.
    // The original 100 measured cycles and +2 allowance below stay unchanged.
    if (!diagnose) {
        const auto warmPages = std::min(pageCount, 101u);
        std::vector<std::wstring> warmText;
        for (std::uint32_t page = 0u; page < warmPages; ++page) {
            std::shared_ptr<fasticc::DecodedImage> warmImage;
            if (client.RenderPreview(path.wstring(), page, 192u, warmImage, error, nullptr, 1u) !=
                    CallStatus::Success || !warmImage) {
                CloseHandle(worker);
                client.Shutdown();
                return false;
            }
        }
        if (client.ExtractTextPages(path.wstring(), warmText, error, nullptr, 1u) !=
                CallStatus::Success || warmText.size() != pageCount) {
            CloseHandle(worker);
            client.Shutdown();
            return false;
        }
        std::wcout << L"PDF resource churn warmed pages=" << warmPages << L"\n";
    }
    std::vector<fasticc::ipc::UniqueWinHandle> injectedMappings;
    DWORD firstHostHandles = 0u;
    DWORD firstWorkerHandles = 0u;
    DWORD lastHostHandles = 0u;
    DWORD lastWorkerHandles = 0u;
    bool passed = true;
    PdfHandleSnapshot firstHostSnapshot, firstWorkerSnapshot;
    for (unsigned int cycle = 0u; cycle <= 100u; ++cycle) {
        // Cycle zero samples the already warmed paths. Every following
        // request creates and releases both image and text mapping leases.
        if (injectMappingLeak && cycle > 0u && cycle <= 3u) {
            injectedMappings.emplace_back(CreateFileMappingW(INVALID_HANDLE_VALUE,
                nullptr, PAGE_READWRITE, 0u, 4096u, nullptr));
            if (!injectedMappings.back()) { passed = false; break; }
        }
        std::shared_ptr<fasticc::DecodedImage> image;
        std::vector<std::wstring> pages;
        if (client.RenderPreview(path.wstring(), cycle % pageCount, 192u,
                image, error, nullptr, 1u) != CallStatus::Success || !image ||
            client.ExtractTextPages(path.wstring(), pages, error, nullptr, 1u) !=
                CallStatus::Success || pages.size() != pageCount ||
            !GetProcessHandleCount(GetCurrentProcess(), &lastHostHandles) ||
            !GetProcessHandleCount(worker, &lastWorkerHandles)) {
            passed = false;
            break;
        }
        if (cycle == 0u) {
            firstHostHandles = lastHostHandles;
            firstWorkerHandles = lastWorkerHandles;
            if (!CapturePdfHandleSnapshot(GetCurrentProcess(), firstHostSnapshot) ||
                !CapturePdfHandleSnapshot(worker, firstWorkerSnapshot)) {
                passed = false;
                break;
            }
        } else if (lastHostHandles > firstHostHandles + 2u ||
                   lastWorkerHandles > firstWorkerHandles + 2u) {
            if (exceededAllowance) *exceededAllowance = true;
            std::wcout << L"FAIL: PDF resource churn exceeded handle allowance at cycle "
                << cycle << L"\n";
            PdfHandleSnapshot hostSnapshot, workerSnapshot;
            if (CapturePdfHandleSnapshot(GetCurrentProcess(), hostSnapshot))
                PrintPdfHandleDelta(L"host", firstHostSnapshot, hostSnapshot);
            if (CapturePdfHandleSnapshot(worker, workerSnapshot))
                PrintPdfHandleDelta(L"worker", firstWorkerSnapshot, workerSnapshot);
            passed = false;
            if (!diagnose) break;
        }
        if (diagnose && cycle % 25u == 0u) {
            std::wcout << L"PDF churn diagnostic cycle=" << cycle
                << L" host=" << lastHostHandles << L" worker=" << lastWorkerHandles << L"\n";
        }
    }
    CloseHandle(worker);
    client.Shutdown();
    std::wcout << (passed ? L"PASS" : L"FAIL")
        << L": PDF 100 image/text resource cycles; host handles="
        << firstHostHandles << L"->" << lastHostHandles << L", worker handles="
        << firstWorkerHandles << L"->" << lastWorkerHandles << L"\n";
    return passed;
}

bool TestWorkerUnadoptedResourceCancellation(const std::filesystem::path& path) {
    using fasticc::ipc::pdfworker::CallStatus;
    auto& client = fasticc::ipc::pdfworker::PdfWorkerClient::Shared();
    client.Shutdown();
    ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    const auto eventName = L"Local\\QiewerPdfResourceOwned_" +
        std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
    ScopedEnvironment eventEnvironment(
        L"QIEWER_PDF_TEST_RESOURCE_OWNED_EVENT", eventName.c_str());
    fasticc::ipc::UniqueWinHandle resourceOwned(
        CreateEventW(nullptr, TRUE, FALSE, eventName.c_str()));
    if (!controlled.ok() || !eventEnvironment.ok() || !resourceOwned) return false;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    DWORD initialHandles = 0u;
    DWORD finalHandles = 0u;
    if (!GetProcessHandleCount(GetCurrentProcess(), &initialHandles)) return false;
    for (unsigned int cycle = 0u; cycle < 100u; ++cycle) {
        std::wstring error;
        std::uint32_t pageCount = 0u;
        std::shared_ptr<fasticc::DecodedImage> image;
        const auto transfersBeforeWarm = client.ResourceTransferAttemptsForTest();
        if (client.Open(path.wstring(), pageCount, error, nullptr, 1u) != CallStatus::Success ||
            client.RenderPreview(path.wstring(), 0u, 192u, image, error, nullptr, 1u) !=
                CallStatus::Success) return false;
        if (client.ResourceTransferAttemptsForTest() <= transfersBeforeWarm) {
            std::wcerr << L"FAIL: successful PDF warm render did not exercise transfer observation\n";
            return false;
        }
        image.reset();
        DWORD hostHandles = 0u;
        DWORD probeHostHandles = 0u;
        bool observedResource = false;
        bool hostStayedBounded = true;
        bool probeMeasured = false;
        fasticc::ipc::UniqueWinHandle callerEvent;
        const auto transfersBefore = client.ResourceTransferAttemptsForTest();
        const bool measured = ResetEvent(resourceOwned.Get()) &&
            GetProcessHandleCount(GetCurrentProcess(), &hostHandles);
        // The worker signals only after inserting its mapping lease. The
        // ordinary read probe runs again between SurfaceReady's header and
        // payload, so cancellation precedes host adoption without a delay.
        const fasticc::PdfCancellationProbe probe([&]() {
            if (WaitForSingleObject(resourceOwned.Get(), 0u) != WAIT_OBJECT_0) return false;
            DWORD currentHost = 0u;
            observedResource = true;
            // A caller-owned handle is legal inside a cancellation probe.
            // Cycle zero deterministically exercises why process-wide growth
            // cannot identify a PDF resource transfer. Keep the real transfer
            // assertion below, and retain the final process leak allowance.
            if (cycle == 0u && !callerEvent)
                callerEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            probeMeasured = GetProcessHandleCount(GetCurrentProcess(), &currentHost) != FALSE;
            probeHostHandles = currentHost;
            hostStayedBounded = probeMeasured && currentHost <= hostHandles;
            return true;
        });
        const auto status = measured ? client.RenderPreview(path.wstring(), 0u,
            192u, image, error, probe, 1u) : CallStatus::OperationFailed;
        // Read after RenderPreview releases ioMutex_, never from its probe.
        const auto transfersAfter = client.ResourceTransferAttemptsForTest();
        const bool callerEventCreated = cycle != 0u || static_cast<bool>(callerEvent);
        callerEvent.Reset();
        client.Shutdown();
        const bool finalMeasured = GetProcessHandleCount(GetCurrentProcess(), &finalHandles) != FALSE;
        if (!measured || status != CallStatus::Cancelled || image ||
            !observedResource || !probeMeasured || !callerEventCreated ||
            transfersAfter != transfersBefore || !finalMeasured ||
            finalHandles > initialHandles + 2u) {
            std::wcerr << L"Unadopted cancellation cycle=" << cycle
                << L" status=" << static_cast<int>(status)
                << L" resource=" << observedResource
                << L" hostBounded=" << hostStayedBounded
                << L" host=" << hostHandles << L"->" << probeHostHandles
                << L" transfers=" << transfersBefore << L"->" << transfersAfter
                << L" final=" << initialHandles << L"->" << finalHandles << L"\n";
            return false;
        }
        if (cycle == 0u) {
            std::wcout << L"PASS: caller-owned event during cancellation; host="
                << hostHandles << L"->" << probeHostHandles
                << L", PDF transfer attempts=" << transfersBefore << L"->" << transfersAfter
                << L", original process leak allowance retained\n";
        }
    }
    std::wcout << L"PASS: PDF 100 cancellations with a worker-owned unadopted mapping; host handles="
        << initialHandles << L"->" << finalHandles << L"\n";
    return true;
#else
    // A production worker must ignore the event injection. Exercise real
    // transfers, cancellation and retirement while the event remains unsignaled.
    DWORD initialHandles = 0u, finalHandles = 0u;
    if (!GetProcessHandleCount(GetCurrentProcess(), &initialHandles)) return false;
    for (unsigned int cycle = 0u; cycle < 100u; ++cycle) {
        std::wstring error;
        std::uint32_t pageCount = 0u;
        std::shared_ptr<fasticc::DecodedImage> image;
        const auto transfersBefore = client.ResourceTransferAttemptsForTest();
        if (client.Open(path.wstring(), pageCount, error, nullptr, 1u) != CallStatus::Success ||
            client.RenderPreview(path.wstring(), 0u, 192u, image, error, nullptr, 1u) != CallStatus::Success ||
            !image || client.ResourceTransferAttemptsForTest() <= transfersBefore ||
            WaitForSingleObject(resourceOwned.Get(), 0u) != WAIT_TIMEOUT) return false;
        image.reset();
        const auto transfersAfterRender = client.ResourceTransferAttemptsForTest();
        std::atomic<unsigned int> polls{0u};
        const fasticc::PdfCancellationProbe probe([&]() {
            return polls.fetch_add(1u, std::memory_order_relaxed) >= 2u;
        });
        const auto status = client.RenderPreview(path.wstring(), 0u, 192u, image, error, probe, 1u);
        if (status != CallStatus::Cancelled || image || polls.load() < 3u ||
            client.ResourceTransferAttemptsForTest() != transfersAfterRender ||
            WaitForSingleObject(resourceOwned.Get(), 0u) != WAIT_TIMEOUT) return false;
        client.Shutdown();
        if (!GetProcessHandleCount(GetCurrentProcess(), &finalHandles) ||
            finalHandles > initialHandles + 2u) return false;
    }
    std::wcout << L"PASS: production PDF ignored event injection; 100 real transfers/cancellations retired\n";
    return true;
#endif
}

bool TestPdfCancellationLifecycle(
    const std::filesystem::path& path, const std::filesystem::path& artifacts, bool useWorker) {
    const auto fail = [useWorker](const wchar_t* stage) {
        std::wcerr << L"FAIL: PDF " << (useWorker ? L"worker" : L"in-process")
            << L" lifecycle stage=" << stage << L"\n";
        return false;
    };
    const auto runArtifacts = artifacts /
        (useWorker ? L"pdf_lifecycle_worker_run" : L"pdf_lifecycle_inproc_run") /
        (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::error_code runArtifactsError;
    std::filesystem::create_directories(runArtifacts, runArtifactsError);
    if (runArtifactsError) return fail(L"create-run-artifacts");
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", useWorker ? nullptr : L"0"))
        return fail(L"set-backend");
    const std::uint32_t threadsBefore = CurrentProcessThreadCount();
    std::wstring error;
    auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
    if (!session || session->PageCount() < 32u) return fail(L"open-session");

    // Every export identity output is an out-parameter.  A caller that reuses
    // its record must not retain a prior object after pre-admission cancel.
    const auto preCancelledOutput = runArtifacts /
        (useWorker ? L"pdf_lifecycle_worker_pre_cancelled.png" :
            L"pdf_lifecycle_inproc_pre_cancelled.png");
    fasticc::FileIdentityRecord preCancelledIdentity{};
    preCancelledIdentity.valid = true;
    preCancelledIdentity.hasStableFileId = true;
    preCancelledIdentity.fileIndex = 0x12345678u;
    std::wstring preCancelledError;
    if (session->RenderPng(
            0u, preCancelledOutput.wstring(), 96u, preCancelledError,
            fasticc::PdfCancellationProbe([]() { return true; }),
            &preCancelledIdentity) || preCancelledIdentity.valid ||
        std::filesystem::exists(preCancelledOutput)) {
        return fail(L"pre-cancel-identity");
    }

    // This is the real thumbnail-wall batch surface.  The owning probe is
    // deliberately allowed to cancel after several transport/queue polls so
    // at least one request is admitted before the batch retires.
    std::vector<std::uint32_t> pages;
    for (std::uint32_t page = 0u; page < std::min<std::uint32_t>(96u, session->PageCount()); ++page)
        pages.push_back(page);
    auto thumbnailState = std::make_shared<CancellationState>();
    std::vector<std::pair<std::uint32_t, std::shared_ptr<fasticc::DecodedImage>>> thumbnails;
    const auto thumbnailStarted = std::chrono::steady_clock::now();
    const bool thumbnailOk = session->RenderPreviewBatch(
        pages, 1024u, thumbnails, nullptr, error,
        ProbeCancellingAfter(thumbnailState, 8u));
    const auto thumbnailElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - thumbnailStarted).count();
    if (thumbnailOk || !thumbnailState->cancelled.load(std::memory_order_relaxed) ||
        thumbnailState->polls.load(std::memory_order_relaxed) == 0u || thumbnailElapsed > 10000) {
        return fail(L"thumbnail-cancel");
    }

    // The single-page preview is the production PDF/OCR image input.  An
    // already-cancelled owning probe must return promptly and without pixels.
    std::shared_ptr<fasticc::DecodedImage> cancelledOcrImage;
    const auto ocrStarted = std::chrono::steady_clock::now();
    const bool ocrOk = session->RenderPreview(
        0u, 2048u, cancelledOcrImage, error,
        fasticc::PdfCancellationProbe([]() { return true; }), true);
    const auto ocrElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - ocrStarted).count();
    if (ocrOk || cancelledOcrImage || ocrElapsed > 2000) return fail(L"ocr-cancel");

    // Hold a real export callback while pre-cancelled preview/export callers
    // must be rejected before admission, without waiting for the busy owner.
    const auto firstOutput = runArtifacts / (useWorker ? L"pdf_lifecycle_worker_first.png" : L"pdf_lifecycle_inproc_first.png");
    const auto secondOutput = runArtifacts / (useWorker ? L"pdf_lifecycle_worker_existing.png" : L"pdf_lifecycle_inproc_existing.png");
    const std::vector<char> sentinel{'Q', 'I', 'E', 'W', 'E', 'R', '-', 'F', 'I', 'N', 'A', 'L'};
    if (!WriteBytes(secondOutput, sentinel)) return fail(L"write-sentinel");

    std::atomic<bool> firstProgress{false};
    std::atomic<bool> firstDone{false};
    std::atomic<bool> releaseFirst{false};
    bool firstWaitExpired = false;
    bool firstOk = false;
    std::wstring firstError;
    std::thread first([&]() {
        const std::vector<std::pair<std::uint32_t, std::wstring>> request{
            {0u, firstOutput.wstring()}};
        firstOk = session->RenderPagesPng(
            request, 96u, firstError, fasticc::PdfCancellationProbe{},
            [&](std::size_t done, std::size_t) {
                if (done == 1u) {
                    firstProgress.store(true, std::memory_order_release);
                    // Keep the owner occupied until the pre-cancelled callers return.
                    // The deadline makes the old enqueue-before-probe race fail
                    // deterministically instead of hanging the test on a busy owner.
                    const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::seconds(5);
                    while (!releaseFirst.load(std::memory_order_acquire) &&
                        std::chrono::steady_clock::now() < deadline) Sleep(1u);
                    firstWaitExpired = !releaseFirst.load(std::memory_order_acquire);
                }
            });
        firstDone.store(true, std::memory_order_release);
    });
    for (unsigned wait = 0u; wait != 2500u &&
        !firstProgress.load(std::memory_order_acquire) &&
        !firstDone.load(std::memory_order_acquire); ++wait) Sleep(2u);
    if (!firstProgress.load(std::memory_order_acquire)) {
        releaseFirst.store(true, std::memory_order_release);
        if (first.joinable()) first.join();
        return fail(L"first-export");
    }

    std::shared_ptr<fasticc::DecodedImage> busyOcrImage;
    std::wstring busyOcrError;
    const auto busyOcrStarted = std::chrono::steady_clock::now();
    const bool busyOcrOk = session->RenderPreview(0u, 2048u, busyOcrImage,
        busyOcrError, fasticc::PdfCancellationProbe([]() { return true; }), true);
    const auto busyOcrElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - busyOcrStarted).count();

    std::wstring queuedError;
    const auto queuedStarted = std::chrono::steady_clock::now();
    const bool queuedOk = session->RenderPng(
        0u, secondOutput.wstring(), 96u, queuedError,
        fasticc::PdfCancellationProbe([]() { return true; }));
    const auto queuedElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - queuedStarted).count();
    const auto afterQueued = ReadBytes(secondOutput);
    releaseFirst.store(true, std::memory_order_release);
    if (first.joinable()) first.join();
    if (busyOcrOk || busyOcrImage || busyOcrElapsed > 2000 || firstWaitExpired) {
        std::wcerr << L"DEBUG: pre-cancelled preview requestOk=" << busyOcrOk
            << L" image=" << static_cast<bool>(busyOcrImage)
            << L" elapsedMs=" << busyOcrElapsed
            << L" ownerWaitExpired=" << firstWaitExpired << L"\n";
        return fail(L"pre-cancelled-preview-admission");
    }
    if (queuedOk || afterQueued != sentinel || queuedElapsed > 5000 || !firstOk ||
        ReadBytes(firstOutput).empty()) return fail(L"queued-export-cancel");

#if defined(QIEWER_ENABLE_TEST_HOOKS)
    // Exercise cancellation after the request-owned writer has successfully
    // created and written its first block.  The event is an opt-in test hook;
    // ordinary runtime never reads it.  Both backends must leave the final
    // sentinel untouched; only the in-process backend can prove and remove
    // its stage after cancellation.  A terminated worker stage is retained
    // because the host has no creator identity to authorize deletion.
    const auto writeCancelOutput = runArtifacts / (useWorker ?
        L"pdf_lifecycle_worker_write_cancel.png" :
        L"pdf_lifecycle_inproc_write_cancel.png");
    if (!WriteBytes(writeCancelOutput, sentinel)) return fail(L"write-cancel-sentinel");
    const std::wstring writeEventName = L"Local\\QiewerPdfWriteStarted-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64());
    HANDLE writeEvent = CreateEventW(nullptr, TRUE, FALSE, writeEventName.c_str());
    if (!writeEvent) return fail(L"create-write-event");
    bool writeLifecycleOk = true;
    std::chrono::steady_clock::time_point writeCancelStarted{};
    long long writeCancelElapsed = 0;
    {
        ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironment eventName(L"QIEWER_PDF_TEST_WRITE_STARTED_EVENT", writeEventName.c_str());
        ScopedEnvironment hold(L"QIEWER_PDF_TEST_WRITE_HOLD_MS", L"400");
        if (!controlled.ok() || !eventName.ok() || !hold.ok()) {
            writeLifecycleOk = false;
        }
        // The worker process inherits its controlled hooks at launch. Reopen
        // this session after setting the event environment so the writer hook
        // is present in the actual backend process as well as in-process.
        if (writeLifecycleOk) {
            session.reset();
            if (useWorker) fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
            session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
            if (!session) {
                std::wcerr << L"DEBUG: PDF " << (useWorker ? L"worker" : L"in-process")
                    << L" writer reopen failed: " << error << L"\n";
                writeLifecycleOk = false;
            }
        }
        auto writeCancelState = std::make_shared<CancellationState>();
        bool writeCancelOk = false;
        std::wstring writeCancelError;
        if (writeLifecycleOk) {
            std::thread writer([&]() {
                writeCancelOk = session->RenderPng(
                    0u, writeCancelOutput.wstring(), 96u, writeCancelError,
                    fasticc::PdfCancellationProbe([writeCancelState]() {
                        return writeCancelState->cancelled.load(std::memory_order_acquire);
                    }));
            });
            const DWORD signalled = WaitForSingleObject(writeEvent, 5000u);
            if (signalled != WAIT_OBJECT_0) {
                writeLifecycleOk = false;
                writeCancelState->cancelled.store(true, std::memory_order_release);
            } else {
                writeCancelStarted = std::chrono::steady_clock::now();
                writeCancelState->cancelled.store(true, std::memory_order_release);
            }
            if (writer.joinable()) writer.join();
            if (signalled == WAIT_OBJECT_0) {
                writeCancelElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - writeCancelStarted).count();
            }
            const bool temporaryPresent = HasPdfTemporaryFiles(runArtifacts);
            // In-process owns the creator handle and can remove its stage.  A
            // terminated worker cannot prove the stage identity to the host;
            // retaining that unknown object is the safe result.
            if (writeCancelOk || ReadBytes(writeCancelOutput) != sentinel ||
                writeCancelElapsed > 5000 ||
                (!useWorker && temporaryPresent) || (useWorker && !temporaryPresent) ||
                (useWorker && writeCancelError.find(
                    L"本页提交结果未确认，请检查最终路径：") == std::wstring::npos)) {
                std::wcerr << L"DEBUG: PDF " << (useWorker ? L"worker" : L"in-process")
                    << L" writer signalled=" << (signalled == WAIT_OBJECT_0 ? 1 : 0)
                    << L" requestOk=" << (writeCancelOk ? 1 : 0)
                    << L" finalBytes=" << ReadBytes(writeCancelOutput).size()
                    << L" cancelMs=" << writeCancelElapsed
                    << L" temp=" << (temporaryPresent ? 1 : 0)
                    << L" error=" << writeCancelError << L"\n";
                writeLifecycleOk = false;
            }
        }
    }
    CloseHandle(writeEvent);
    if (!writeLifecycleOk) return fail(L"write-phase-cancel");
#else
    // Cancel a real export through its owning probe without a test hold.
    const auto cancelledTarget = runArtifacts / (useWorker ?
        L"pdf_lifecycle_worker_cancelled.png" : L"pdf_lifecycle_inproc_cancelled.png");
    auto cancelState = std::make_shared<CancellationState>();
    std::wstring cancelError;
    if (session->RenderPng(0u, cancelledTarget.wstring(), 96u, cancelError,
            ProbeCancellingAfter(cancelState, 2u)) ||
        !cancelState->cancelled.load(std::memory_order_relaxed) ||
        std::filesystem::exists(cancelledTarget)) return fail(L"production-write-cancel");
    const long long writeCancelElapsed = 0;
#endif

    // A later request cannot replace an existing final path.  The foreign
    // sentinel remains byte-for-byte intact; a fresh no-name target still
    // publishes successfully through the same backend.
    std::wstring conflictError;
    fasticc::FileIdentityRecord conflictIdentity{};
    conflictIdentity.valid = true;
    conflictIdentity.hasStableFileId = true;
    conflictIdentity.fileIndex = 0x87654321u;
    if (session->RenderPng(0u, secondOutput.wstring(), 96u, conflictError,
        fasticc::PdfCancellationProbe{}, &conflictIdentity) ||
        conflictIdentity.valid || ReadBytes(secondOutput) != sentinel ||
        (!useWorker && HasPdfTemporaryFiles(runArtifacts)))
        return fail(L"no-overwrite-conflict");
    const auto freshOutput = runArtifacts / (useWorker ?
        L"pdf_lifecycle_worker_fresh.png" : L"pdf_lifecycle_inproc_fresh.png");
    std::wstring freshError;
    if (!session->RenderPng(0u, freshOutput.wstring(), 96u, freshError,
        fasticc::PdfCancellationProbe{}) || ReadBytes(freshOutput).size() < 8u)
        return fail(L"fresh-output-after-conflict");
    const auto identityOutput = runArtifacts /
        (useWorker ? L"pdf_lifecycle_worker_identity.png" : L"pdf_lifecycle_inproc_identity.png");
    fasticc::FileIdentityRecord committedIdentity{};
    std::wstring identityError;
    if (!session->RenderPng(0u, identityOutput.wstring(), 96u, identityError,
            fasticc::PdfCancellationProbe{}, &committedIdentity) ||
        !committedIdentity.valid || !committedIdentity.hasStableFileId ||
        !fasticc::SameFileIdentity(
            committedIdentity, fasticc::QueryFileIdentity(identityOutput.wstring(), false)))
        return fail(L"export-identity-roundtrip");

    // Shutdown and recovery are part of the same lifecycle.  The in-process
    // session joins its owner thread; the worker path resets the process and
    // must reopen it on the next real call.
    if (useWorker) {
        fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
        std::shared_ptr<fasticc::DecodedImage> recovered;
        if (!session->RenderPreview(0u, 192u, recovered, error,
            fasticc::PdfCancellationProbe{}, true) || !recovered) return fail(L"worker-recovery");
    } else {
        session.reset();
        session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
        std::shared_ptr<fasticc::DecodedImage> recovered;
        if (!session || !session->RenderPreview(0u, 192u, recovered, error,
            fasticc::PdfCancellationProbe{}, true) || !recovered) return fail(L"inprocess-recovery");
    }
    session.reset();
    if (useWorker) fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
    const std::uint32_t threadsAfter = CurrentProcessThreadCount();
    std::wcout << L"PASS: PDF " << (useWorker ? L"worker" : L"in-process")
        << L" thumbnail/OCR cancellation, queued export cancellation, final-file preservation, "
        << L"writerCancelMs=" << writeCancelElapsed << L" cancelMs=" << thumbnailElapsed
        << L" queuedMs=" << queuedElapsed
        << L" threads=" << threadsBefore << L"->" << threadsAfter << L"\n";
    return true;
}

#if defined(QIEWER_ENABLE_TEST_HOOKS)
bool TestPdfWorkerIdentityAfterPathReplacement(
    const std::filesystem::path& path, const std::filesystem::path& artifacts) {
    using fasticc::ipc::pdfworker::PdfWorkerClient;
    PdfWorkerClient::Shared().Shutdown();
    ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    ScopedEnvironment hold(L"QIEWER_PDF_TEST_PUBLISH_HOLD_MS", L"2000");
    ScopedEnvironment worker(L"QIEWER_PDF_WORKER", nullptr);
    if (!controlled.ok() || !hold.ok() || !worker.ok()) return false;

    std::wstring error;
    auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
    if (!session || session->PageCount() == 0u) {
        PdfWorkerClient::Shared().Shutdown();
        return false;
    }
    const auto output = artifacts /
        (L"pdf_worker_identity_original_" + std::to_wstring(GetCurrentProcessId()) +
            L"_" + std::to_wstring(GetTickCount64()) + L".png");
    const std::wstring outputName = output.wstring();
    const std::wstring parked = outputName + L".parked";
    const std::wstring foreign = outputName + L".foreign";
    if (std::filesystem::exists(output) || std::filesystem::exists(parked) ||
        std::filesystem::exists(foreign)) {
        session.reset();
        PdfWorkerClient::Shared().Shutdown();
        return false;
    }

    const std::vector<char> sentinel{'F', 'O', 'R', 'E', 'I', 'G', 'N'};
    fasticc::FileIdentityRecord returnedIdentity{};
    fasticc::FileIdentityRecord originalIdentity{};
    fasticc::FileIdentityRecord parkedIdentity{};
    std::wstring exportError;
    bool exportOk = false;
    std::atomic<bool> exporterFinished{false};
    std::thread exporter([&]() {
        exportOk = session->RenderPng(
            0u, outputName, 96u, exportError,
            fasticc::PdfCancellationProbe{}, &returnedIdentity);
        exporterFinished.store(true, std::memory_order_release);
    });

    bool observedOriginal = false;
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(5000);
    while (std::chrono::steady_clock::now() < deadline) {
        originalIdentity = fasticc::QueryFileIdentity(output.wstring(), false);
        if (originalIdentity.valid) {
            observedOriginal = true;
            break;
        }
        Sleep(2u);
    }

    bool createdForeign = false;
    bool parkedOriginal = false;
    bool placedForeign = false;
    bool swappedBeforeResponse = false;
    if (observedOriginal && !exporterFinished.load(std::memory_order_acquire)) {
        // Preserve the published object under a unique name first.  Both
        // renames are no-replace operations, so the test never destroys an
        // object merely to create the foreign occupant.
        parkedOriginal = MoveFileExW(
            outputName.c_str(), parked.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
        if (parkedOriginal && !exporterFinished.load(std::memory_order_acquire)) {
            parkedIdentity = fasticc::QueryFileIdentity(parked, false);
            // CREATE_NEW proves that the test owns the replacement object
            // before it races the response; no path-based overwrite helper is
            // involved.
            createdForeign = WriteBytesCreateNew(foreign, sentinel);
            if (createdForeign && !exporterFinished.load(std::memory_order_acquire)) {
                placedForeign = MoveFileExW(
                    foreign.c_str(), outputName.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
                swappedBeforeResponse = placedForeign &&
                    !exporterFinished.load(std::memory_order_acquire);
            }
        }
    }
    if (exporter.joinable()) exporter.join();
    const auto finalIdentity = fasticc::QueryFileIdentity(outputName, false);
    const bool passed = observedOriginal && parkedOriginal && createdForeign &&
        placedForeign && swappedBeforeResponse && exportOk &&
        originalIdentity.valid && returnedIdentity.valid &&
        fasticc::SameFileIdentity(returnedIdentity, originalIdentity) &&
        parkedIdentity.valid && fasticc::SameFileIdentityIgnoringChangeTime(
            parkedIdentity, originalIdentity) && finalIdentity.valid &&
        !fasticc::SameFileIdentity(returnedIdentity, finalIdentity) &&
        ReadBytes(output) == sentinel && !ReadBytes(parked).empty();
    session.reset();
    PdfWorkerClient::Shared().Shutdown();
    if (passed) {
        std::wcout << L"PASS: PDF worker export identity survives final-path replacement\n";
    }
    return passed;
}

bool TestPdfWorkerTimeoutAndReset(const std::filesystem::path& path) {
    ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    ScopedEnvironment timeout(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", L"75");
    ScopedEnvironment delay(L"QIEWER_PDF_TEST_RENDER_DELAY_MS", L"400");
    if (!controlled.ok() || !timeout.ok() || !delay.ok() ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", nullptr)) return false;
    fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
    std::wstring error;
    std::uint32_t pageCount = 0u;
    std::uint64_t lease = 0u;
    const auto openStatus = fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Open(
        path.wstring(), pageCount, error, fasticc::PdfCancellationProbe{}, 0u, &lease);
    if (openStatus != fasticc::ipc::pdfworker::CallStatus::Success || pageCount == 0u) return false;
    std::shared_ptr<fasticc::DecodedImage> image;
    const auto started = std::chrono::steady_clock::now();
    const auto status = fasticc::ipc::pdfworker::PdfWorkerClient::Shared().RenderPreview(
        path.wstring(), 0u, 777u, image, error, fasticc::PdfCancellationProbe{});
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    if (status != fasticc::ipc::pdfworker::CallStatus::TransportFailed ||
        error.find(L"timed out") == std::wstring::npos || image || elapsed > 5000) return false;

    // An export timeout is publication-ambiguous.  The proxy must return the
    // transport failure without rerouting this same target through the
    // in-process backend; the pre-existing target remains untouched.
    const auto exportTarget = path.parent_path() /
        (L"qiewer_pdf_timeout_existing_" + std::to_wstring(GetCurrentProcessId()) + L".png");
    const std::vector<char> sentinel{'T', 'I', 'M', 'E', 'O', 'U', 'T'};
    if (!WriteBytes(exportTarget, sentinel)) return false;
    auto exportSession = fasticc::PdfDocumentSession::Open(path.wstring(), error);
    std::wstring exportError;
    const bool exportOk = exportSession && exportSession->RenderPng(
        0u, exportTarget.wstring(), 96u, exportError, fasticc::PdfCancellationProbe{});
    if (exportOk || ReadBytes(exportTarget) != sentinel) return false;
    // A fresh target distinguishes the required terminal transport failure
    // from an unsafe in-process fallback: the worker delay fires before it
    // can publish, so a fallback would create this file and make the call
    // appear successful.
    const auto freshExportTarget = path.parent_path() /
        (L"qiewer_pdf_timeout_fresh_" + std::to_wstring(GetCurrentProcessId()) +
            L"_" + std::to_wstring(GetTickCount64()) + L".png");
    std::wstring freshExportError;
    const bool freshExportOk = exportSession && exportSession->RenderPng(
        0u, freshExportTarget.wstring(), 96u, freshExportError,
        fasticc::PdfCancellationProbe{});
    if (freshExportOk || std::filesystem::exists(freshExportTarget)) return false;

    // Publication can complete before the worker response reaches the host.
    // Hold after the final commit and before its reply so the host observes a
    // TransportFailed with a real final PNG and an explicit path check.
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_TEST_RENDER_DELAY_MS", nullptr)) return false;
    {
        ScopedEnvironment publicationTimeout(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", L"1500");
        ScopedEnvironment publishHold(L"QIEWER_PDF_TEST_PUBLISH_HOLD_MS", L"5000");
        if (!publicationTimeout.ok() || !publishHold.ok()) return false;
        const auto publicationTarget = path.parent_path() /
            (L"qiewer_pdf_publication_unknown_" + std::to_wstring(GetCurrentProcessId()) +
                L"_" + std::to_wstring(GetTickCount64()) + L".png");
        std::wstring publicationError;
        fasticc::FileIdentityRecord publicationIdentity{};
        publicationIdentity.valid = true;
        publicationIdentity.hasStableFileId = true;
        publicationIdentity.fileIndex = 0xabcdef01u;
        const auto publicationStatus =
            fasticc::ipc::pdfworker::PdfWorkerClient::Shared().RenderPng(
                path.wstring(), 0u, publicationTarget.wstring(), 96u,
                publicationError, fasticc::PdfCancellationProbe{}, 0u,
                &publicationIdentity);
        if (publicationStatus != fasticc::ipc::pdfworker::CallStatus::TransportFailed ||
            !std::filesystem::exists(publicationTarget) ||
            ReadBytes(publicationTarget).size() < 8u ||
            publicationIdentity.valid ||
            publicationError.find(L"本页提交结果未确认，请检查最终路径：") == std::wstring::npos) {
            return false;
        }
    }
    exportSession.reset();

    if (!SetEnvironmentVariableW(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", nullptr) ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_TEST_RENDER_DELAY_MS", nullptr)) return false;
    fasticc::ipc::pdfworker::PdfWorkerClient::Shared().ReleaseSession(lease);
    std::uint32_t recoveredPageCount = 0u;
    if (fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Open(
            path.wstring(), recoveredPageCount, error, fasticc::PdfCancellationProbe{}) !=
        fasticc::ipc::pdfworker::CallStatus::Success) return false;
    std::shared_ptr<fasticc::DecodedImage> recovered;
    if (fasticc::ipc::pdfworker::PdfWorkerClient::Shared().RenderPreview(
            path.wstring(), 0u, 192u, recovered, error, fasticc::PdfCancellationProbe{}) !=
        fasticc::ipc::pdfworker::CallStatus::Success || !recovered) return false;
    fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
    std::wcout << L"PASS: PDF worker timeout/reset/reopen; timeoutMs=" << elapsed << L"\n";
    return true;
}

bool TestPdfInProcessTimeoutAndReset(const std::filesystem::path& path) {
    ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    ScopedEnvironment timeout(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", L"75");
    ScopedEnvironment delay(L"QIEWER_PDF_TEST_INPROCESS_DELAY_MS", L"200");
    if (!controlled.ok() || !timeout.ok() || !delay.ok() ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", L"0")) return false;
    fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
    std::wstring error;
    auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
    if (!session) return false;
    std::shared_ptr<fasticc::DecodedImage> image;
    const auto started = std::chrono::steady_clock::now();
    const bool rendered = session->RenderPreview(
        0u, 777u, image, error, fasticc::PdfCancellationProbe{}, true);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    if (rendered || image || error.find(L"超时") == std::wstring::npos || elapsed > 5000) return false;

    // Remove the test injection and prove that the same in-process owner can
    // render again after its timed operation was cancelled.
    session.reset();
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_TEST_RESPONSE_TIMEOUT_MS", nullptr) ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_TEST_INPROCESS_DELAY_MS", nullptr)) return false;
    session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
    std::shared_ptr<fasticc::DecodedImage> recovered;
    if (!session || !session->RenderPreview(0u, 192u, recovered, error,
        fasticc::PdfCancellationProbe{}, true) || !recovered) return false;
    session.reset();
    std::wcout << L"PASS: PDF in-process timeout/reset/reopen; timeoutMs=" << elapsed << L"\n";
    return true;
}

bool TestPdfFallbackWaitingCancellation(const std::filesystem::path& path) {
    ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    ScopedEnvironment delay(L"QIEWER_PDF_TEST_FALLBACK_OPEN_DELAY_MS", L"1500");
    ScopedEnvironment worker(L"QIEWER_PDF_WORKER", nullptr);
    const std::wstring eventName =
        L"Local\\QiewerPdfFallbackOpenStarted_" +
        std::to_wstring(GetCurrentProcessId());
    ScopedEnvironment eventEnvironment(
        L"QIEWER_PDF_TEST_FALLBACK_OPEN_STARTED_EVENT", eventName.c_str());
    if (!controlled.ok() || !delay.ok() || !worker.ok() || !eventEnvironment.ok()) return false;

    HANDLE started = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
    if (!started) return false;

    std::wstring error;
    auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
    if (!session) {
        CloseHandle(started);
        return false;
    }
    const std::uint32_t initialPageCount = session->PageCount();
    if (initialPageCount == 0u ||
        !SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", L"0")) {
        CloseHandle(started);
        return false;
    }

    std::atomic<bool> openerOk{false};
    std::atomic<bool> waiterOk{false};
    std::atomic<bool> waiterCancel{false};
    std::atomic<std::uint32_t> waiterPolls{0u};
    std::atomic<long long> waiterElapsedMs{-1};
    fasticc::PdfPageDescriptor openerDescriptor;
    fasticc::PdfPageDescriptor waiterDescriptor;
    std::wstring openerError;
    std::wstring waiterError;

    std::thread opener([&]() {
        openerOk.store(session->PageDescriptor(
            0u, openerDescriptor, openerError,
            fasticc::PdfCancellationProbe{}, true), std::memory_order_release);
    });
    const DWORD openSignal = WaitForSingleObject(started, 5000u);
    if (openSignal != WAIT_OBJECT_0) {
        if (opener.joinable()) opener.join();
        CloseHandle(started);
        return false;
    }

    const auto waiterStarted = std::chrono::steady_clock::now();
    std::thread waiter([&]() {
        const fasticc::PdfCancellationProbe probe([&]() {
            // PageCount intentionally re-enters the session while the probe
            // is running. EnsureFallback must invoke it outside fallbackMutex.
            (void)session->PageCount();
            waiterPolls.fetch_add(1u, std::memory_order_relaxed);
            return waiterCancel.load(std::memory_order_relaxed);
        });
        waiterOk.store(session->PageDescriptor(
            0u, waiterDescriptor, waiterError, probe, true), std::memory_order_release);
        waiterElapsedMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - waiterStarted).count(),
            std::memory_order_release);
    });

    const auto pollDeadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(750);
    while (waiterPolls.load(std::memory_order_relaxed) == 0u &&
        std::chrono::steady_clock::now() < pollDeadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    waiterCancel.store(true, std::memory_order_release);
    if (waiter.joinable()) waiter.join();
    if (opener.joinable()) opener.join();
    const auto waiterElapsed = waiterElapsedMs.load(std::memory_order_acquire);
    CloseHandle(started);

    const bool passed = waiterPolls.load(std::memory_order_relaxed) != 0u &&
        !waiterOk.load(std::memory_order_acquire) &&
        waiterDescriptor.widthDip == 0.0f &&
        waiterError.find(L"取消") != std::wstring::npos &&
        openerOk.load(std::memory_order_acquire) && openerDescriptor.Valid() &&
        session->PageCount() == initialPageCount && waiterElapsed < 1000;
    if (passed) {
        std::wcout << L"PASS: PDF fallback waiter cancellation/probe re-entry; elapsed="
                   << waiterElapsed << L"ms\n";
    }
    return passed;
}
bool TestPdfWorkerCrashFailClosedAndUnavailableFallback(const std::filesystem::path& path) {
    using fasticc::ipc::pdfworker::PdfWorkerClient;
    PdfWorkerClient::Shared().Shutdown();
    ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    ScopedEnvironment worker(L"QIEWER_PDF_WORKER", nullptr);
    if (!controlled.ok() || !worker.ok()) return false;

    // 1. Worker crash during Open must fail closed and never fall back in-process.
    {
        ScopedEnvironment crashOpen(L"QIEWER_PDF_TEST_CRASH_ON_MESSAGE", L"open");
        if (!crashOpen.ok()) return false;
        std::wstring error;
        auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
        if (session || error.empty()) return false;
        if (PdfWorkerClient::Shared().WorkerProcessIdForTest() != 0u) return false;
    }

    // 2. Worker crash during RenderPreview must fail closed and allow later recovery.
    {
        PdfWorkerClient::Shared().Shutdown();
        std::wstring error;
        std::shared_ptr<fasticc::PdfDocumentSession> session;
        {
            ScopedEnvironment crashRender(L"QIEWER_PDF_TEST_CRASH_ON_MESSAGE", L"render");
            if (!crashRender.ok()) return false;
            session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
            if (!session || session->PageCount() == 0u) return false;
            std::shared_ptr<fasticc::DecodedImage> image;
            std::wstring renderError;
            if (session->RenderPreview(0u, 192u, image, renderError, nullptr, true) || image) {
                return false;
            }
            if (PdfWorkerClient::Shared().WorkerProcessIdForTest() != 0u) return false;
        }
        // After the poison condition clears, the same session can still recover on
        // a freshly relaunched worker without having fallen back in-process.
        std::shared_ptr<fasticc::DecodedImage> recoveredImage;
        if (!session->RenderPreview(0u, 192u, recoveredImage, error, nullptr, true) || !recoveredImage) {
            return false;
        }
        if (PdfWorkerClient::Shared().WorkerProcessIdForTest() == 0u) return false;
    }

    // 2b. Worker crash during PageDescriptor must fail closed.
    {
        PdfWorkerClient::Shared().Shutdown();
        ScopedEnvironment crashDesc(L"QIEWER_PDF_TEST_CRASH_ON_MESSAGE", L"descriptor");
        if (!crashDesc.ok()) return false;
        std::wstring error;
        auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
        if (!session || session->PageCount() == 0u) return false;
        fasticc::PdfPageDescriptor descriptor{};
        std::wstring descError;
        if (session->PageDescriptor(0u, descriptor, descError, nullptr, true)) {
            return false;
        }
        if (PdfWorkerClient::Shared().WorkerProcessIdForTest() != 0u) return false;
    }

    // 3. Worker crash during text extraction/search/hasText must fail closed.
    {
        PdfWorkerClient::Shared().Shutdown();
        ScopedEnvironment crashText(L"QIEWER_PDF_TEST_CRASH_ON_MESSAGE", L"text");
        if (!crashText.ok()) return false;
        std::wstring error;
        std::vector<std::wstring> pages;
        if (fasticc::ExtractPdfTextPages(path.wstring(), pages, error, nullptr)) return false;
        fasticc::PdfTextSearchReport report{};
        if (fasticc::SearchPdfTextLayer(path.wstring(), L"Page", report, error, nullptr)) return false;
        if (fasticc::CheckPdfHasTextLayer(path.wstring(), nullptr)) return false;
    }

    // 4. Missing worker executable before launch must still fall back in-process.
    {
        PdfWorkerClient::Shared().Shutdown();
        ScopedEnvironment forceMissing(L"QIEWER_PDF_TEST_FORCE_WORKER_MISSING", L"1");
        if (!forceMissing.ok()) return false;
        std::wstring error;
        auto fallbackSession = fasticc::PdfDocumentSession::Open(path.wstring(), error);
        if (!fallbackSession || fallbackSession->PageCount() == 0u) return false;
        std::shared_ptr<fasticc::DecodedImage> fallbackImage;
        if (!fallbackSession->RenderPreview(0u, 192u, fallbackImage, error, nullptr, true) ||
            !fallbackImage) {
            return false;
        }
        std::vector<std::wstring> fallbackPages;
        if (!fasticc::ExtractPdfTextPages(path.wstring(), fallbackPages, error, nullptr) ||
            fallbackPages.empty()) {
            return false;
        }
        if (PdfWorkerClient::Shared().WorkerProcessIdForTest() != 0u) return false;
    }

    PdfWorkerClient::Shared().Shutdown();
    std::wcout << L"PASS: PDF worker crash fails closed (no in-process poison fallback); missing worker falls back in-process\n";
    return true;
}

#endif
}
bool TestRealPdfPngExport(const std::filesystem::path& path, const std::filesystem::path& artifacts) {
    const auto run = artifacts / (L"real-export-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(run);
    for (const bool worker : {false, true}) {
        fasticc::ipc::pdfworker::PdfWorkerClient::Shared().Shutdown();
        if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", worker ? nullptr : L"0")) return false;
        std::wstring error;
        auto session = fasticc::PdfDocumentSession::Open(path.wstring(), error);
        if (!session || session->PageCount() == 0u) return false;
        const auto output = run / (worker ? L"worker.png" : L"in-process.png");
        if (!session->RenderPng(0u, output.wstring(), 96u, error,
                fasticc::PdfCancellationProbe{})) {
            std::wcerr << L"Real PDF export failed: " << error << L"\n";
            return false;
        }
        const auto bytes = ReadBytes(output);
        const auto identity = fasticc::QueryFileIdentity(output.wstring(), false);
        constexpr unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
        if (bytes.size() < sizeof(signature) ||
            std::memcmp(bytes.data(), signature, sizeof(signature)) != 0 || !identity.valid) return false;
        if (session->RenderPng(0u, output.wstring(), 96u, error,
                fasticc::PdfCancellationProbe{}) || ReadBytes(output) != bytes ||
            !fasticc::SameFileIdentity(identity, fasticc::QueryFileIdentity(output.wstring(), false)))
            return false;
        std::wcout << L"PASS: real PDF " << (worker ? L"worker" : L"in-process")
            << L" PNG publication and existing-output protection\n";
    }
    return true;
}

namespace {

bool TestPdfRegionRender(const std::filesystem::path& path) {
    using fasticc::ipc::pdfworker::PdfWorkerClient;
    PdfWorkerClient::Shared().Shutdown();

    std::wstring error;
    auto failStep = [&](const wchar_t* step) {
        std::wcerr << L"FAIL: TestPdfRegionRender " << step;
        if (!error.empty()) std::wcerr << L" (" << error << L")";
        std::wcerr << L"\n";
        return false;
    };

    // 1. In-process vs worker region parity on valid SourceRect, and prove SourceRect differs from full-page render.
    std::shared_ptr<fasticc::DecodedImage> fullPage;
    std::shared_ptr<fasticc::DecodedImage> fallbackRegion;
    fasticc::PdfPageDescriptor desc{};
    {
        ScopedEnvironment workerOff(L"QIEWER_PDF_WORKER", L"0");
        if (!workerOff.ok()) return failStep(L"step1 env");
        auto inproc = fasticc::PdfDocumentSession::Open(path.wstring(), error, nullptr);
        if (!inproc || !inproc->PageDescriptor(0u, desc, error, nullptr, true) || !desc.Valid()) return failStep(L"step1 inproc open/desc");
        if (!inproc->RenderPreview(0u, 320u, fullPage, error, nullptr, true) || !fullPage) return failStep(L"step1 full preview");
        const fasticc::PdfPageRegionSpec spec{
            desc.widthDip * 0.1f, desc.heightDip * 0.1f,
            desc.widthDip * 0.5f, desc.heightDip * 0.5f, 320u, 240u};
        if (!inproc->RenderPreviewRegion(0u, spec, fallbackRegion, error, nullptr, true) || !fallbackRegion) {
            return failStep(L"step1 inproc render");
        }
        if (fallbackRegion->width < 320u || fallbackRegion->height < 240u ||
            fallbackRegion->width * 3u != fallbackRegion->height * 4u ||
            fallbackRegion->srgbPixels.empty()) {
            return failStep(L"step1 inproc dims");
        }
        if (fallbackRegion->width == fullPage->width && fallbackRegion->height == fullPage->height &&
            fallbackRegion->srgbPixels == fullPage->srgbPixels) {
            return failStep(L"step1 sourceRect had no effect");
        }
    }

    auto remote = fasticc::PdfDocumentSession::Open(path.wstring(), error, nullptr);
    if (!remote) return failStep(L"step1 remote open");
    const fasticc::PdfPageRegionSpec spec{
        desc.widthDip * 0.1f, desc.heightDip * 0.1f,
        desc.widthDip * 0.5f, desc.heightDip * 0.5f, 320u, 240u};
    std::shared_ptr<fasticc::DecodedImage> workerRegion;
    if (!remote->RenderPreviewRegion(0u, spec, workerRegion, error, nullptr, true) || !workerRegion) return failStep(L"step1 remote render");
    if (workerRegion->width != fallbackRegion->width ||
        workerRegion->height != fallbackRegion->height ||
        workerRegion->srgbPixels != fallbackRegion->srgbPixels) {
        return failStep(L"step1 parity");
    }

    // 2. Partially out-of-bounds SourceRect clamps cleanly to page DIP bounds.
    const fasticc::PdfPageRegionSpec clampedSpec{
        -10.0f, -10.0f, desc.widthDip * 0.5f + 10.0f, desc.heightDip * 0.5f + 10.0f, 256u, 192u};
    std::shared_ptr<fasticc::DecodedImage> clampedImage;
    if (!remote->RenderPreviewRegion(0u, clampedSpec, clampedImage, error, nullptr, true) ||
        !clampedImage || clampedImage->width < 256u || clampedImage->height < 192u ||
        clampedImage->srgbPixels.empty()) {
        return failStep(L"step2 clamp");
    }

    // 3. Reject completely out-of-bounds, non-positive, NaN, and >4096 region requests without crashing worker.
    const DWORD pidBefore = PdfWorkerClient::Shared().WorkerProcessIdForTest();
    if (pidBefore == 0u) return failStep(L"step3 pidBefore");
    const fasticc::PdfPageRegionSpec badSpecs[] = {
        {desc.widthDip + 20.0f, 0.0f, 40.0f, 40.0f, 128u, 128u},
        {0.0f, 0.0f, 0.0f, 40.0f, 128u, 128u},
        {std::numeric_limits<float>::quiet_NaN(), 0.0f, 40.0f, 40.0f, 128u, 128u},
        {0.0f, 0.0f, desc.widthDip * 0.5f, desc.heightDip * 0.5f, 4097u, 256u},
    };
    for (const auto& bad : badSpecs) {
        std::shared_ptr<fasticc::DecodedImage> rejected;
        if (remote->RenderPreviewRegion(0u, bad, rejected, error, nullptr, true) || rejected) return failStep(L"step3 badSpec accepted");
    }
    if (PdfWorkerClient::Shared().WorkerProcessIdForTest() != pidBefore) return failStep(L"step3 worker died");

    // 4. Pre-cancelled probe returns false immediately.
    std::atomic<bool> cancelled{true};
    std::shared_ptr<fasticc::DecodedImage> cancelledImage;
    if (remote->RenderPreviewRegion(0u, spec, cancelledImage, error, &cancelled, true) || cancelledImage) {
        return failStep(L"step4 cancel");
    }

    // 5. Controlled crash during RenderPreviewRegion fails closed and recovers on subsequent call.
    remote.reset();
    PdfWorkerClient::Shared().Shutdown();
    std::shared_ptr<fasticc::PdfDocumentSession> crashSession;
    {
        ScopedEnvironment controlled(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
        ScopedEnvironment crashRegion(L"QIEWER_PDF_TEST_CRASH_ON_MESSAGE", L"render_region");
        if (!controlled.ok() || !crashRegion.ok()) return failStep(L"step5 env");
        crashSession = fasticc::PdfDocumentSession::Open(path.wstring(), error, nullptr);
        if (!crashSession) return failStep(L"step5 open");
        std::shared_ptr<fasticc::DecodedImage> crashedImage;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        if (crashSession->RenderPreviewRegion(0u, spec, crashedImage, error, nullptr, true) || crashedImage) {
            return failStep(L"step5 expected crash");
        }
        if (PdfWorkerClient::Shared().WorkerProcessIdForTest() != 0u) return failStep(L"step5 worker pid nonzero");
#else
        // Production must ignore the crash injection and render normally.
        if (!crashSession->RenderPreviewRegion(0u, spec, crashedImage, error, nullptr, true) ||
            !crashedImage || PdfWorkerClient::Shared().WorkerProcessIdForTest() == 0u)
            return failStep(L"step5 production injection ignored");
#endif
    }
    std::shared_ptr<fasticc::DecodedImage> recovered;
    if (!crashSession->RenderPreviewRegion(0u, spec, recovered, error, nullptr, true) || !recovered ||
        recovered->width != fallbackRegion->width || recovered->height != fallbackRegion->height ||
        recovered->srgbPixels != fallbackRegion->srgbPixels) {
        return failStep(L"step5 recovery");
    }
    crashSession.reset();
    std::wcout << L"PASS: PDF SourceRect high-zoom region parity, clamping, validation, and worker recovery\n";
    return true;
}

}  // namespace

namespace fasticc {
bool TestPdfNativeRetirement(const std::wstring& path, DWORD tailDelay = 150u);
bool TestPdfNativeRetirementBeyondGrace(const std::wstring& path);
bool TestPdfPendingNativeCompletion(const std::wstring& path);
bool TestPdfNonCooperativeOperation();
}

int wmain(int argc, wchar_t** argv) {
    const auto artifacts=std::filesystem::current_path()/L"test_artifacts"/L"pdf_facade";
    std::filesystem::create_directories(artifacts);
    const auto fixture = artifacts / L"qiewer_pdf_facade_fixture.pdf";
    if (!WriteFixture(fixture)) return Fail(L"could not write fixture");
    if (argc >= 3 && std::wstring(argv[1]) == L"--resource-churn-diagnose") {
        return TestWorkerSharedResourceChurn(argv[2], true) ? 0 : Fail(L"PDF shared resource handle churn failed");
    }
    if (argc >= 3 && std::wstring(argv[1]) == L"--resource-churn-only") {
        return TestWorkerSharedResourceChurn(argv[2]) ? 0 : Fail(L"PDF shared resource handle churn failed");
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--native-retirement-only") {
        return fasticc::TestPdfNativeRetirement(argc >= 3 ? argv[2] : fixture.wstring())
            ? 0 : Fail(L"PDF native completion-tail retirement failed");
    }
    if (argc >= 2 && std::wstring(argv[1]) == L"--region-only") {
        return TestPdfRegionRender(argc >= 3 ? std::filesystem::path(argv[2]) : fixture)
            ? 0 : Fail(L"PDF SourceRect region render test failed");
    }
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", L"0")) return Fail(L"could not disable worker for fallback test");
    std::wstring error; auto fallback = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr); std::shared_ptr<fasticc::DecodedImage> fallbackImage;
    if (!fallback || fallback->PageCount() != 1u || !fallback->RenderPreview(0u, 192u, fallbackImage, error, nullptr, true) || !fallbackImage) return Fail(L"in-process facade fallback failed", error);
    if (!SetEnvironmentVariableW(L"QIEWER_PDF_WORKER", nullptr)) return Fail(L"could not re-enable worker");
    auto remote = fasticc::PdfDocumentSession::Open(fixture.wstring(), error, nullptr); std::shared_ptr<fasticc::DecodedImage> remoteImage;
    if (!remote || remote->PageCount() != fallback->PageCount() || !remote->RenderPreview(0u, 192u, remoteImage, error, nullptr, true) || !remoteImage || remoteImage->width != fallbackImage->width || remoteImage->height != fallbackImage->height || remoteImage->srgbPixels != fallbackImage->srgbPixels) return Fail(L"worker-backed facade parity failed", error);
    std::vector<std::wstring> pages; if (!fasticc::ExtractPdfTextPages(fixture.wstring(), pages, error, nullptr) || pages.empty()) return Fail(L"worker-backed public text facade failed", error);
    // Keep the parity fixture's lease local to this check.  Later lifecycle
    // cases must observe their own last-wrapper release and worker teardown.
    remote.reset();
    fallback.reset();
    if (!fasticc::TestPdfNativeRetirement(fixture.wstring()))
        return Fail(L"PDF native completion-tail retirement failed");
    if (!fasticc::TestPdfNonCooperativeOperation() ||
        !fasticc::TestPdfNativeRetirementBeyondGrace(fixture.wstring()))
        return Fail(L"PDF native operation beyond-grace retention failed");
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    // This case delays a native completion through the controlled-test hook.
    if (!fasticc::TestPdfPendingNativeCompletion(fixture.wstring()))
        return Fail(L"PDF pending native completion retention failed");
#endif
    const auto navigation=artifacts/L"qiewer_pdf_navigation_40.pdf";
    if (!WriteFixture(navigation,40u) || !TestPageCacheNavigation(navigation)) return Fail(L"real PDF LRU navigation failed");
    std::wstring suppliedPdf = argc > 1 ? argv[1] : L"";
    if (suppliedPdf.empty()) {
        const DWORD chars = GetEnvironmentVariableW(L"QIEWER_PDF_EXPORT_SAMPLE", nullptr, 0u);
        if (chars != 0u) {
            std::vector<wchar_t> value(chars, L'\0');
            const DWORD copied = GetEnvironmentVariableW(L"QIEWER_PDF_EXPORT_SAMPLE", value.data(), chars);
            if (copied != 0u && copied < chars) suppliedPdf.assign(value.data(), copied);
        }
    }
    const bool exportOnly = argc > 2 && std::wstring(argv[2]) == L"--export-only";
    if (argc>1 && !exportOnly && !TestPageCacheNavigation(std::filesystem::path(argv[1]))) return Fail(L"supplied PDF LRU navigation failed");
    if (!suppliedPdf.empty() && !TestRealPdfPngExport(std::filesystem::path(suppliedPdf), artifacts))
        return Fail(L"supplied real PDF PNG export failed");
    const auto fixtureA = artifacts / L"qiewer_pdf_return_a.pdf";
    const auto fixtureB = artifacts / L"qiewer_pdf_return_b.pdf";
    if (!WriteFixture(fixtureA, 25u) || !WriteFixture(fixtureB, 5u) || !TestPdfShortReturnReuse(fixtureA, fixtureB))
        return Fail(L"B5 PDF short-return reuse failed");
    if (!TestFreshWorkerOpenAndLateRelease(artifacts/L"qiewer_pdf_replaced.pdf"))
        return Fail(L"PDF worker fresh open / release failed");
    const auto leaseA = artifacts / L"qiewer_pdf_lease_a.pdf";
    const auto leaseB = artifacts / L"qiewer_pdf_lease_b.pdf";
    if (!TestWorkerLeaseInterleave(leaseA, leaseB))
        return Fail(L"PDF worker A/B lease interleave failed");
    if (!TestWorkerSharedResourceChurn(suppliedPdf.empty() ? fixture :
            std::filesystem::path(suppliedPdf)))
        return Fail(L"PDF shared resource handle churn failed");
    std::wcout << L"PDF mapping-leak negative control (expected rejection):\n";
    bool mappingLeakDetected = false;
    if (TestWorkerSharedResourceChurn(fixture, false, true, &mappingLeakDetected) || !mappingLeakDetected)
        return Fail(L"PDF resource churn did not detect an injected mapping leak");
    std::wcout << L"PASS: PDF +2 handle allowance rejected three retained mapping handles\n";
    if (!TestWorkerUnadoptedResourceCancellation(fixture))
        return Fail(L"PDF unadopted resource cancellation failed");
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    if (!TestPdfFallbackWaitingCancellation(navigation))
        return Fail(L"PDF fallback waiting cancellation failed");
    if (!TestPdfWorkerCrashFailClosedAndUnavailableFallback(fixture))
        return Fail(L"PDF worker crash fail-closed / unavailable fallback failed");
#endif
    if (!TestPdfRegionRender(fixture))
        return Fail(L"PDF SourceRect region render test failed");
    const auto lifecycle = artifacts / L"qiewer_pdf_lifecycle.pdf";
    if (!WriteFixture(lifecycle, 96u, 1200u, 900u) ||
        !TestPdfCancellationLifecycle(lifecycle, artifacts, false) ||
        !TestPdfCancellationLifecycle(lifecycle, artifacts, true))
        return Fail(L"PDF worker/in-process cancellation lifecycle failed");
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    if (!TestPdfWorkerIdentityAfterPathReplacement(lifecycle, artifacts) ||
        !TestPdfInProcessTimeoutAndReset(lifecycle) ||
        !TestPdfWorkerTimeoutAndReset(lifecycle))
        return Fail(L"PDF injected timeout and identity lifecycle failed");
#endif
    std::wcout << L"PASS: PR13 public facade worker path and in-process rollback\n"; return 0;
}
