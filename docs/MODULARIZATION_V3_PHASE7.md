# Modularization V3 Phase 7 — Prefetch scheduler behavior API

## Scope
This phase moves speculative-prefetch **behavior**, not just storage ownership, into `ImageCacheRuntime`.

`ImageCacheRuntime` now owns:
- candidate admission/deduplication and queue limits;
- worker wait/take selection and cross-epoch in-flight exclusion;
- begin/complete in-flight ownership;
- thumbnail retry delays and terminal failure state;
- failed sequence-frame accounting;
- prefetch batch-ticket reuse;
- Ready/Failed notification coalescing;
- worker prepare/stop/reset lifecycle;
- new-epoch queue/failure reset while preserving active-worker ownership.

`ViewerApp` still owns policy that is genuinely UI/format-specific:
- deciding which neighboring files/sequence frames should be prefetched;
- actual WIC/RAW/PDF/model thumbnail decode routing;
- monitor ICC profile and thumbnail-image-cache synchronization;
- posting UI messages after the runtime reports success/failure.

## Explicitly deferred
GPU/D2D frame cache mutation and eviction are not part of Phase 7. They remain a separate behavior/API phase because their lifetime is tied to render-target resources.

## Gate result: PASS

Current-environment verification completed after the scheduler move:
- `tools/validate_source.py`: PASS, 151 source files checked.
- portable C++ strict build/run (`-Wall -Wextra -Wpedantic -Werror`): 21/21 PASS.
- registered Python contracts shared with Phase 6: 65 total; Phase 7 result 39 PASS / 26 FAIL. Every one of the 26 FAIL results is also FAIL in the Phase 6 package, so Phase 6 PASS -> Phase 7 FAIL = 0.
- new `QiewerModularizationV3Phase7PrefetchSchedulerContract`: PASS.
- timer/message identity protections remain PASS.
- `QiewerCommonAsyncAuthorityContract` was migrated from line-format matching to whitespace-tolerant call matching after the Prefetch call became multiline; it still requires the exact `ViewerPipelineRuntime` method and lane and therefore keeps the same semantic protection.

Windows/MSVC, D2D/GPU rendering, real navigation latency and Explorer integration remain final-machine validation only.

## Deferred to the next behavior phase
GPU/D2D frame-cache lookup/commit/eviction and render-target lifetime behavior remain outside Phase 7. They are intentionally not claimed as encapsulated here.
