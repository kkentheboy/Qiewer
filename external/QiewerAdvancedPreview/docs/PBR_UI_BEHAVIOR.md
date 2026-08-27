# Qiewer PBR mode UI behavior

This PR does not own Qiewer's toolbar widgets. It freezes the behavior the
AdvancedPreview PR should expose so the source tool's functionality is not lost.

## AdvancedPreview PBR toolbar

Recommended first row:

`退出 | 打开 | ← | → | 球体 | 平面 | 立方 | 圆柱 | Fit | 复位 | 环境`

Keep shortcuts for geometry if the renderer already has them. The important
change versus the earlier draft is **Cylinder must not be omitted**.

## PBR property groups

The PBR-side controls should expose these groups, in this order by default:

1. Presets
2. Seamless
3. Delight
4. Normal
5. Height
6. Roughness
7. Material / scalar Metallic
8. Metallic Map
9. AO
10. Preview / Environment
11. Export

Section reordering is optional UI chrome; parameter availability is not.

## View/debug mode

Expose:

`PBR | Diffuse | Normal | Roughness | AO | Metallic`

Do not invent Height as a source-parity debug view unless desired separately;
Height is already visible/exportable as a generated map and drives displacement.

## Update behavior

Do not run expensive full-resolution generation on Qiewer's UI thread.

- Seamless/Delight changed -> invalidate processed Diffuse and every derived map.
- Height changed -> regenerate Height + AO only.
- Normal changed -> regenerate Normal only.
- Roughness changed -> regenerate Roughness only.
- Metallic changed -> regenerate Metallic only.
- AO changed -> regenerate AO only.
- Preview geometry/lighting/tiling/displacement/background changed -> no image
  regeneration; update renderer state only.

For live sliders, use Preview's worker + generation token. Preview may use a
working max dimension (the source web tool itself caps processing at 2048px) and
regenerate full resolution only for explicit export if Qiewer wants higher-quality
saved maps.

Generated images remain session/cache data until the user explicitly saves.
