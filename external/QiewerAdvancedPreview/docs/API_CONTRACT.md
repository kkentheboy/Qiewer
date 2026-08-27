# PreviewCore host API contract

## Architectural boundary

`preview/` must remain independent from Qiewer's `ViewerApp`, `WorkspaceMode`, WM_APP IDs, file list, settings UI and worker queues.

Forbidden inside `preview/` and `integration/qiewer/`:

- creating/destroying the host window;
- owning a Win32 message loop;
- `GetOpenFileName` / drag-drop file navigation;
- `PostMessage(WM_APP...)` as the module scheduler;
- owning long-lived worker threads;
- scanning sibling files as a render-time side effect.

The standalone code in `demo/` is exempt because it is only a harness.

## Capability vs mode

`PreviewCapability` answers what the current source *can* do:

- `Model3D`
- `Hdr360`
- `PbrMaterial`

`AdvancedPreviewMode` answers what the user explicitly entered:

- `None`
- `Model3D`
- `Hdr360`
- `PbrMaterial`

This separation is intentional. Example: `wood_basecolor.png` may have `PbrMaterial` capability while its mode remains `None`, so Qiewer still displays the original 2D image.

## Probe levels

`ProbeExtensionOnly(path)`
- no file I/O;
- safe during large folder enumeration;
- classifies navigation/load policy only.

`ProbeFileLightweight(path)`
- current-file/background worker only;
- reads EXR/HDR/TGA/DDS headers and PBR-related filenames;
- never decodes model geometry or pixel bodies.

## Prepare/Commit

`PreviewSession` follows the same latest-wins model Qiewer already uses:

1. Qiewer captures `path + generation`.
2. A Qiewer worker calls `PrepareBrowse2D`, `PrepareAdvanced` or `PrepareEnvironment`.
3. Worker result contains the same generation/path.
4. Qiewer dispatches the result to its UI thread using its own mechanism.
5. `PreviewSession::Commit()` rejects stale generation/path before switching visible content.

PreviewCore never increments or owns Qiewer's generation counter.

## Rendering surface

0.3.1 uses a pragmatic migration backend: `D3D11PreviewRenderer` receives a **host-owned native surface handle (HWND)** and owns the D3D11 swap chain attached to that surface. PreviewCore does not create or destroy the HWND.

For Qiewer integration, create a child viewport HWND inside the existing image area and show it only for PreviewCore-owned 2D or Advanced mode. This avoids two top-level viewers and avoids rewriting Qiewer's current D2D 1.0 renderer in the first PR.

The public API intentionally calls it `NativeSurfaceHandle`; a later backend may bind an offscreen/shared DXGI surface without changing loader/session contracts.
