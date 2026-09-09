#include "edit_session.h"
#include "restore_artifact_cache.h"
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

    // Restore diagnostics are SDK provenance, not replay inputs. They cannot
    // create undo entries or make a saved recipe dirty.
    EditSession restore; restore.Begin(64,64);
    auto& autoState=restore.State().autoOptimize;
    autoState.enabled=true;
    autoState.planValid=true;
    autoState.plan.restoreEngineActive=true;
    ok &= restore.Checkpoint(L"Restore baseline");
    restore.MarkSaved();
    const auto expectDiagnosticOnly=[&](const wchar_t* label, auto mutate){
        const auto before=restore.History().size();
        mutate(restore.State().autoOptimize.plan);
        const bool changed=restore.Checkpoint(label);
        ok &= !changed && restore.History().size()==before && !restore.HasUnsavedChanges();
    };
    expectDiagnosticOnly(L"scene active", [](AutoOptimizePlan& p){ p.sceneActive=!p.sceneActive; });
    expectDiagnosticOnly(L"scene coverage", [](AutoOptimizePlan& p){ p.sceneCoverage+=0.25f; });
    expectDiagnosticOnly(L"scene strength", [](AutoOptimizePlan& p){ p.sceneStrength+=0.25f; });
    expectDiagnosticOnly(L"linear gains active", [](AutoOptimizePlan& p){ p.linearGainsActive=!p.linearGainsActive; });
    expectDiagnosticOnly(L"linear gain", [](AutoOptimizePlan& p){ p.linearGains[0]+=0.125f; });
    expectDiagnosticOnly(L"chroma nr active", [](AutoOptimizePlan& p){ p.chromaNrActive=!p.chromaNrActive; });
    expectDiagnosticOnly(L"chroma nr strength", [](AutoOptimizePlan& p){ p.chromaNrStrength+=0.125f; });
    expectDiagnosticOnly(L"chroma noise p90", [](AutoOptimizePlan& p){ p.chromaNoiseP90+=0.125f; });
    expectDiagnosticOnly(L"guide luma noise p90", [](AutoOptimizePlan& p){ p.guideLumaNoiseP90+=0.125f; });
    expectDiagnosticOnly(L"guide dark fraction", [](AutoOptimizePlan& p){ p.guideDarkFraction+=0.125f; });
    {
        const auto before = restore.History().size();
        restore.State().autoOptimize.restoreDiagnostics.backend = "cuda";
        restore.State().autoOptimize.restoreDiagnostics.totalMs = 42.0;
        ok &= !restore.Checkpoint(L"Restore backend diagnostics") &&
            restore.History().size() == before && !restore.HasUnsavedChanges();
    }
    const auto expectIntentChange=[&](const wchar_t* label, auto mutate){
        const auto before=restore.History().size();
        mutate(restore.State().autoOptimize);
        const bool changed=restore.Checkpoint(label);
        ok &= changed && restore.History().size()==before+1u && restore.HasUnsavedChanges();
        restore.MarkSaved();
    };
    expectIntentChange(L"correction strength", [](AutoOptimizeState& s){ s.strength-=0.10f; });
    expectIntentChange(L"saturation strength", [](AutoOptimizeState& s){ s.colorStrength-=0.10f; });
    expectIntentChange(L"denoise strength", [](AutoOptimizeState& s){ s.luminanceStrength-=0.10f; });

    restore.State().autoOptimize.restoreArtifact = RestoreArtifactRef{17u, 7u, 1u, 99u};
    ok &= restore.Checkpoint(L"Restore artifact A");
    restore.MarkSaved();
    restore.State().autoOptimize.restoreArtifact = RestoreArtifactRef{18u, 7u, 1u, 100u};
    ok &= restore.Checkpoint(L"Restore artifact B") && restore.HasUnsavedChanges();

    // The legacy path does use its plan as renderer input, so its plan changes
    // must still create history and persistence changes.
    EditSession legacy; legacy.Begin(64,64);
    auto& legacyState=legacy.State().autoOptimize;
    legacyState.enabled=true; legacyState.planValid=true;
    ok &= legacy.Checkpoint(L"legacy baseline");
    legacy.MarkSaved();
    legacy.State().autoOptimize.plan.blackPoint=0.10f;
    ok &= legacy.Checkpoint(L"legacy black point") && legacy.HasUnsavedChanges();

    // Render identity is a separate seam: diagnostics do not invalidate a
    // Restore render, while user strengths, source revision, and legacy
    // renderer inputs do.
    AutoOptimizeState renderState;
    renderState.enabled = true;
    renderState.planValid = true;
    renderState.strength = 1.0f;
    renderState.luminanceStrength = 1.0f;
    renderState.colorStrength = 1.0f;
    renderState.plan.restoreEngineActive = true;
    renderState.plan.mode = "restore_sdk_1_1";
    const auto restoreRenderKey = BuildAutoOptimizeRenderKey(renderState, 7u);
    renderState.plan.sceneCoverage = 0.75f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 7u) == restoreRenderKey;
    renderState.colorStrength = 0.90f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 7u) != restoreRenderKey;
    renderState.colorStrength = 1.0f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 8u) != restoreRenderKey;
    renderState.plan.restoreEngineActive = false;
    renderState.plan.blackPoint = 0.10f;
    const auto legacyRenderKey = BuildAutoOptimizeRenderKey(renderState, 7u);
    renderState.plan.blackPoint = 0.20f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 7u) != legacyRenderKey;

    RestoreArtifactCache artifactCache;
    const auto artifactKey = RestoreArtifactCache::MakeKey(11u, 7u, 1u, 0.5f, 0.8f, 0.9f);
    auto artifactLum = std::make_shared<DecodedImage>();
    auto artifactColor = std::make_shared<DecodedImage>();
    const auto artifactRef = artifactCache.Store(artifactKey, artifactLum, artifactColor);
    ok &= artifactRef.Valid() && artifactCache.Size() == 1u;
    const auto equivalentArtifactKey = RestoreArtifactCache::MakeKey(11u, 7u, 1u, 0.50004f, 0.80004f, 0.90004f);
    const auto artifactHit = artifactCache.Find(equivalentArtifactKey);
    ok &= artifactHit && artifactHit->ref == artifactRef && artifactHit->luminance == artifactLum;

    if(!ok){std::cerr<<"edit history self-test FAILED\n";return 1;} std::cout<<"edit history self-test PASSED\n"; return 0;
}
