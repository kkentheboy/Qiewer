# Qiewer AdvancedPreview PR package — 0.3.1

This package refactors the standalone ModelPeek 0.2.0 renderer/loaders into a hostable module intended for Qiewer.
It is deliberately **not** a second viewer embedded inside Qiewer: PreviewCore owns no file navigation, no top-level window, no message loop and no worker scheduler.

## What is already in this package

- `QiewerPreviewCore`: FBX/OBJ/STL/GLB/GLTF, PBR, EXR/HDR/PIC, TGA/DDS and D3D11 preview renderer.
- `QiewerPreviewBridge`: a thin Qiewer-facing state adapter with generation/path stale-result rejection.
- Extension-only browse routing for fast folder scans.
- Header/name-only capability probe for the button to the right of Sequence.
- Model/PBR/HDR360 toolbar profiles.
- Lazy-load contract: models are standalone single-file documents and only stage a placeholder for their own explicit open; heavy Preview2D files are deferred during fast 2D navigation.
- Standalone `ModelPeekHarness` to keep PreviewCore testable while Qiewer mainline moves.
- A 4.5.91 reference patch and exact hook map. The reference patch is a scaffold, not a patch to blindly cherry-pick into a later mainline.

## Build the standalone harness

1. Open this folder in VS Code.
2. `Ctrl+Shift+B` performs a clean Release build.
3. The first build downloads/pins ufbx/cgltf and builds a cached static OpenEXR stack into `_deps/openexr-install`.
4. Run `PreviewCore: Run` or `build\vscode\ModelPeekHarness.exe`.

The package uses `/MT`, MSVC x64, D3D11, WIC and OpenEXR. The cached OpenEXR directory is intentionally not shipped in the clean source package.

## Mainline integration

Read these in order:

1. `docs/主干接入交接说明.md`
2. `docs/CONFIRMED_DECISIONS.md`
3. `docs/API_CONTRACT.md`
4. `docs/FAST_NAVIGATION.md`
5. `docs/QIEWER_HOOK_POINTS.md`
6. `docs/MERGE_GUIDE.md`
7. `docs/UPDATE_MAINLINE_GUIDE.md`
8. `docs/SOURCE_MAPPING.md`

The core rule is: **Qiewer remains the host and scheduler; AdvancedPreview is content capability + loaders + renderer.**
