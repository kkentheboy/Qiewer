# Modularization V3 — Phase 12: PDF Core Behavior API

## Scope

This phase moves the high-risk PDF core behavior behind `PdfSessionRuntime` without moving Win32/D2D UI behavior into the runtime.

Owned behavior now includes:

- PDF document open / successful commit / failed open / exit lifecycle;
- foreground page request begin, queued replacement, completion and cached-page commit;
- page cache lookup/store/clear and speculative prefetch reservation/deduplication;
- PDF text extraction start/cancel/fail/commit lifecycle;
- page descriptor updates and displayed-preview ownership.

The gallery-selection UI, zoom gestures, thumbnail D2D bitmap promotion, Photoshop send and export UI remain outside this phase. Those are deliberately not mixed into the document/page/cache behavior move.

## Preserved behavior

- queued page navigation still cancels the superseded page render;
- a prefetched page is used only when its raster edge meets the requested demand;
- speculative prefetch still deduplicates in-flight page numbers;
- high-resolution PDF replacement still preserves the existing texture/zoom continuity contract;
- D2D bitmap creation and COM lifetime remain in the UI layer.

## Gate results in this environment

- `tools/validate_source.py`: PASS, 151 source files.
- Phase 6–12 modularization contracts: PASS.
- PDF zoom/page replacement continuity contract: PASS.
- shared async authority/lifecycle: PASS.
- timer IDs: 19 unique, PASS.
- WM_APP IDs: 61 unique, PASS.
- portable strict C++ build/run: 22/22 PASS using `-std=c++17 -Wall -Wextra -Wpedantic -Werror`.
- Phase 11 registered Python contracts: 70 shared contracts; baseline 44 PASS / 26 existing FAIL.
- Phase 12 result for those same 70: 44 PASS / 26 existing FAIL.
- Phase 11 PASS -> Phase 12 FAIL: 0.
- new Phase 12 PDF behavior contract: PASS.

Windows/MSVC/full GUI behavior is not claimed by this phase and remains for final Windows validation.

## Remaining PDF boundary

PDF page-selection/gallery behavior, zoom/scrub state, thumbnail GPU promotion, Photoshop-send progress and export progress are still UI-facing behaviors. They can be encapsulated later only if doing so preserves their D2D/Win32 ownership boundary.
