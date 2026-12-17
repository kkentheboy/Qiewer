# UI v2.1 non-PSD review checkpoint — PR 111

**Formal integration PR; merge only after product source is materialized and all acceptance gates pass.** Original attachment and original
provenance audit retained. Final full-index product patch includes reviewed MSVC
fixes, assertion overlay and both review deltas, with independent index replay.
PSD/PSB-specific source work excluded; AI included.

Basis: Qiewer UI Execution Spec v2.1 sections 01–33; base
89d975796ebec5262aa534913a4aedc69a25d4ee; prior candidate
6deafcfc1ad5701ee710579bdc56448572e011bd / run 49790743100.
Do not reuse that run's PASS. The eleven previously repaired files were
checked against complete pinned source contexts (LF textual replay), the
actual complete overlay geometry test passed locally, and the new numeric
scrub and test hunks were built from exact baseline plus original delta.
The new Windows run is needed for actual staged replay and MSVC.

## Source fixes
- Restore Explorer baked badge bytes; preserve existing Shell lifetime.
- Align thumbnail probe admission and rejection with existing prefetch epoch.
- Reject obsolete Chroma previews before publication, retaining LastGood.
- PBR export busy and map capability gates on menus and command entries.
- Bound overlay rectangles; preserve compound hit geometry; compact compression
  metadata. Crowded overlap remains a real layout case requiring evidence.
- NumericScrub capture failure/reentrant begin/hide/reset/focus/destruction:
  harden existing subclass and add disposable HWND cancellation/commit cases
  to existing controlled input suite. No second business owner.
- Correct external-editor audit scope and existing relevant tests.

## 01–33 scope ledger (source mapping, not visual acceptance)

| WP | Source/owner and required evidence | Before new run |
|---|---|---|
| 01 | ui_theme, editor_shell_theme, consumers; palette/font/states | Source changed; visual NOT RUN |
| 02 | numeric_scrub_edit, toolbar_layout, trackbars; capture/keyboard | Review fixed; HWND regression pending |
| 03 | ViewerApp, FolderBrowseRuntime, ImageCacheRuntime; missing/retry/search | Review fixed; input/cache pending |
| 04 | ToolbarPresentationSpec, 135 IDs, Normal/Compare/PDF/Advanced/Sequence/Chroma/Edit | Source census; real states NOT RUN |
| 05 | QuickOverlay/QuickEdit/OCR/Compression/Split/Collage/Redact/Crop | Source census; real states NOT RUN |
| 06 | toolbar snapshot/rail/exit reveal; 20 animated transitions | Source fixes; recordings NOT RUN |
| 07 | CompareSessionRuntime and five layouts, RAW, role/sync/follow | Input pending; real RAW/CMYK NOT RUN |
| 08 | Compare picker role state, close and search/IME | Input pending; IME/DPI NOT RUN |
| 09 | candidate pool 64, strip 24, close hides existing pool | Input pending; no destructive clear |
| 10 | TemporaryGroupRuntime 12 items, persistence/export | Existing source; real export NOT RUN |
| 11 | RunningImagePanel IPC, unavailable peer, HUD and lock | Review bounds; multi-process input pending |
| 12 | CompressionTransaction, summary/save/copy/cancel | Review compact layout; actual save/visual NOT RUN |
| 13 | EditWorkspaceRuntime, five tools/history/auto optimize | Stage3/input pending; rail animation NOT RUN |
| 14 | DocumentSession, 17 parameters, toolbar_layout | Layout pending; real edits NOT RUN |
| 15 | Crop/Resize/Expand, inspector, history | Stage3/input pending; unit matrix NOT RUN |
| 16 | Chroma worker, annotation, RedactFill | Review fixed; annotation/input pending |
| 17 | mode guidance, history, tooltip | Source fixed; real overlap NOT RUN |
| 18 | PDF session, SequenceSessionRuntime, rails/FPS | Full/input pending; real IME NOT RUN |
| 19 | split_ui, collage_ui, quick crop; source disposition | Full/input pending; real visual NOT RUN |
| 20 | AdvancedPreviewHost, PBR, HDR360 | Review fixed; actual GPU/real HDR NOT RUN |
| 21 | settings six pages, switches, RichEdit | Source fixed; real switch frames/DPI NOT RUN |
| 22 | HSL/OCR/Save Copy independent windows | Source changed; focus/IME/cross-monitor NOT RUN |
| 23 | batch conversion, queue/output/cancel | Source changed; real long jobs NOT RUN |
| 24 | AiElementEdit tree/property/GUI/export, PSD excluded | AI GUI enabled; real export requires explicit sample |
| 25 | UiToastStyle, context popup layout/scroll | Review timing; real sequences NOT RUN |
| 26 | overlay_placement, toast/status/HUD/gesture | Geometry test local PASS; crowded combinations NOT RUN |
| 27 | Shell host/Win32 dialogs, baked badge exact restore | Exact-byte assertion; real Explorer NOT RUN |
| 28 | BUG-01–13 / DESIGN-01 evidence levels | Real before/after recordings incomplete |
| 29 | S0–S6, validation, final index replay | Source/CI; real sample freeze/Dev NOT RUN |
| 30 | 9 modes, 11 surfaces, 16 toolbar layouts, all HWNDs | Existing toolbar census; exhaustive ledger incomplete |
| 31 | O-01–04, Lucide 22/28 DIP, cache/line width | Preserve baseline; optical compensation requires real samples |
| 32 | O-05–10, fonts/controls/focus/contrast/combination | Actual composited contrast/screenshots NOT RUN |
| 33 | execution contract, no new framework/owners | Full acceptance NOT RUN |

