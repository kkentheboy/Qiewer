#include <cassert>
#include <iostream>
#include <string>
#include "presentation_overlay_lease.h"

int main() {
    using namespace fasticc;

    // Test 1: Basic Begin, Update, Complete, Cancel
    {
        OverlayLeaseManager mgr;
        assert(mgr.Empty());
        assert(mgr.ReduceCurrentText().empty());

        auto lease1 = mgr.Begin(OverlayLeaseKind::PreviewQuality, 100u, L"生成高清结果");
        assert(lease1.Valid());
        assert(!mgr.Empty());
        assert(mgr.ReduceCurrentText() == L"生成高清结果");

        bool updated = mgr.Update(lease1, L"生成高清结果更新");
        assert(updated);
        (void)updated;
        assert(mgr.ReduceCurrentText() == L"生成高清结果更新");

        bool completed = mgr.Complete(lease1);
        assert(completed);
        (void)completed;
        assert(mgr.Empty());
        assert(mgr.ReduceCurrentText().empty());
    }

    // Test 2: Priority ordering: Preview vs Save
    // Preview begins -> Save begins -> Preview finishes: Save remains visible.
    {
        OverlayLeaseManager mgr;
        auto previewLease = mgr.Begin(OverlayLeaseKind::PreviewQuality, 101u, L"正在生成高清编辑结果…");
        assert(mgr.ReduceCurrentText() == L"正在生成高清编辑结果…");

        auto saveLease = mgr.Begin(OverlayLeaseKind::UserSaveAction, 201u, L"正在生成完整质量并保存…");
        // Save priority (3) > Preview priority (1)
        assert(mgr.ReduceCurrentText() == L"正在生成完整质量并保存…");

        // Preview finishes
        bool previewDone = mgr.Complete(previewLease);
        assert(previewDone);
        (void)previewDone;
        // Save still visible!
        assert(mgr.ReduceCurrentText() == L"正在生成完整质量并保存…");

        // Save finishes
        bool saveDone = mgr.Complete(saveLease);
        assert(saveDone);
        (void)saveDone;
        assert(mgr.Empty());
    }

    // Test 3: Preview begins -> Save begins -> Save finishes: Preview re-emerges if still active
    {
        OverlayLeaseManager mgr;
        auto previewLease = mgr.Begin(OverlayLeaseKind::PreviewQuality, 102u, L"正在生成高清编辑结果…");
        auto saveLease = mgr.Begin(OverlayLeaseKind::UserSaveAction, 202u, L"正在保存…");
        assert(mgr.ReduceCurrentText() == L"正在保存…");

        // Save finishes first
        mgr.Complete(saveLease);
        // Preview is still active, so it re-emerges!
        assert(mgr.ReduceCurrentText() == L"正在生成高清编辑结果…");

        mgr.Complete(previewLease);
        assert(mgr.Empty());
    }

    // Test 4: Old generation completion cannot clear new lease of same kind
    {
        OverlayLeaseManager mgr;
        auto preview1 = mgr.Begin(OverlayLeaseKind::PreviewQuality, 10u, L"高清 1");
        auto preview2 = mgr.Begin(OverlayLeaseKind::PreviewQuality, 11u, L"高清 2");
        assert(mgr.ReduceCurrentText() == L"高清 2");

        // Obsolete preview 1 completes
        bool clearedOld = mgr.Complete(preview1);
        assert(!clearedOld); // Exact lease does not match, cannot complete!
        (void)clearedOld;
        assert(mgr.ReduceCurrentText() == L"高清 2");

        // Current preview completes
        bool clearedNew = mgr.Complete(preview2);
        assert(clearedNew);
        (void)clearedNew;
        assert(mgr.Empty());
    }

    // Test 5: CloseDrain priority over pending saves
    {
        OverlayLeaseManager mgr;
        auto saveLease = mgr.Begin(OverlayLeaseKind::UserSaveAction, 301u, L"正在保存…");
        auto closeDrain = mgr.Begin(OverlayLeaseKind::CloseDrain, 1u, L"正在完成保存后关闭…");

        // CloseDrain priority (4) > Save priority (3)
        assert(mgr.ReduceCurrentText() == L"正在完成保存后关闭…");

        // Save completes
        mgr.Complete(saveLease);
        assert(mgr.ReduceCurrentText() == L"正在完成保存后关闭…");

        // Drain completes
        mgr.Complete(closeDrain);
        assert(mgr.Empty());
    }

    // Test 6: Folder refresh completion does not clear foreground or save
    {
        OverlayLeaseManager mgr;
        auto saveLease = mgr.Begin(OverlayLeaseKind::UserSaveAction, 401u, L"正在导出…");
        auto refreshLease = mgr.Begin(OverlayLeaseKind::FolderRefresh, 501u, L"正在刷新文件夹…");

        assert(mgr.ReduceCurrentText() == L"正在导出…");

        // Refresh completes
        mgr.Complete(refreshLease);
        assert(mgr.ReduceCurrentText() == L"正在导出…");

        mgr.Complete(saveLease);
        assert(mgr.Empty());
    }

    // Test 7: Failure / Cancel / Shutdown
    {
        OverlayLeaseManager mgr;
        auto l1 = mgr.Begin(OverlayLeaseKind::ForegroundLoad, 1u, L"加载中…");
        auto l2 = mgr.Begin(OverlayLeaseKind::UserSaveAction, 2u, L"保存中…");
        assert(!mgr.Empty());
        (void)l1;
        (void)l2;

        mgr.Shutdown();
        assert(mgr.Empty());
        assert(mgr.ReduceCurrentText().empty());

        // Subsequent begin fails after shutdown
        auto l3 = mgr.Begin(OverlayLeaseKind::ForegroundLoad, 3u, L"加载中…");
        assert(!l3.Valid());
        assert(mgr.Empty());
    }

    // Test 8: Multiple pending saves aggregate update
    {
        OverlayLeaseManager mgr;
        auto save1 = mgr.Begin(OverlayLeaseKind::UserSaveAction, 1001u, L"正在保存 (剩余 2 项)…");
        assert(mgr.ReduceCurrentText() == L"正在保存 (剩余 2 项)…");

        // Aggregated update for remaining == 1
        mgr.Update(save1, L"正在保存 (剩余 1 项)…");
        assert(mgr.ReduceCurrentText() == L"正在保存 (剩余 1 项)…");

        // Finished
        mgr.Complete(save1);
        assert(mgr.Empty());
    }

    std::cout << "ALL OVERLAY LEASE TESTS PASSED!\n";
    return 0;
}
