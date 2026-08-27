# Qiewer AdvancedPreview - PBR merge contract v2

## Ownership

Recommended final tree:

```
preview/
  pbr/
    pbr_generator.h/.cpp       # CPU generation + preprocessing + presets
    pbr_export.h/.cpp          # single/full export + TGA/WIC + ZIP
    pbr_preview_state.h        # frozen renderer-facing state contract
  model/
  hdr/
  render/
```

The PBR module must not own HWND, Qiewer's WndProc, file navigation, D3D11 device,
SwapChain, WM_APP numbers, or Qiewer `main.cpp`.

## Existing PBR set path

1. Detector resolves authored BaseColor/Normal/Roughness/Metallic/AO/Height.
2. Authored maps win by default.
3. Missing generated maps are requested from `Generate()`.
4. Generated maps stay in Preview Session/cache only until explicit Save.
5. AdvancedPreview uploads Normal as RGBA8 and scalar maps as R8.

## Single-image generation path

A normal JPG/PNG must **not** make the global AdvancedPreview button active just
because this generator exists. Enter PBR generation only when:

- PBR detector identifies current image as BaseColor/Albedo of a material set; or
- user is already in PBR mode and explicitly assigns the current image as BaseColor.

Then request `AllMaps()` or only missing maps. Include `Map::Diffuse` whenever
Seamless or Delight needs to become the preview's working BaseColor.

## Cancellation

Use both Qiewer browse generation and AdvancedPreview session generation. The
worker passes a cancel callback to `Generate()`. Every row/major pass checks it.
Never post generator results directly to a hard-coded WM_APP number.

## Renderer merge

`PreviewState` contains all source-tool renderer controls, including the previously
missed Cylinder and the previously dead HDR Rotation. The existing AdvancedPreview
renderer should implement/apply that state; this PR deliberately does not create a
second D3D renderer.

## Export merge

- `EncodeSingle()` implements individual map save.
- `EncodeMapSet()` produces the six named map files.
- `BuildZipBundle()` builds the one-click archive.
- TGA is internal.
- PNG/JPEG use Windows WIC and add no third-party runtime.

Do file I/O in the host after encoding so this module still has no filesystem or
Qiewer path-policy dependency.

## Current 4.5.95 host hooks

The merged 4.5.95 AdvancedPreview host owns:

- button creation/layout/tooltips/state after `sequenceButton_`;
- unified browse-item capability metadata;
- model/HDR/PBR probes;
- AdvancedPreview session lifetime and D3D renderer;
- environment HDR loading;
- Qiewer Save dialog / output directory policy.

Do not add another long-lived parallel `previewCapabilities[]` array if the PR
already introduces a browse-item metadata struct.
