# Stage 4 performance closeout evidence

Status: implementation/measurement checkpoint for the Stage 4 continuation PR. This file records evidence and conditional rulings; it is not a second architecture authority.

## D1 - scan / extension allocation

Implemented:
- `ExtensionView(std::wstring_view)` preserves the relevant `std::filesystem::path::extension()` semantics without allocating an owning extension string on each classification.
- Image-format predicates accept `std::wstring_view`.
- Both production folder scan paths classify known image/PDF formats from `WIN32_FIND_DATAW::cFileName` before doing avoidable path-level work, and construct the full candidate path only after acceptance.
- PreviewCore-only/model extensions use `MayIncludeInBrowseByExtension(cFileName)` only as a cheap prefilter. Rejected unknown files avoid full-path construction, while candidates still pass through the existing authoritative `ShouldIncludeInBrowse(fullPath)`; no second whitelist or special-route bypass was introduced.

Evidence:
- `QiewerPathUtilsTests` covers hidden files, multiple dots, trailing separators/dots, drive-relative spelling and Unicode parity.
- `QiewerFolderBrowseRuntimeTests` covers the production scan path, RAW/raster companion preference, cancellation, and a synthetic special-route extension that must survive the filename prefilter.
- Tests emit non-gating `D1_EXTENSION_BENCH`, `D1_SCAN_CLASSIFIER_BENCH`, and `D1_FOLDER_SCAN` records. `D1_SCAN_CLASSIFIER_BENCH` alternates the old owning-extension classifier and the new view classifier over the same 641-file controlled directory, while `D1_FOLDER_SCAN` records the real production navigation scan. Timing is evidence only; CI does not freeze machine-specific microsecond thresholds.
- The existing C++ test harness has no process-wide allocation counter, so Stage 4 does not invent one merely to produce a number. Allocation evidence is structural (the old benchmark explicitly constructs `path/extension().wstring()/ToLower`; the production view path does not) plus the same-directory timing comparison.

## D2 - file identity hot path

Implemented:
- `QueryFileIdentity` reuses a supplied `LogicalPathKey` instead of rebuilding the key/case-policy path.
- Stable file-ID success no longer calls `weakly_canonical` on every identity query.
- A normal stable-ID record keeps a cheap lexical/lowercase `normalizedPath` for compatibility, but no longer pays `weakly_canonical` on every successful stable-ID query.
- When identity comparison actually falls back across a stable/non-stable boundary, `ReliableFallbackPath` performs canonicalization lazily. Attribute-fallback records remain canonical at ingest.
- The normal image cache hit path reuses its already-captured `currentIdentity` and one `cacheKey`; it no longer asks `CachedFolderIdentity` again for the proxy lookup.

Correctness retained:
- pre/post decode and write-boundary identity validation remain unchanged.
- atomic file replacement still invalidates stale cache residency.
- stable/stable identity mismatch never falls back to path equality.
- the historical disk-Undo guard keeps its original `QueryFileIdentity(original)` expression so the existing source-validation contract remains authoritative; this one call is intentionally reported in the telemetry `other` bucket instead of weakening or rewriting that guard.

Measurement:
- File identity keeps dependency-local counters so lightweight targets that compile `file_identity.cpp` do not acquire a link dependency on the app performance-metrics module.
- With `QIEWER_VERBOSE_DIAGNOSTICS=1`, shutdown emits `FILE_IDENTITY_METRICS` containing total query/known-key counts plus separate `ui`, `decode_before`, `decode_after`, `write`, `background`, and `other` counts/timings, together with fallback-normalization timing. Normal cache-hit navigation is expected to keep the `ui` identity-query bucket at zero; worker pre/post validation remains visible rather than being optimized away.
- `QiewerEditWorkspaceSessionStateTests` emits `D2_IDENTITY_BENCH` comparing normal stable queries with canonical fallback work.

## D3 - nested thread-pool starvation

Implemented:
- Each `ThreadPool` worker publishes the current pool through thread-local ownership.
- `ParallelFor` invoked by a worker of the same pool executes bounded chunks locally instead of synchronously submitting child tasks to a saturated parent pool.
- cancellation is checked before and during local/queued work.
- `minimumChunk == 0` is clamped safely.
- submit/task exceptions wait for all already-submitted futures before rethrow, preserving captured-reference lifetime.
- `ConvertColorContextParallel` does not enter its parallel stripe path when already running on the global pool.

