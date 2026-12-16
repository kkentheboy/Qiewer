# UI v2.1 non-PSD review checkpoint — PR 111

**Test-only PR. Do not merge or deploy it.** Original attachment and original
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
Explorer integration, deployment or installation from this test-only PR.
