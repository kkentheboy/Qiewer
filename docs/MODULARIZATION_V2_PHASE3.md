# Modularization V2 - Phase 3: Compare / PDF Session Ownership

## Goal
Move the real Compare and PDF business state out of `ViewerApp` without changing their UI ownership or format-specific behavior.

## Compare ownership moved
`CompareSessionRuntime` now owns pane source/path/image state, per-pane load/upgrade generations, pending requests, worker state, normalized transforms, family navigation state, version-strip business data, recall state, and `CompareAsyncRuntime`.

UI HWNDs, gesture animation, layout drawing and window geometry remain in `ViewerApp` because they are presentation responsibilities.

## PDF ownership moved
`PdfSessionRuntime` now owns document/session state, page index and selection, page/thumbnail cache, prefetch state, operation generations and cancellation tokens, search/text state, zoom/fit page state, Photoshop/export progress, and `PdfAsyncRuntime`.

PDF toolbar HWNDs, transient UI animation and pointer-drag geometry remain in `ViewerApp`.

## Shared type cleanup
`ImageLoadSource` is defined in `image_load_source.h`. Compare protocol types are owned by `compare_session_runtime.h`; `PdfPageRequestState` is owned by `pdf_session_runtime.h`. They are no longer locally defined in `main.cpp`.

## Gate
- `validate_source.py`: PASS.
- Phase 1/2 ownership guards: PASS.
- Compare/PDF ownership guard: PASS.
- Compare and PDF portable C++ runtime tests compile with `-Wall -Wextra -Wpedantic -Werror` and run successfully.
- Registered Python contracts: 59 total; baseline PASS -> Phase 3 FAIL = 0.
- Windows/MSVC/GUI behavior is intentionally deferred to final Windows validation.
