# Offline_PBR_Tools feature parity audit

This file distinguishes three states:

- **Core implemented here**: actual code in this PR.
- **Renderer/host contract implemented here**: state/API is frozen here; the
  AdvancedPreview D3D renderer owns actual drawing.
- **Qiewer-native**: Qiewer already owns file opening/navigation/window behavior,
  so duplicating the web-app shell would be wrong.

## Image/PBR generation

| Source feature | Status | Qiewer implementation |
|---|---|---|
| Processed Diffuse output | Core implemented | `Result::diffuse`, request `Map::Diffuse` |
| Seamless Enable | Core implemented | `Params::seamlessEnabled` |
| Seamless Blend 5..40% | Core implemented | `seamlessBlendPercent`; source crop/crossfade/rescale behavior preserved |
| Delight Enable | Core implemented | `delightEnabled` |
| Delight Blur Radius | Core implemented | `delightRadius` |
| Remove Shadows | Core implemented | `delightShadowStrength` |
| Remove Highlights | Core implemented | `delightHighlightStrength` |
| Delight Sharpen | Core implemented | `delightSharpen` |
| Height Contrast | Core implemented | `heightContrast` |
| Height Brightness | Core implemented | normalized `heightBrightness`; Qiewer UI maps source -100..100 bytes to `value / 255` |
| Height Invert | Core implemented | `heightInvert` |
| Normal Strength | Core implemented | `normalStrength` |
| Normal Sobel | Core implemented | `NormalFilter::Sobel` |
| Normal Simple | Core implemented | `NormalFilter::Simple`; source UI option was dead, now real |
| Normal Sharpen | Core implemented | `normalSharpen` |
| Invert R/X | Core implemented | `invertNormalX` |
| Invert G/Y | Core implemented | `invertNormalY` |
| Roughness Level -100..100 | Core implemented | UI maps to `roughnessBias = level / 255` |
| Roughness Invert | Core implemented | `roughnessInvertLuma` |
| Metallic scalar material value | Renderer-state implemented | `PreviewState::scalarMetallic` |
| Metallic map Enable | Core implemented | `inferMetallic` |
| Metallic Threshold | Core implemented | `metallicThreshold` |
| Metallic Smoothness/Transition | Core implemented | `metallicTransition` |
| AO Radius | Core implemented | `aoRadius`; actually affects output |
| AO Power | Core implemented | `aoPower`; actually affects output |
| AO Strength | Core implemented/improved | `aoStrength` |
| Reset all | Core implemented | `DefaultParams()` |
| Regenerate | Core implemented | call `Generate()` again with current params |

## Presets

All six source presets are implemented by `ParamsForPreset()`:

1. Default / 通用
2. Rock / 岩石砖
3. Organic / 布料有机
4. Metal / 金属
5. Ground / 地面土
6. Smooth / 平滑表面

The source page contains buttons for these presets but no working
`applyPreset()` implementation. Qiewer gets real preset parameter sets.

## PBR preview controls

Defined in `pbr_preview_state.h`; D3D application belongs to AdvancedPreview:

| Source feature | Contract |
|---|---|
| Sphere | `PreviewShape::Sphere` |
| Plane | `PreviewShape::Plane` |
| Cube | `PreviewShape::Cube` |
| Cylinder | `PreviewShape::Cylinder` |
| Standard PBR | `ViewMode::Pbr` |
| Diffuse-only | `ViewMode::Diffuse` |
| Normal-only | `ViewMode::Normal` |
| Roughness-only | `ViewMode::Roughness` |
| AO-only | `ViewMode::Ao` |
| Metallic-only | `ViewMode::Metallic` |
| UV tiling 1..5x | `PreviewState::uvTiling` |
| Height displacement 0..0.5 | `displacementScale` |
| Sun rotation 0..360 | `lightRotationDeg` |
| Sun intensity 0..3 | `lightIntensity` |
| HDR rotation 0..360 | `hdrRotationDeg`; source control was dead, Qiewer must wire it |
| Environment intensity 0..5 | `environmentIntensity` |
| Show HDR background | `showEnvironmentBackground` |
| Dark/Light/Checker background | `BackgroundMode` |
| Custom background color | `customBackgroundRgb` |
| Mouse orbit/pan/zoom | AdvancedPreview renderer input layer |
| Environment/HDRI loading | AdvancedPreview HDR module |

The source debug-view dropdown does **not** contain a Height-only mode. Height is
still available as an output map and displacement source.

## Export

| Source feature | Status |
|---|---|
| Download one map | `EncodeSingle()` |
| Project name | `ExportOptions::projectName` |
| PNG | Windows WIC |
| JPG quality ~90 | Windows WIC + `jpegQuality` |
| TGA | Built-in encoder; source page depended on a missing optional helper |
| ZIP all maps | `EncodeMapSet()` + `BuildZipBundle()` |
| Diffuse/Normal/Height/Roughness/AO | Included |
| Metallic only when map enabled | default `includeUniformMetallic=false`, matching source behavior |

ZIP uses valid ZIP32 STORE entries. This avoids JSZip/zlib and keeps the binary
small; 4 GiB ZIP32 limits are checked instead of silently corrupting output.

## Qiewer-native / intentionally not duplicated

These are not PBR capabilities and should use existing Qiewer/AdvancedPreview
infrastructure instead of importing the web shell:

- drag/drop and file picker;
- project window/sidebar resizing and draggable HTML panels;
- property-panel section reorder animation;
- HTML help modal;
- demo "Modern Tiles" image generated when the standalone web app starts;
- browser download overlays;
- Blender add-on download-folder watcher/material-node automation.

No PBR image, preview, or export capability is removed by excluding those shell
features.