Tests:
- one-worker nested call;
- all workers saturated by parents;
- nested cancellation;
- task exception propagation/lifetime;
- zero minimum chunk;
- normal non-worker parallel execution;
- actual `ScaleImage` and chroma-key production paths measured both from the normal caller and from a global-pool worker.
- With `FASTICC_HAVE_OPENCV`, the public product Auto Optimize path is owned by `auto_optimize_restore_adapter.cpp` and uses OpenCV `cv::parallel_for_`; the `fasticc::ParallelFor` entry points in `auto_optimize.cpp` are renamed Legacy compatibility symbols. They are therefore not used as evidence for this ThreadPool fix and their `minimumChunk` is not retuned in Stage 4.
- The real affected-algorithm comparison emits non-gating `D3_ALGORITHM_BENCH`.
- `D3_IMAGE_SIZE_BENCH` records scale/chroma timings at multiple controlled image sizes.
- `D3_CHUNK_BENCH` records scheduler-only sensitivity for several `minimumChunk` values. These timings are evidence, not CI thresholds and do not automatically change production chunk constants.

## D4 - dual buffers / ICC

Ruling at this checkpoint: **KEEP + measure; GPU ICC is not authorized by assumption.**

The dual `srgbPixels` / `displayPixels` contract is unchanged. Stage 4 now separates evidence that was previously conflated:
- `icc`: all ICC/color-transform time already instrumented by the existing path.
- `monitor_icc`: the monitor display transform specifically.
- `icc_thread_cpu`: CPU time spent in ICC paths.
- `large_raster_viewport_ready`: queued ordinary-raster prefetch to accepted Viewport Ready completion.
- `navigation_display_latency`: user navigation to full presented frame.

When `QIEWER_VERBOSE_DIAGNOSTICS=1`, actual ordinary-raster queue admission writes `VIEWPORT_PREFETCH_QUEUED`, successful completion writes `VIEWPORT_PREFETCH_READY`, neighbour completion writes `VIEWPORT_METRICS` with the current percentile summary, and shutdown writes the final `PERF_SUMMARY`. The capture helper reports queued/ready counts and their completion percentage, so the GPU-ICC decision can use both latency and neighbour completion-rate evidence.

GPU ICC (or another display-transform migration) is only justified when real local samples show either:
1. material CPU/memory pressure from the dual/display transform path, or
2. monitor ICC/CPU ICC materially extending Viewport Ready or navigation P95 / reducing neighbour completion.

If neither condition is measured, D4 remains KEEP. If triggered, the later implementation must retain correct monitor-profile output and the existing CPU fallback; this PR does not pre-empt that evidence.

## D5 - Stage 5 routing inventory

Stage 4 does not refactor these routes. The current boundaries to carry into Stage 5 are:

| Surface | Stage-4 observed host route | Classification for Stage 5 | Business/state owner that must remain authoritative |
| --- | --- | --- | --- |
| Keyboard | `ViewerApp::HandleKey` and context helpers | mode/action selection is routing; invoked edit/PDF/compare/navigation operations are business behavior | current workspace + existing Runtime/Session; `OperationGate` for capability |
| Commands | `ViewerApp::HandleCommand` | command-ID/capability selection is routing; begin/commit/save/delete operations are business behavior | operation-specific runtime/session; no second command business owner |
| Pointer down/move/up | `WndProc` / existing special-mode branches plus `RoutePointerDown` mechanics | hit-test/owner selection is routing; capture/drag state mutation belongs to the active interaction owner | active interaction owner; Stage 5 may centralize routing, not duplicate crop/chroma/compare/PDF state |
| Toolbar layout | `LayoutToolbarButtons` | presentation/layout glue | shared presentation/layout mechanics only |
| Toolbar state | `UpdateToolbarState` | derived presentation glue | derived from active mode/capability owner; not a second persistent state |
| Raster editing | host dispatch into `EditWorkspaceRuntime` / DocumentSession | host selection is routing; recipe/history/session mutation is business behavior | `EditWorkspaceRuntime` + DocumentSession |
| PDF | host dispatch into `PdfSessionRuntime` | host selection is routing; page/search/session mutation is business behavior | `PdfSessionRuntime` |
| Compare | host dispatch into `CompareSessionRuntime` | host selection is routing; pane/session/navigation mutation is business behavior | `CompareSessionRuntime` |
| Generic capability gating | `CurrentOperationGate()` / `OperationGate` | pure capability decision | capability decision only; it does not own business state |