Real Windows DPI 100/125/150/175/200, visual recordings, complete per-control
Census, actual composited contrast and real AI samples are not established
by green static or controlled tests. No display setting changes, registry,
Explorer integration, deployment or installation before formal acceptance.

## 2026-12-16 — follow-up to Windows Gate 49821609402

Candidate 40150a87c7041e0b243703d8f7b188285a31d363:
final patch/index replay, MSVC Release, Source/Architecture, 93 executed Full
CTest tests and hook-free production/installer all PASS; one AI export test
SKIP (real sample not supplied). AI GUI CTest PASS. The annotation raster and
input/Compare suites both failed **before** their production assertions:
`0x887A0022 (DXGI_ERROR_NOT_CURRENTLY_AVAILABLE)`, harness and Viewer Session 0,
active console Session 1, invisible service window station, inaccessible input
desktop. This matches the already documented PR101 lesson. The artifacts for
run 49821609402 are the evidence; do not classify this as a confirmed renderer bug.

Follow-up:
- NumericScrub owner callbacks copied before synchronous reentry. Check subclass
  identity and live state after policy/getter/insert callbacks; avoid access
  to retired state and stale input on capture loss.
- Existing QiewerToolbarLayoutTests now includes 100/125/150/175/200% arithmetic
  cases and Win32 non-raster subclass message tests for cancel, hide, disable,
  destroy, commit and destruction inside policy/value callbacks. Gesture state
  is explicitly seeded; this is NOT a real mouse/capture or screenshot test.
  The original Viewer input suite remains intact for actual capture regression.
- Real desktop readiness uses the existing read-only desktop probe and writes
  an acceptance.json with BLOCKED/FAIL/PASS and actual per-suite exit codes.
  A blocked desktop exits nonzero and **still fails the gate**. No GUI assertion
  removed or fake rendering fallback introduced. Both original raster harnesses
  execute on a verified interactive desktop. AI GUI remains independent.
- Local self-test of the desktop classifier and classification of the actual
  three snapshots from run 49821609402 passed; the new Windows C++ tests and
  final candidate need the new run.

Manual controlled acceptance (already built test-hook binary in the applied
candidate checkout, actual interactive Windows desktop, project-local output):

```powershell
python validation/run_ui_v21_interactive.py build\Qiewer.exe artifacts\ui-v21-real-desktop
```

Use a new output directory on each run. The script does not switch desktops,
change display scale, start/stop services, install software or modify registry.
An authorized operator must restore an actual interactive runner/session for
raster acceptance. Real AI fixture, five real DPI screenshots, 20-cycle
animations, optical small-sample freeze and per-control semantic Census remain
NOT RUN or incomplete. Do not reuse the previous PASS for this new candidate.

## Follow-up: WP25 custom context-menu glyph coverage

Gate 49827770162 attempt 1 stopped during dependency initialization; the
candidate-apply step succeeded but the job did not reach compile/test, logs
returned BlobNotFound, and no artifact was published. Attempt 2 was requested
for the same 0d459c6 candidate; do not infer a compiler failure from attempt 1.

Source review confirmed missing semantic glyphs on the custom rounded menu
paint path. Add explicit existing-command mappings (162 IDs plus 13 material
and preset range IDs), including all existing PBR menu IDs. Preserve action
IDs, ordering, enable/checked values, hit/scroll geometry and native menus.
Use existing Lucide paths and bounded bitmap cache with fallback; reserve a
16 DIP glyph and 8 DIP gap in measurement and painting, suppress the column
only if the row cannot accommodate it. No added command, icon resource,
manager, renderer, or PSD-specific implementation. Verify mapping names,
numeric uniqueness, existing icon paths, and source/test context replay;
existing interaction contract gains regression assertions. Windows compile,
actual menu screenshots, native menu coverage and optical acceptance still
require verification. The new candidate supersedes the older CI attempt.

## Follow-up: Windows Gate 49952297745 (259ed73)

Full CTest reported two failures: Viewer/UI source contract still matched the
old CanInteract spelling; toolbar HWND cases failed Common Controls initialization
and lifecycle assertions in the noninteractive service session. Real raster
acceptance separately reported BLOCKED_NO_INTERACTIVE_DESKTOP.

The corrective delta updates the semantic source contract to require the live
policy, attachment and gesture guards, strengthens mouse-up against reentrant
cancellation, and adds policy rejection/disable regression cases. The Windows
HWND test now links the existing v6 Common Controls manifest and has its own
required gui-interactive CTest entry. Geometry and five-scale scrub arithmetic
remain in Full Fast. The existing real desktop acceptance script runs the HWND
entry with --no-tests=error and requires it plus both existing raster suites to
pass; BLOCKED is still a gate failure. No assertions are removed. Actual Windows
execution, real visual/DPI coverage and formal integration remain pending.
