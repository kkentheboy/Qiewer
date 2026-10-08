#include "edit_session.h"
#include "restore_artifact_cache.h"
#include <algorithm>
#include <atomic>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
using namespace fasticc;
static bool TestChromaSessionReplay() {
    DecodedImage source;
    source.width = source.sourceWidth = 64u;
    source.height = source.sourceHeight = 48u;
    source.srgbPixels.resize(64u * 48u * 4u);
    for (unsigned y = 0; y < 48u; ++y) {
        for (unsigned x = 0; x < 64u; ++x) {
            const auto offset = (y * 64u + x) * 4u;
            source.srgbPixels[offset] = static_cast<unsigned char>(y * 3u);
            source.srgbPixels[offset + 1u] = static_cast<unsigned char>(255u - x * 3u);
            source.srgbPixels[offset + 2u] = static_cast<unsigned char>(x * 4u);
            source.srgbPixels[offset + 3u] = 255u;
        }
    }
    EditSessionState before;
    before.color.exposureEv = 0.2f;
    before.crop.enabled = true;
    before.crop.left = 0.125f;
    before.crop.right = 0.875f;
    before.crop.top = 0.125f;
    before.crop.bottom = 0.875f;
    before.crop.flipHorizontal = true;
    AnnotationObject annotation;
    annotation.tool = RedactToolKind::Rectangle;
    annotation.effect = RedactEffectKind::SolidWhite;
    annotation.points = {{0.35f, 0.3f}, {0.5f, 0.45f}};
    before.annotation.Add(annotation);
    auto input = RenderEditSession(source, before);
    if (!input) { std::cerr << "Chroma replay failure at check 29\n"; return false; }
    EditOperation operation;
    operation.kind = EditOperationKind::ChromaKey;
    operation.chromaSample = SampleChromaColor(*input, 0u, 0u);
    operation.chromaMode = ChromaKeySelectionMode::Global;
    operation.tolerance = 35;
    operation.seedU = operation.seedV = 0.0f;
    ChromaKeyOptions options;
    options.tolerance = operation.tolerance;
    options.hasSeed = true;
    auto expected = ApplyChromaKey(*input, operation.chromaSample, operation.chromaMode, options);
    EditSessionState keyed;
    keyed.renderBaseState = std::make_shared<const EditSessionState>(before);
    keyed.mask.AppendChromaOperation(operation);
    auto rendered = RenderEditSession(source, keyed);
    if (!expected || !rendered || expected->width != rendered->width ||
        expected->height != rendered->height || expected->srgbPixels != rendered->srgbPixels) { std::cerr << "Chroma replay failure at check 45\n"; return false; }

    // Alpha-only reconstruction loses edge RGB. This fixture must expose that
    // failure, rather than merely asserting that semantic payload is present.
    EditSessionState alphaOnly;
    auto& alpha = alphaOnly.mask.MutableAlpha(expected->width, expected->height);
    for (std::size_t i = 0; i < alpha.size(); ++i) alpha[i] = expected->srgbPixels[i * 4u + 3u];
    const auto alphaRendered = RenderEditSession(*input, alphaOnly);
    if (!alphaRendered || alphaRendered->srgbPixels == expected->srgbPixels) { std::cerr << "Chroma replay failure at check 53\n"; return false; }

    auto& additionalAlpha = keyed.mask.MutableAlpha(expected->width, expected->height);
    std::fill(additionalAlpha.begin(), additionalAlpha.end(), 255u);
    additionalAlpha.back() = 0u;
    auto manuallyMasked = RenderEditSession(source, keyed);
    if (!manuallyMasked || manuallyMasked->srgbPixels.back() != 0u) { std::cerr << "Chroma replay failure at check 59\n"; return false; }
    if (!std::equal(expected->srgbPixels.begin(), expected->srgbPixels.end() - 4,
                    manuallyMasked->srgbPixels.begin())) { std::cerr << "Chroma replay failure at check 61\n"; return false; }
    keyed.mask.alpha.reset();

    // Contiguous Add/Subtract shares the original group baseline, just as the
    // previous production recipe path did. Compare pixels, not helper tokens.
    operation.chromaCombineMode = ChromaKeyCombineMode::Subtract;
    keyed.mask.AppendChromaOperation(operation);
    EditRecipe legacy;
    legacy.operations = keyed.mask.chromaOperations;
    expected = ApplyEditRecipe(*input, legacy);
    rendered = RenderEditSession(source, keyed);
    if (!expected || !rendered || expected->srgbPixels != rendered->srgbPixels) { std::cerr << "Chroma replay failure at check 72\n"; return false; }

    DocumentSession session;
    session.Begin(source.width, source.height);
    session.State() = before;
    session.Checkpoint(L"crop and annotation");
    session.MarkSaved();
    session.State() = keyed;
    session.Checkpoint(L"chroma");
    if (!session.Undo() || !PersistentEquivalent(session.State(), before)) { std::cerr << "Chroma replay failure at check 81\n"; return false; }
    if (!session.Redo() || !PersistentEquivalent(session.State(), keyed)) { std::cerr << "Chroma replay failure at check 82\n"; return false; }
    ClearSessionMasks(session.State());
    if (!PersistentEquivalent(session.State(), before) || session.HasUnsavedChanges()) { std::cerr << "Chroma replay failure at check 84\n"; return false; }
    EditSessionState workspaceInput = before;
    workspaceInput.crop = {};
    workspaceInput.annotation = {};
    EditSessionState workspaceKeyed;
    workspaceKeyed.renderBaseState = std::make_shared<const EditSessionState>(workspaceInput);
    workspaceKeyed.crop = before.crop;
    workspaceKeyed.annotation = before.annotation;
    workspaceKeyed.mask.AppendChromaOperation(operation);
    ClearSessionMasks(workspaceKeyed);
    if (!PersistentEquivalent(workspaceKeyed, before)) {
        std::cerr << "Chroma clear changed saved workspace crop/annotation state\n";
        return false;
    }
    std::cout << "PASS Chroma RGB/crop/annotation replay, manual mask, Add/Subtract and saved Undo/Redo\n";
    return true;
}
int main(){
    bool ok=TestChromaSessionReplay(); EditSession s; s.Begin(4000,3000);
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
    // Modal tools retain a stable node ID rather than a numeric index. The
    // old crop node (3) was discarded by the branch rewrite, while node 2
    // remains addressable regardless of its current numeric position.
    ok &= s.JumpToHistoryNode(2u) && s.CurrentHistoryNodeId()==2u &&
        s.CurrentHistoryIndex()==1u && s.State().color.exposureEv==0.5f;
    ok &= !s.JumpToHistoryNode(3u) && s.CurrentHistoryNodeId()==2u;
    ok &= s.JumpToHistoryNode(5u) && s.CurrentHistoryNodeId()==5u &&
        s.State().color.contrast==20.0f;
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

    // Typed Restore execution keeps SDK degradation visible to an opted-in
    // preview caller. Exact-source fallback is composeable, but it cannot be
    // mistaken for a successful artifact and legacy callers without a result
    // sink fail closed.
    DecodedImage degradedSource = restoreSource;
    for (std::size_t offset = 3u; offset < degradedSource.srgbPixels.size(); offset += 4u) {
        degradedSource.srgbPixels[offset] = 0u;
    }
    RestoreExecutionService typedRestoreService;
    AutoOptimizeComponentsResult typedComponents;
    restoreError.clear();
    const auto degradedPreview = ApplyAutoOptimizeSplit(
        degradedSource, restoreActivePlan, 0.35f, 0.65f, {}, false,
        &typedRestoreService, &restoreError, &typedComponents);
    ok &= degradedPreview != nullptr && typedComponents.requested &&
        typedComponents.status == RestoreSdkRunStatus::Failed &&
        typedComponents.degraded && typedComponents.HasComponents() &&
        !typedComponents.ArtifactEligible() && restoreError.empty();
    restoreError.clear();
    ok &= !ApplyAutoOptimizeSplit(
        degradedSource, restoreActivePlan, 0.35f, 0.65f, {}, false,
        &typedRestoreService, &restoreError, nullptr) && !restoreError.empty();

    EditSessionRenderResult degradedRenderResult;
    EditSession degradedRenderSession;
    degradedRenderSession.Begin(4u, 4u);
    degradedRenderSession.State().autoOptimize.enabled = true;
    degradedRenderSession.State().autoOptimize.planValid = true;
    degradedRenderSession.State().autoOptimize.plan = restoreActivePlan;
    restoreError.clear();
    const auto degradedRendered = RenderEditSession(
        degradedSource, degradedRenderSession.State(), {}, {}, &restoreError,
        &typedRestoreService, &degradedRenderResult);
    ok &= degradedRendered != nullptr && degradedRenderResult.restoreRequested &&
        degradedRenderResult.restoreStatus == RestoreSdkRunStatus::Failed &&
        degradedRenderResult.restoreDegraded &&
        !degradedRenderResult.restoreArtifactEligible && restoreError.empty();
    restoreError.clear();
    ok &= !RenderEditSession(
        degradedSource, degradedRenderSession.State(), {}, {}, &restoreError,
        &typedRestoreService, nullptr) && !restoreError.empty();
    EditSessionState degradedNestedState = degradedRenderSession.State();
    EditSessionState degradedOuterState;
    degradedOuterState.renderBaseState =
        std::make_shared<const EditSessionState>(degradedNestedState);
    restoreError.clear();
    ok &= !RenderEditSession(
        degradedSource, degradedOuterState, {}, {}, &restoreError,
        &typedRestoreService, nullptr) && !restoreError.empty();

    EditRecipe degradedRecipe;
    EditOperation degradedOperation;
    degradedOperation.kind = EditOperationKind::AutoOptimize;
    degradedOperation.autoPlan = restoreActivePlan;
    degradedOperation.luminanceStrength = 0.35f;
    degradedOperation.colorStrength = 0.65f;
    degradedRecipe.Append(degradedOperation);
    AutoOptimizeComponentsResult recipeExecution;
    restoreError.clear();
    const auto degradedRecipePreview = ApplyEditRecipe(
        degradedSource, degradedRecipe, {}, &restoreError,
        &typedRestoreService, &recipeExecution);
    ok &= degradedRecipePreview != nullptr && recipeExecution.requested &&
        recipeExecution.status == RestoreSdkRunStatus::Failed &&
        recipeExecution.degraded && restoreError.empty();
    restoreError.clear();
    ok &= !ApplyEditRecipe(
        degradedSource, degradedRecipe, {}, &restoreError,
        &typedRestoreService, nullptr) && !restoreError.empty();

    // Runtime artifact metadata is attached to the existing semantic state
    // without creating a history entry, changing revision/stateVersion, or
    // making a saved state dirty. The matching undo entry and saved snapshot
    // receive the same immutable semantic reference; a different color state
    // in the redo branch remains untouched.
    DocumentSession metadataSession;
    metadataSession.Begin(64u, 64u);
    metadataSession.State().autoOptimize.enabled = true;
    metadataSession.State().autoOptimize.planValid = true;
    metadataSession.State().autoOptimize.plan.restoreEngineActive = true;
    ok &= metadataSession.Checkpoint(L"Restore metadata state");
    metadataSession.MarkSaved();
    metadataSession.State().color.exposureEv = 0.2f;
    ok &= metadataSession.Checkpoint(L"Later color state");
    ok &= metadataSession.Undo();
    const auto metadataHistorySize = metadataSession.History().size();
    const auto metadataRevision = metadataSession.Revision();
    const auto metadataStateVersion = metadataSession.StateVersion();
    const RestoreArtifactRef metadataRef{71u, 11u, 17u,
        kRestoreArtifactEngineVersion, 1u, 101u};
    RestoreDiagnostics metadataDiagnostics;
    metadataDiagnostics.backend = "cpu";
    metadataDiagnostics.totalMs = 12.5;
    ok &= metadataSession.AttachRestoreRuntimeMetadata(metadataRef, metadataDiagnostics);
    ok &= metadataSession.History().size() == metadataHistorySize &&
        metadataSession.Revision() == metadataRevision &&
        metadataSession.StateVersion() == metadataStateVersion &&
        !metadataSession.HasUnsavedChanges();
    const auto& metadataCurrent = static_cast<const DocumentSession&>(metadataSession).State();
    ok &= metadataCurrent.autoOptimize.restoreArtifact == metadataRef &&
        metadataCurrent.autoOptimize.plan.restoreArtifact == metadataRef;
    ok &= metadataSession.Redo() && metadataSession.HasUnsavedChanges();
    ok &= metadataSession.Undo() && !metadataSession.HasUnsavedChanges();
    const auto clearRevision = metadataSession.Revision();
    const auto clearStateVersion = metadataSession.StateVersion();
    ok &= metadataSession.ClearRestoreRuntimeMetadata() &&
        metadataSession.Revision() == clearRevision &&
        metadataSession.StateVersion() == clearStateVersion &&
        !metadataSession.HasUnsavedChanges();
    const auto& clearedMetadata = static_cast<const DocumentSession&>(metadataSession).State();
    ok &= !clearedMetadata.autoOptimize.restoreArtifact.Valid() &&
        !clearedMetadata.autoOptimize.plan.restoreArtifact.Valid();
    DocumentSession nonCanonicalMetadata;
    nonCanonicalMetadata.Begin(64u, 64u);
    nonCanonicalMetadata.State().autoOptimize.enabled = true;
    nonCanonicalMetadata.State().autoOptimize.planValid = true;
    nonCanonicalMetadata.State().autoOptimize.plan.restoreEngineActive = true;
    nonCanonicalMetadata.State().renderBaseState =
        std::make_shared<const EditSessionState>();
    ok &= !nonCanonicalMetadata.AttachRestoreRuntimeMetadata(metadataRef, metadataDiagnostics);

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
    // Production FlipCurrent historically left enabled=true after the inverse
    // flip.  A full-frame, zero-rotation crop is still the canonical identity
    // and must compare equal to the default state for history/dirty purposes.
    CropTransformState productionIdentity{};
    productionIdentity.enabled = true;
    ok &= productionIdentity.IsIdentity() && CropStateEqual(productionIdentity, CropTransformState{});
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

    EditSession productionFlip;
    productionFlip.Begin(100, 100);
    productionFlip.State().crop.flipHorizontal = true;
    productionFlip.State().crop.enabled = true;
    ok &= productionFlip.Checkpoint(L"生产水平翻转");
    productionFlip.State().crop.flipHorizontal = false;
    // Keep enabled=true as the production handler did; canonical comparison
    // must still recognize the returned full-frame identity.
    ok &= productionFlip.Checkpoint(L"生产水平翻转");
    ok &= !productionFlip.HasUnsavedChanges();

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