This is the evidence inventory Stage 5 may consume. Stage 4 intentionally does not create a ViewerController/CommandController/ToolbarController.

## D6 - broader unsafe decoder isolation

Conditional ruling: **not implemented in Stage 4**.

Reason: the Stage 4 trigger is a concrete uncovered parser surface or measured crash/security/reliability requirement. No such new surface is established by this Stage 4 work. Existing boundaries are preserved rather than generalized: RAW uses its isolated worker path; PDF is worker-first but deliberately retains an in-process fallback for disabled/transport-failure cases; Model3D uses the model worker; other PreviewCore paths remain behind the existing host/backend boundary. A future isolation task must name the exact parser/backend and failure mode instead of moving every decoder behind a new generic worker.

## D7 - PSD persistent disk preview

Conditional ruling: **deferred / not implemented**.

Stage 2 already provides same-session PSD accepted-result return reuse. Stage 4 has no measured cross-process/restart PSD latency requirement that justifies a new persistent cache, and no new project-external write authorization is inferred. The in-memory return path remains the correct first solution.

If a later measured requirement triggers D7, the disk record must key source identity + preview quality + color contract; monitor-specific `displayPixels` must not become a portable disk cache.

## D8 - unified image pipeline

Conditional ruling: **KEEP current backends; no new global pipeline framework**.

Stage 4 found shared rendition/path/identity/cancel/accounting mechanics already in use, but no measured duplicate conversion hot path that requires another scheduler/decoder authority. JPEG/WIC/PSD/RAW/PreviewCore backends therefore keep their existing format-specific execution rules. Any later D8 change must identify one concrete duplicated mechanic and remove it without merging backend business policy.

## Validation still requiring the local Windows build

Run the normal Stage 4 Full gate from a clean checkout/worktree:

```powershell
powershell -NoProfile -File tools/run_validation.ps1 -Mode Full -BuildDir build/stage4/final
```

For real browsing performance evidence, launch the same built Qiewer with verbose diagnostics enabled, browse representative 4K files in Fit mode, then close Qiewer so the summary is flushed:

```powershell
$env:QIEWER_VERBOSE_DIAGNOSTICS="1"
# launch the Stage 4 build through the project's normal dev/test route
```

Read `%LOCALAPPDATA%\Qiewer\Logs\Qiewer.log` and capture:
- `VIEWPORT_METRICS`
- `VIEWPORT_PREFETCH_QUEUED` / `VIEWPORT_PREFETCH_READY` counts and completion percentage
- final `PERF_SUMMARY`
- `monitor_icc{...p50=...,p95=...}`
- `icc_thread_cpu{...}`
- `large_raster_viewport_ready{...}`
- `navigation_display_latency{...}`
- `FILE_IDENTITY_METRICS` with `file_identity_query{...}` and `fallback_normalize{...}`

Use real sRGB 4K JPEGs plus at least one embedded-ICC image. These local numbers decide whether D4 stays KEEP or becomes a measured follow-up; they are not replaced by synthetic CI timing.

A helper is included so the local step does not require manual log extraction:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools/collect_stage4_performance.ps1 -ExePath build/stage4/final/Release/Qiewer.exe -ImagePath "<path-to-a-4k-image>" -OutputPath build/stage4/stage4-performance-report.txt
```

The script only enables verbose diagnostics for the launched Qiewer process, waits for it to close, and extracts the existing `VIEWPORT_METRICS`, `PERF_SUMMARY`, `FILE_IDENTITY_METRICS`, and `NEIGHBOUR_READY` lines. It does not set a timing gate.

Network/removable-path D2 measurements are intentionally not performed by this PR because Stage 4 only permits already-authorized paths. If the local test environment has an explicitly authorized network/removable sample, the same helper can be run there; otherwise local SSD evidence is the supported scope.
