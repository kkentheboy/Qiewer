#include "edit_session.h"
#include <iostream>
#include <string>
using namespace fasticc;
int main(){
    bool ok=true; EditSession s; s.Begin(4000,3000);
    ok &= s.CurrentHistoryNodeId() == 1u && s.StateVersion() >= 1u;
    auto h=s.History(); ok &= h.size()==1 && h[0].label==L"原始状态" && h[0].historyNodeId == 1u && s.CurrentHistoryIndex()==0 && !s.CanUndo();
    const auto v0 = s.StateVersion();
    s.State().color.exposureEv=0.5f; ok &= s.Checkpoint(L"曝光 +0.50");
    ok &= s.CurrentHistoryNodeId() == 2u && s.StateVersion() > v0;
    s.State().crop.enabled=true; s.State().crop.left=.1f; s.State().crop.right=.9f; ok &= s.Checkpoint(L"裁剪");
    ok &= s.CurrentHistoryNodeId() == 3u;
    s.State().annotation.revision=1; ok &= s.Checkpoint(L"打码");
    ok &= s.CurrentHistoryNodeId() == 4u;
    h=s.History(); ok &= h.size()==4 && s.CurrentHistoryIndex()==3 && h[1].label==L"曝光 +0.50" && h[1].historyNodeId == 2u && h[3].label==L"打码" && h[3].historyNodeId == 4u;
    const auto vBeforeJump = s.StateVersion();
    ok &= s.JumpToHistory(1); ok &= s.CurrentHistoryIndex()==1 && s.CurrentHistoryNodeId() == 2u && s.StateVersion() > vBeforeJump && s.State().color.exposureEv==0.5f && !s.State().crop.enabled && s.CanRedo();
    ok &= s.Redo(); ok &= s.CurrentHistoryIndex()==2 && s.CurrentHistoryNodeId() == 3u && s.State().crop.enabled;
    ok &= s.Undo(); ok &= s.CurrentHistoryIndex()==1 && s.CurrentHistoryNodeId() == 2u;
    // New edit from old node must discard redo branch.
    s.State().color.contrast=20.0f; ok &= s.Checkpoint(L"对比度 +20");
    h=s.History(); ok &= h.size()==3 && s.CurrentHistoryIndex()==2 && !s.CanRedo() && h.back().label==L"对比度 +20" && h.back().historyNodeId == 5u;
    // Repeated identical checkpoint should not create garbage.
    ok &= !s.Checkpoint(L"重复"); ok &= s.History().size()==3;

    // Mask content identity verification:
    MaskState m1;
    m1.MutableAlpha(32, 32);
    ok &= m1.ContentId() != 0u;
    MaskState m2 = m1;
    ok &= MaskStateEqual(m1, m2);
    m2.MutableAlpha(32, 32);
    ok &= m2.ContentId() != m1.ContentId();
    ok &= !MaskStateEqual(m1, m2);
    m2.Reset();
    ok &= m2.ContentId() == 0u;

    // Restore SDK plan fields that affect rendered pixels must all participate in
    // EditSessionState equality. Otherwise a real plan change can be dropped as
    // an "identical" checkpoint and later preview caches can reuse stale pixels.
    EditSession restore; restore.Begin(64,64);
    auto& autoState=restore.State().autoOptimize;
    autoState.enabled=true;
    autoState.planValid=true;
    autoState.plan.restoreEngineActive=true;
    ok &= restore.Checkpoint(L"Restore baseline");
    const auto expectPlanChange=[&](const wchar_t* label, auto mutate){
        const auto before=restore.History().size();
        mutate(restore.State().autoOptimize.plan);
        const bool changed=restore.Checkpoint(label);
        ok &= changed && restore.History().size()==before+1u;
    };
    expectPlanChange(L"scene active", [](AutoOptimizePlan& p){ p.sceneActive=!p.sceneActive; });
    expectPlanChange(L"scene coverage", [](AutoOptimizePlan& p){ p.sceneCoverage+=0.25f; });
    expectPlanChange(L"scene strength", [](AutoOptimizePlan& p){ p.sceneStrength+=0.25f; });
    expectPlanChange(L"linear gains active", [](AutoOptimizePlan& p){ p.linearGainsActive=!p.linearGainsActive; });
    expectPlanChange(L"linear gain", [](AutoOptimizePlan& p){ p.linearGains[0]+=0.125f; });
    expectPlanChange(L"chroma nr active", [](AutoOptimizePlan& p){ p.chromaNrActive=!p.chromaNrActive; });
    expectPlanChange(L"chroma nr strength", [](AutoOptimizePlan& p){ p.chromaNrStrength+=0.125f; });
    expectPlanChange(L"chroma noise p90", [](AutoOptimizePlan& p){ p.chromaNoiseP90+=0.125f; });
    expectPlanChange(L"guide luma noise p90", [](AutoOptimizePlan& p){ p.guideLumaNoiseP90+=0.125f; });
    expectPlanChange(L"guide dark fraction", [](AutoOptimizePlan& p){ p.guideDarkFraction+=0.125f; });

    if(!ok){std::cerr<<"edit history self-test FAILED\n";return 1;} std::cout<<"edit history self-test PASSED\n"; return 0;
}
