#pragma once

#include "ai_element_document.h"
#include "../../../src/file_identity.h"

#include "../../../src/ui_payload_mailbox.h"

#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace qiewer::aiedit::detail {

constexpr UINT kMessageAiOpenReady = WM_APP + 201;
constexpr UINT kMessageAiPreviewReady = WM_APP + 202;
constexpr UINT kMessageAiExportReady = WM_APP + 203;
constexpr UINT kMessageAiIndexReady = WM_APP + 204;
constexpr UINT kMessageAiTransformReady = WM_APP + 205;

struct AiTransformResult {
    std::uint64_t sessionGeneration = 0;
    std::uint64_t transactionGeneration = 0;
    std::uint32_t pageIndex = 0;
    bool success = false;
    std::wstring error;
    std::vector<std::uint64_t> roots;
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;
};

struct AiOpenResult {
    std::uint64_t sessionGeneration = 0;
    std::wstring error;
    AiDocumentSnapshot snapshot;
    AiBitmap preview;
    bool previewIsEmbeddedFallback = false;
};

struct AiPreviewResult {
    std::uint64_t sessionGeneration = 0;
    std::uint64_t renderGeneration = 0;
    std::uint32_t pageIndex = 0;
    std::uint32_t pagePixelWidth = 0;
    std::uint32_t pagePixelHeight = 0;
    std::uint32_t viewX = 0;
    std::uint32_t viewY = 0;
    std::uint32_t viewWidth = 0;
    std::uint32_t viewHeight = 0;
    std::wstring error;
    AiBitmap preview;
};

struct AiExportResult {
    std::uint64_t sessionGeneration = 0;
    bool photoshop = false;
    std::wstring tempDirectory;
    std::wstring error;
    std::wstring warning;
    std::vector<std::wstring> paths;
    // A failed transaction may retain an owned stage or a durable recovery
    // object.  These paths are diagnostics only; callers must not delete them
    // by pathname or recursively remove their containing directory.
    std::vector<std::wstring> retainedPaths;
};

struct AiIndexResult {
    std::uint64_t sessionGeneration = 0;
    std::wstring error;
    AiDocumentSnapshot snapshot;
    std::unique_ptr<AiElementDocument> document;
};

using AiExportMailbox = fasticc::UiPayloadMailbox<AiExportResult>;

class AiElementWorker final {
public:
    AiElementWorker(HWND target, std::uint64_t sessionGeneration,
        std::shared_ptr<AiExportMailbox> exportMailbox);
    ~AiElementWorker();
    AiElementWorker(const AiElementWorker&) = delete;
    AiElementWorker& operator=(const AiElementWorker&) = delete;

    void Open(const std::wstring& path, std::uint32_t previewEdge);
    void AdoptIndexedDocument(std::unique_ptr<AiElementDocument> document);
    void Stop();
    void DetachTarget() noexcept;
    bool ConsumeExportTerminalFallback() noexcept {
        return exportTerminalFallback_.exchange(false, std::memory_order_acq_rel);
    }
    void SetVisibility(std::uint32_t pageIndex, std::uint64_t id, bool visible);
    void SetAdjustment(std::uint32_t pageIndex, std::uint64_t id, const AiElementAdjustment& adjustment);
    void SetFillColor(std::uint32_t pageIndex, std::uint64_t id, const AiColorRgba8& color);
    void SetFillColors(std::uint32_t pageIndex, std::vector<std::pair<std::uint64_t, AiColorRgba8>> colors);
    void TransformElements(std::uint64_t transactionGeneration, std::uint32_t pageIndex,
        std::vector<std::uint64_t> ids, double a, double b, double c, double d, double e, double f);
    void TransformElements(std::uint32_t pageIndex,
        std::vector<std::uint64_t> ids, double a, double b, double c, double d, double e, double f) {
        TransformElements(0u, pageIndex, std::move(ids), a, b, c, d, e, f);
    }
    void CancelPreview();
    std::uint64_t RequestPreview(std::uint32_t pageIndex, const AiRectF& workspaceBounds,
        std::uint32_t pagePixelWidth,
        std::uint32_t pagePixelHeight, std::uint32_t viewX, std::uint32_t viewY,
        std::uint32_t viewWidth, std::uint32_t viewHeight);
    void ExportMerged(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
        std::uint32_t dpi, AiExportTarget target);
    void ExportSeparate(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
        std::uint32_t dpi, std::wstring outputDirectory);
    void PreparePhotoshop(std::uint32_t pageIndex, std::vector<std::uint64_t> ids,
        std::uint32_t dpi);

private:
    enum class JobKind : std::uint8_t { Normal, Preview };
    struct Job {
        JobKind kind = JobKind::Normal;
        std::function<void()> fn;
    };
    void Enqueue(std::function<void()> job, JobKind kind = JobKind::Normal);
    void CancelQueuedPreviews();
    void ThreadMain();
    void PostOpen(std::unique_ptr<AiOpenResult> result);
    void PostPreview(std::unique_ptr<AiPreviewResult> result);
    void PostExport(std::unique_ptr<AiExportResult> result);
    void PostIndex(std::unique_ptr<AiIndexResult> result);
    void PostTransform(std::unique_ptr<AiTransformResult> result);
    void StartElementIndex(const std::wstring& path);
    std::wstring ElementFileStem(std::uint32_t pageIndex, std::uint64_t id) const;
    static std::wstring SanitizeFileStem(std::wstring value);
    static std::filesystem::path MakePhotoshopTempDirectory();
    static void CleanupOldTempDirectories(const std::filesystem::path& root);

    std::atomic<HWND> target_{nullptr};
    std::uint64_t sessionGeneration_ = 0;
    std::mutex postMutex_;
    std::atomic_bool exportTerminalFallback_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    bool stop_ = false;
    std::thread thread_;
    std::thread indexThread_;
    std::atomic_bool stopIndex_{false};
    std::shared_ptr<AiElementDocument> document_;
    std::shared_ptr<AiExportMailbox> exportMailbox_;
    std::atomic<std::uint64_t> renderGeneration_{0};
};

} // namespace qiewer::aiedit::detail
