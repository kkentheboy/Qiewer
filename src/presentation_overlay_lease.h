#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace fasticc {

enum class OverlayLeaseKind : std::uint32_t {
    None = 0,
    // Quality & Background (Priority 1)
    PreviewQuality,
    FolderScan,
    FolderRefresh,
    // Foreground Load & Navigation (Priority 2)
    ForegroundLoad,
    DelayedForegroundLoad,
    SequenceBuffering,
    DirectNativeTest,
    // User Action: Save / Export / OCR / PDF / Edit Tools (Priority 3)
    UserSaveAction,
    UserExportAction,
    OcrProcessing,
    PdfAction,
    PsdEditPrepare,
    SliceExport,
    CollageExport,
    WebpConvert,
    ClipboardPaste,
    EditorDetection,
    UndoRestore,
    // Close Drain & Explicit Shutdown Waiting (Priority 4)
    CloseDrain
};

inline int OverlayLeasePriority(OverlayLeaseKind kind) noexcept {
    switch (kind) {
    case OverlayLeaseKind::CloseDrain:
        return 4;
    case OverlayLeaseKind::UserSaveAction:
    case OverlayLeaseKind::UserExportAction:
    case OverlayLeaseKind::OcrProcessing:
    case OverlayLeaseKind::PdfAction:
    case OverlayLeaseKind::PsdEditPrepare:
    case OverlayLeaseKind::SliceExport:
    case OverlayLeaseKind::CollageExport:
    case OverlayLeaseKind::WebpConvert:
    case OverlayLeaseKind::ClipboardPaste:
    case OverlayLeaseKind::EditorDetection:
    case OverlayLeaseKind::UndoRestore:
        return 3;
    case OverlayLeaseKind::ForegroundLoad:
    case OverlayLeaseKind::DelayedForegroundLoad:
    case OverlayLeaseKind::SequenceBuffering:
    case OverlayLeaseKind::DirectNativeTest:
        return 2;
    case OverlayLeaseKind::PreviewQuality:
    case OverlayLeaseKind::FolderScan:
    case OverlayLeaseKind::FolderRefresh:
        return 1;
    case OverlayLeaseKind::None:
    default:
        return 0;
    }
}

struct OverlayLease {
    OverlayLeaseKind kind = OverlayLeaseKind::None;
    std::uint64_t requestId = 0u;
    std::uint64_t sequence = 0u;

    constexpr bool Valid() const noexcept {
        return kind != OverlayLeaseKind::None && sequence != 0u;
    }

    constexpr bool operator==(const OverlayLease& other) const noexcept {
        return kind == other.kind && requestId == other.requestId && sequence == other.sequence;
    }

    constexpr bool operator!=(const OverlayLease& other) const noexcept {
        return !(*this == other);
    }
};

struct OverlayLeaseEntry {
    OverlayLease lease;
    std::wstring text;
};

class OverlayLeaseManager {
public:
    OverlayLeaseManager() = default;

    OverlayLease Begin(OverlayLeaseKind kind, std::uint64_t requestId, std::wstring text) {
        if (shuttingDown_) return {};
        if (kind == OverlayLeaseKind::None) return {};
        const std::uint64_t seq = ++nextSequence_;
        const OverlayLease lease{kind, requestId, seq};

        // Replace any existing entry of the same kind to avoid unbounded stacking
        auto it = std::find_if(entries_.begin(), entries_.end(),
            [kind](const OverlayLeaseEntry& entry) {
                return entry.lease.kind == kind;
            });
        if (it != entries_.end()) {
            it->lease = lease;
            it->text = std::move(text);
        } else {
            entries_.push_back({lease, std::move(text)});
        }
        return lease;
    }

    bool Update(const OverlayLease& lease, std::wstring text) {
        if (shuttingDown_ || !lease.Valid()) return false;
        for (auto& entry : entries_) {
            if (entry.lease == lease) {
                entry.text = std::move(text);
                return true;
            }
        }
        return false;
    }

    bool Complete(const OverlayLease& lease) {
        if (!lease.Valid()) return false;
        auto it = std::find_if(entries_.begin(), entries_.end(),
            [&lease](const OverlayLeaseEntry& entry) {
                return entry.lease == lease;
            });
        if (it != entries_.end()) {
            entries_.erase(it);
            return true;
        }
        return false;
    }

    bool Cancel(const OverlayLease& lease) {
        return Complete(lease);
    }

    void CancelKind(OverlayLeaseKind kind) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
            [kind](const OverlayLeaseEntry& entry) {
                return entry.lease.kind == kind;
            }), entries_.end());
    }

    void CancelKindWithRequestId(OverlayLeaseKind kind, std::uint64_t requestId) {
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
            [kind, requestId](const OverlayLeaseEntry& entry) {
                return entry.lease.kind == kind && entry.lease.requestId == requestId;
            }), entries_.end());
    }

    void CancelAll() {
        entries_.clear();
    }

    void Shutdown() {
        shuttingDown_ = true;
        entries_.clear();
    }

    bool Empty() const noexcept {
        return entries_.empty();
    }

    std::wstring ReduceCurrentText() const {
        if (entries_.empty()) return {};

        int highestPriority = -1;
        std::uint64_t latestSeq = 0u;
        const OverlayLeaseEntry* winner = nullptr;

        for (const auto& entry : entries_) {
            const int prio = OverlayLeasePriority(entry.lease.kind);
            if (prio > highestPriority || (prio == highestPriority && entry.lease.sequence > latestSeq)) {
                highestPriority = prio;
                latestSeq = entry.lease.sequence;
                winner = &entry;
            }
        }

        return winner ? winner->text : std::wstring{};
    }

    const std::vector<OverlayLeaseEntry>& ActiveEntries() const noexcept {
        return entries_;
    }

private:
    std::uint64_t nextSequence_ = 0u;
    bool shuttingDown_ = false;
    std::vector<OverlayLeaseEntry> entries_;
};

} // namespace fasticc
