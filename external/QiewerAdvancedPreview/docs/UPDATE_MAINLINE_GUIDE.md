# Rebasing onto a newer Qiewer mainline

When the main Qiewer version changes, do **not** re-port ModelPeek from scratch.

Keep `preview/` unchanged unless its public contract itself must change. Rebase only `integration/qiewer` call sites and the host hooks.

Checklist for a new mainline:

1. Locate current folder enumeration and confirm where the ordered browse list is built.
2. Locate current generation/latest-wins counter and current-file worker dispatch.
3. Locate adjacent/thumbnail prefetch entry points and add route filtering.
4. Locate Sequence button creation/layout/state/tooltip patterns and place Advanced Preview beside it.
5. Locate image viewport rectangle calculation and create/resize the host-owned preview child surface there.
6. Locate command and pointer dispatch; route only when Advanced mode is active.
7. Locate shutdown worker join order; keep PreviewSession alive until prepare workers are finished.
8. Re-run ordinary-image regressions before testing the new formats.

Do not key the rebase to 4.5.91 line numbers. The stable identifiers in this package are `PreviewCapability`, `AdvancedPreviewMode`, `BrowseLoadPolicy`, `PreviewSession`, and `QiewerPreviewBridge`.
