#include "edit_session.h"
#include "restore_artifact_cache.h"
#include <atomic>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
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

    restore.State().autoOptimize.restoreArtifact = RestoreArtifactRef{17u, 11u, 7u, 1u, 1u, 99u};
    ok &= restore.Checkpoint(L"Restore artifact A");
    restore.MarkSaved();
    restore.State().autoOptimize.restoreArtifact = RestoreArtifactRef{18u, 11u, 7u, 1u, 1u, 100u};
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
    ok &= artifactHit && artifactHit->ref == artifactRef && artifactHit->luminance != artifactLum;

    // Runtime ids are not semantic identity. Different ids with the same
    // source/revision/engine/color-contract/signature must remain history- and
    // render-equivalent even when the runtime ids differ.
    const RestoreArtifactRef semanticA{17u, 11u, 7u, 1u, 1u, 99u};
    const RestoreArtifactRef semanticB{18u, 11u, 7u, 1u, 1u, 99u};
    const RestoreArtifactRef semanticSourceChange{18u, 12u, 7u, 1u, 1u, 99u};
    const RestoreArtifactRef semanticSignatureChange{18u, 11u, 7u, 1u, 1u, 100u};
    const RestoreArtifactRef semanticEngineChange{18u, 11u, 7u, 2u, 1u, 99u};
    const RestoreArtifactRef semanticColorContractChange{18u, 11u, 7u, 1u, 2u, 99u};
    ok &= RestoreArtifactSemanticEqual(semanticA, semanticB);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticSourceChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticSignatureChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticEngineChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticColorContractChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, RestoreArtifactRef{});
    ok &= RestoreArtifactSemanticEqual(RestoreArtifactRef{}, RestoreArtifactRef{});
    EditSessionState semanticStateA{};
    EditSessionState semanticStateB{};
    semanticStateA.autoOptimize.enabled = semanticStateB.autoOptimize.enabled = true;
    semanticStateA.autoOptimize.planValid = semanticStateB.autoOptimize.planValid = true;
    semanticStateA.autoOptimize.plan.restoreEngineActive = semanticStateB.autoOptimize.plan.restoreEngineActive = true;
    semanticStateA.autoOptimize.restoreArtifact = semanticA;
    semanticStateB.autoOptimize.restoreArtifact = semanticB;
    ok &= HistoryEquivalent(semanticStateA, semanticStateB);
    ok &= PersistentEquivalent(semanticStateA, semanticStateB);
    semanticStateB.autoOptimize.restoreArtifact = semanticSourceChange;
    ok &= !HistoryEquivalent(semanticStateA, semanticStateB);
    ok &= !PersistentEquivalent(semanticStateA, semanticStateB);
    semanticStateB.autoOptimize.restoreArtifact = semanticSignatureChange;
    ok &= !HistoryEquivalent(semanticStateA, semanticStateB);

    AutoOptimizeState renderA{};
    AutoOptimizeState renderB{};
    renderA.enabled = renderB.enabled = true;
    renderA.planValid = renderB.planValid = true;
    renderA.plan.restoreEngineActive = renderB.plan.restoreEngineActive = true;
    renderA.restoreArtifact = semanticA;
    renderB.restoreArtifact = semanticB;
    ok &= BuildAutoOptimizeRenderKey(renderA, 7u) == BuildAutoOptimizeRenderKey(renderB, 7u);
    renderB.restoreArtifact = semanticSourceChange;
    ok &= BuildAutoOptimizeRenderKey(renderA, 7u) != BuildAutoOptimizeRenderKey(renderB, 7u);
    renderB.restoreArtifact = semanticColorContractChange;
    ok &= BuildAutoOptimizeRenderKey(renderA, 7u) != BuildAutoOptimizeRenderKey(renderB, 7u);

    // Restore execution is composition-owned: a Restore plan with no service
    // is an explicit caller-contract failure, while legacy plans preserve
    // their existing no-service behavior.
    DecodedImage restoreSource;
    restoreSource.width = 4u;
    restoreSource.height = 4u;
    restoreSource.srgbPixels.assign(64u, 127u);
    for (std::size_t offset = 3u; offset < restoreSource.srgbPixels.size(); offset += 4u) {
        restoreSource.srgbPixels[offset] = 255u;
    }
    AutoOptimizePlan restoreActivePlan;
    restoreActivePlan.restoreEngineActive = true;
    std::wstring restoreError;
    ok &= !ApplyAutoOptimizeSplit(
        restoreSource, restoreActivePlan, 1.0f, 1.0f, {}, false, nullptr, &restoreError);
    ok &= restoreError == L"Restore 自动优化需要由 ViewerApp 持有的 RestoreExecutionService。";
    EditSession restoreNullService;
    restoreNullService.Begin(4u, 4u);
    restoreNullService.State().autoOptimize.enabled = true;
    restoreNullService.State().autoOptimize.planValid = true;
    restoreNullService.State().autoOptimize.plan.restoreEngineActive = true;
    restoreError.clear();
    ok &= !RenderEditSession(
        restoreSource, restoreNullService.State(), {}, {}, &restoreError, nullptr);
    ok &= restoreError == L"Restore 自动优化需要由 ViewerApp 持有的 RestoreExecutionService。";
    EditSession legacyNullService;
    legacyNullService.Begin(4u, 4u);
    legacyNullService.State().color.exposureEv = 0.25f;
    restoreError.clear();
    ok &= RenderEditSession(
        restoreSource, legacyNullService.State(), {}, {}, &restoreError, nullptr) != nullptr;
    ok &= restoreError.empty();

    // Explicit intent remains authoritative even when every value equals its
    // neutral default; it must not fall back to the legacy scalar view.
    EditSessionState explicitIntent{};
    explicitIntent.autoOptimize.intentValid = true;
    explicitIntent.autoOptimize.intent = AutoOptimizeIntent{false, 1.0f, 1.0f, 1.0f};
    explicitIntent.autoOptimize.enabled = true;
    explicitIntent.autoOptimize.strength = 0.5f;
    EditSessionState legacyIntent = explicitIntent;
    legacyIntent.autoOptimize.intentValid = false;
    ok &= !HistoryEquivalent(explicitIntent, legacyIntent);

    // Same semantic key is immutable, while a different key gets a new
    // runtime id. Find(ref) also rejects a matching id with wrong semantics.
    artifactCache.Clear();
    auto firstLum = std::make_shared<DecodedImage>();
    auto firstColor = std::make_shared<DecodedImage>();
    firstLum->srgbPixels = {1u, 2u, 3u, 4u};
    firstColor->srgbPixels = {5u, 6u, 7u, 8u};
    const auto immutableRef = artifactCache.Store(artifactKey, firstLum, firstColor);
    firstLum->srgbPixels[0] = 99u;
    firstColor->srgbPixels[0] = 88u;
    const auto frozenHit = artifactCache.Find(immutableRef);
    ok &= frozenHit && frozenHit->luminance != firstLum && frozenHit->color != firstColor &&
        frozenHit->luminance->srgbPixels[0] == 1u && frozenHit->color->srgbPixels[0] == 5u;
    auto matchingLum = std::make_shared<DecodedImage>();
    auto matchingColor = std::make_shared<DecodedImage>();
    matchingLum->srgbPixels = {1u, 2u, 3u, 4u};
    matchingColor->srgbPixels = {5u, 6u, 7u, 8u};
    bool matchingDeterminismMismatch = true;
    ok &= artifactCache.Store(artifactKey, matchingLum, matchingColor,
        &matchingDeterminismMismatch).artifactId == immutableRef.artifactId;
    ok &= !matchingDeterminismMismatch;
    auto replacementLum = std::make_shared<DecodedImage>();
    auto replacementColor = std::make_shared<DecodedImage>();
    replacementLum->srgbPixels = {9u, 9u, 9u, 9u};
    replacementColor->srgbPixels = {10u, 10u, 10u, 10u};
    bool determinismMismatch = false;
    ok &= artifactCache.Store(artifactKey, replacementLum, replacementColor, &determinismMismatch).artifactId == immutableRef.artifactId;
    ok &= determinismMismatch;
    const auto immutableHit = artifactCache.Find(immutableRef);
    ok &= immutableHit && immutableHit->luminance->srgbPixels[0] == 1u &&
        immutableHit->color->srgbPixels[0] == 5u;
    ok &= !artifactCache.Find(RestoreArtifactRef{
        immutableRef.artifactId, immutableRef.sourceIdentity, 999u,
        immutableRef.engineVersion, immutableRef.inputColorContractVersion,
        immutableRef.renderSignature});
    auto animatedLum = std::make_shared<DecodedImage>();
    auto animatedColor = std::make_shared<DecodedImage>();
    animatedLum->animationSrgbFrames = {{1u, 2u, 3u, 4u}};
    ok &= !artifactCache.Store(artifactKey, animatedLum, animatedColor).Valid();
    const auto secondKey = RestoreArtifactCache::MakeKey(12u, 7u, 1u, 0.5f, 0.8f, 0.9f);
    const auto secondRef = artifactCache.Store(secondKey, firstLum, firstColor);
    ok &= secondRef.Valid() && secondRef.artifactId != immutableRef.artifactId;
    artifactCache.SetBudgetBytes(8u);
    ok &= artifactCache.UsageBytes() <= 8u && artifactCache.Size() == 1u;
    artifactCache.Clear();
    ok &= !artifactCache.Find(secondRef);
    const auto afterClearRef = artifactCache.Store(artifactKey, firstLum, firstColor);
    ok &= afterClearRef.Valid() && afterClearRef.artifactId != immutableRef.artifactId;

    // LRU ordering is based on successful Find/Store use, not unordered-map
    // iteration. Touch A, then trim three entries to two: B is the victim.
    artifactCache.Clear();
    artifactCache.SetBudgetBytes(1024u * 1024u);
    const auto keyA = RestoreArtifactCache::MakeKey(101u, 1u, 1u, 1.0f, 1.0f, 1.0f);
    const auto keyB = RestoreArtifactCache::MakeKey(102u, 1u, 1u, 1.0f, 1.0f, 1.0f);
    const auto keyC = RestoreArtifactCache::MakeKey(103u, 1u, 1u, 1.0f, 1.0f, 1.0f);
    const auto refA = artifactCache.Store(keyA, firstLum, firstColor);
    const auto refB = artifactCache.Store(keyB, firstLum, firstColor);
    const auto refC = artifactCache.Store(keyC, firstLum, firstColor);
    ok &= static_cast<bool>(artifactCache.Find(keyA));
    artifactCache.Trim(2u);
    ok &= artifactCache.Find(refA) && artifactCache.Find(refC) && !artifactCache.Find(refB);

    // Internal locking must make mixed operations safe and leave accounting
    // consistent. The test intentionally uses independent keys per worker.
    artifactCache.Clear();
    artifactCache.SetBudgetBytes(1024u * 1024u);
    std::atomic<bool> concurrentOk{true};
    std::vector<std::thread> workers;
    for (std::uint64_t worker = 0u; worker < 4u; ++worker) {
        workers.emplace_back([&artifactCache, &concurrentOk, worker]() {
            for (std::uint64_t item = 0u; item < 32u; ++item) {
                const auto key = RestoreArtifactCache::MakeKey(
                    1000u + worker * 100u + item, 2u, 1u, 1.0f, 1.0f, 1.0f);
                auto luminance = std::make_shared<DecodedImage>();
                auto color = std::make_shared<DecodedImage>();
                luminance->srgbPixels.resize(16u, 1u);
                color->srgbPixels.resize(16u, 2u);
                const auto ref = artifactCache.Store(key, std::move(luminance), std::move(color));
                if (!ref.Valid() || !artifactCache.Find(ref)) concurrentOk.store(false);
                if ((item & 7u) == 0u) artifactCache.TrimToBytes(1024u * 1024u);
            }
        });
    }
    for (auto& worker : workers) worker.join();
    ok &= concurrentOk.load() && artifactCache.UsageBytes() <= artifactCache.BudgetBytes();

    // A single artifact larger than the soft budget remains available; a
    // repeated Store of the same key must not evict and immediately recompute it.
    artifactCache.Clear();
    artifactCache.SetBudgetBytes(8u);
    auto oversizedLum = std::make_shared<DecodedImage>();
    auto oversizedColor = std::make_shared<DecodedImage>();
    oversizedLum->srgbPixels.resize(16u, 3u);
    oversizedColor->srgbPixels.resize(16u, 4u);
    const auto oversizedRef = artifactCache.Store(keyA, oversizedLum, oversizedColor);
    ok &= oversizedRef.Valid() && artifactCache.Size() == 1u && artifactCache.UsageBytes() > 8u;
    ok &= artifactCache.Store(keyA, firstLum, firstColor).artifactId == oversizedRef.artifactId;
    ok &= artifactCache.Find(oversizedRef) != nullptr;

    // C2: CropTransformState flips & point mapping
    CropTransformState cropFlip{};
    ok &= cropFlip.IsIdentity();
    cropFlip.flipHorizontal = true;
    cropFlip.flipVertical = true;
    ok &= !cropFlip.IsIdentity();
    CropTransformState cropFlip2 = cropFlip;
    ok &= CropStateEqual(cropFlip, cropFlip2);
    cropFlip2.flipHorizontal = false;
    ok &= !CropStateEqual(cropFlip, cropFlip2);
    const auto mappedOrig = MapRenderedPointToOriginal(0.2f, 0.3f, cropFlip);
    const auto mappedBack = MapOriginalPointToRendered(mappedOrig.u, mappedOrig.v, cropFlip);
    ok &= std::fabs(mappedBack.u - 0.2f) < 1e-4f && std::fabs(mappedBack.v - 0.3f) < 1e-4f;

    // C2: Session reversible flips & inverts (clean toggle-back)
    EditSession sessionFlip;
    sessionFlip.Begin(100, 100);
    ok &= !sessionFlip.HasUnsavedChanges();
    sessionFlip.State().crop.flipHorizontal = true;
    ok &= sessionFlip.Checkpoint(L"水平翻转");
    ok &= sessionFlip.HasUnsavedChanges();
    sessionFlip.State().crop.flipHorizontal = false;
    ok &= sessionFlip.Checkpoint(L"水平翻转");
    ok &= !sessionFlip.HasUnsavedChanges();

    sessionFlip.State().color.invert = true;
    ok &= sessionFlip.Checkpoint(L"反相");
    ok &= sessionFlip.HasUnsavedChanges();
    sessionFlip.State().color.invert = false;
    ok &= sessionFlip.Checkpoint(L"反相");
    ok &= !sessionFlip.HasUnsavedChanges();

    // C2: S1/S2 late save completion & undo semantics
    EditSession sessionSave;
    sessionSave.Begin(100, 100);
    sessionSave.State().color.exposureEv = 1.0f;
    ok &= sessionSave.Checkpoint(L"S1");
    const auto stateS1 = sessionSave.State();
    const auto revS1 = sessionSave.Revision();
    sessionSave.State().color.exposureEv = 2.0f;
    ok &= sessionSave.Checkpoint(L"S2");
    ok &= sessionSave.HasUnsavedChanges();

    // Late completion of S1 save: current state is S2, so must remain dirty!
    sessionSave.MarkSavedState(stateS1, revS1);
    ok &= sessionSave.HasUnsavedChanges();

    // Undo back to S1: matches saved state, so clean!
    ok &= sessionSave.Undo();
    ok &= !sessionSave.HasUnsavedChanges();

    // Redo to S2: dirty again!
    ok &= sessionSave.Redo();
    ok &= sessionSave.HasUnsavedChanges();

    if(!ok){std::cerr<<"edit history self-test FAILED\n";return 1;} std::cout<<"edit history self-test PASSED\n"; return 0;
}
