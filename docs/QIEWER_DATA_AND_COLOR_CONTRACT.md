# Qiewer Data and Color Contract

The 3D/PBR preview renderer renders into an intermediate linear `R16G16B16A16_FLOAT`
MSAA target (up to 4x hardware MSAA, automatically degrading to 2x/1x and forcing 1x
on WARP) with matching MSAA `D32_FLOAT` depth (resolved on demand for `FocusAtScreen`),
followed by a unified resolve and post-process pass:
- on 8-bit SDR targets, scene-linear 3D/PBR/HDRI/EXR radiance passes through **AgX
  Filmic Tone Mapping**, exact **IEC 61966-2-1 sRGB EOTF**, and screen-space IGN
  8-bit dithering (covering models, PBR spheres, HDR/EXR previews, and neutral
  gradients), while flat UI/neutral/PBR backgrounds and PBR debug channel views bypass
  filmic roll-off so exact channel/background levels are preserved;
- on floating-point `scRGB 16F` (`advancedColorOutput_`) displays, the post-process
  pass bypasses `[0, 1]` SDR tone-map compression and preserves linear 3D specular and
  HDR highlights up to `12.5` (~1000 nits) without SDR dithering;
- environment lighting bakes GPU Split-Sum IBL resources on environment commit (one-time
  256x256 `R16G16_FLOAT` BRDF LUT, 32x32x6 / 16x16x6 diffuse irradiance cubemap, and
  128x128x6 / 64x64x6 5-mip GGX pre-filtered specular cubemap, released on
  `ClearEnvironment()`) paired with roughness-attenuated `fresnelSchlickRoughness`;
- directional key light renders an auto-fitted orthographic PCF soft shadow map
  (2048x2048 hardware / 1024x1024 WARP, 9-tap PCF);
- 2D and 360-degree HDR/EXR textures generate full mip chains (`buildMips = true`)
  sampled with anisotropic filtering (`Sample` in 2D; wrap-safe continuous analytic
  derivatives `SampleGrad` in 360-degree equirectangular mode to eliminate moire and
  the 1px longitude seam).

Status: **Current**. Source definitions are primarily `src/image_surface.h`, `src/image_rendition.h`, `src/region_request.h` and their adapters.

glTF/GLB primitives without a NORMAL attribute use geometric flat normals per
triangle, calculated after node transformation and handedness/winding conversion.
Their shared corners are expanded within the existing preview vertex/index
budgets; UVs remain per corner and any supplied tangent is ignored as required
for implicit flat normals. Authored normals retain their existing import path.
This is preview asset preparation and does not modify the source file.
For a visible back face of a double-sided surface, the renderer reverses the
final shading normal after normal/height-map evaluation, in both smooth and
flat display modes. Depth testing and source winding remain unchanged.

Model3D material previews use the same scene-linear shading and display pass.
`ModelMaterialPreset` and `ModelMaterialParameters` in `preview_api.h` define
the preset constants. Gold and Silver use distinct roughness values; Skin adds
a local backscatter approximation rather than a volumetric SSS simulation.
Clay uses a dark, low-saturation red dielectric base with a broad, soft specular highlight.
Overrides bypass source texture sampling and leave imported materials intact.
Original uses the loaded model's materials.
Models with usable source textures default to Original; otherwise they default
to Gray. An unavailable Original choice is disabled in the toolbar menu.

Running-image IPC transports only a maximum-160px premultiplied sRGB BGRA
rendition sampled from an already accepted host image, not a file reread or an
embedded thumbnail. The receiving existing panel worker applies its captured
monitor transform once before UI upload. A monitor change rejects that prepared
preview; missing sRGB pixels or older peers use the existing disk-thumbnail path.
Peer upload preserves that prepared color independently of the receiver's local
black-and-white preview mode. Unchanged bounded pixels retain their row bitmap.

The legacy DecodedImage carries the shared ColorDescriptor for explicit display
preparation. S_FALSE from monitor preparation denotes identity sRGB only after a
successful context/fallback selection; cancellation or execution failure leaves
that descriptor unprepared. Identity display uses the complete sRGB backing
without a duplicate full-sized displayPixels array. A transformed display keeps
its complete display buffer. RAW provenance, physical identity, quality and the
cache owner's display-context invalidation remain separately required.

JPEG EXIF first-frame previews may conservatively remove symmetric opaque
near-black padding when oriented thumbnail pixels and the oriented real source
aspect agree on the resulting content rectangle. Detection runs before scaling;
unknown dimensions, ambiguous/dark content, transparency or an unsupported crop
retain the original preview. Cropping changes preview dimensions/stride/payload
only; embedded-preview objects keep sourceWidth/sourceHeight as the real
oriented source dimensions. It does not change source-file pixels, RAW authority
or the existing caller-owned sRGB-to-monitor preparation. The same helper serves
held feedback and the
ordinary cheap first-frame fallback through DecodeEmbeddedThumbnailForFastBrowse.
Cold JPEG startup reuses that helper only for verified geometry, carrying the
source version through commit and preparing monitor color on the resolver.
It retains real source dimensions and proxy quality; the normal decoder supplies
the later viewport rendition and all unavailable/ambiguous/CMYK fallbacks.
When a JPEG preview comes from the Explorer thumbnail cache, the cache bitmap
is already in Shell display orientation, so the cache path reads the WIC source
frame and EXIF direction only for geometry, swaps source axes for directions
5–8, and applies this helper after CopyPixels and before monitor preparation.
Unavailable or mismatched source metadata leaves the cached payload unchanged;
the cache path never makes the 160px embedded preview a universal priority or
bypasses an existing higher-resolution Shell cache result.

## Raster Effects semantics and Adobe comparison

`ColorAdjustmentState` remains the sole stored raster adjustment state. Its grain
size range/default are defined by `kGrainSizeMinimum/Maximum/Default` in
`src/edit_session.h`. The default 25 preserves the prior grain pixels; each
25-point size increment doubles the procedural particle diameter. Size is retained
in Session snapshots/equality/Undo/Redo; zero grain amount still produces no grain.

The following is a comparison of the current code with Adobe's publicly described
effect categories, not a claim of matching Adobe's proprietary formulas or pixels:

| Effect | Current Qiewer implementation | Adobe correspondence and limit |
| --- | --- | --- |
| Texture | Alpha-aware fine local luminance-mean residual, added to RGB | Smooths/accentuates detail, but may shift tonality; Adobe describes Texture as preserving color/tonality. |
| Clarity | Wider local luminance residual weighted toward midtones | Same local/edge contrast category; transfer function and edge treatment are not proven equivalent. |
| Dehaze | Dark-channel atmospheric transmission estimate, visible airlight estimate and transmission floor | Positive removes haze and negative adds it; the concrete estimator is Qiewer's implementation. |
| Vignette | Normalized radial falloff multiplying edge RGB | Positive lightens and negative darkens corners; no separate midpoint, roundness, feather or highlight-priority controls. |
| Grain | Deterministic interpolated scalar procedural noise, luminance-weighted amplitude and size-scaled sampling | Amount and particle-size roles correspond; no Adobe Roughness control or claim of the same noise model, size scale or image-blurring behavior. |

Public references checked on 2026-10-29: [Adobe Effects descriptions](https://helpx.adobe.com/lightroom/desktop/edit-photos/edit-photos.html#effects),
[Camera Raw Grain/Vignette/Dehaze](https://helpx.adobe.com/camera-raw/desktop/edit-and-enhance-images/tone-and-color/vignette-grain-effects-camera-raw.html),
and [Photoshop Grain adjustment](https://helpx.adobe.com/photoshop/desktop/create-manage-layers/color-adjustment-fill-layers/enhance-texture-with-grain.html).

## 1. ImageSurface

Clipboard Session replay consumes the full Working/sRGB source through the
existing Session renderer. Monitor-prepared preview bytes cannot replace that
input, and full-size copy must retain the Session's mask/annotation semantics.

`ImageSurface` is immutable storage + description. It describes:

- sample type: `UNorm8`, `UNorm16`, `Float16`, `Float32`;
- channel layout: Gray/RGB/BGR/RGBA/BGRA;
- alpha mode: none/opaque/straight/premultiplied;
- dimensions and row stride;
- color descriptor;
- backing: `CpuOwned`, `ExternalReadOnly`, `GpuDescriptor`, `SharedDescriptor`.

GPU/shared descriptors carry opaque owner-defined resource tokens. The Surface type itself does not become GPU/shared resource authority.

## 2. ColorDescriptor

A surface explicitly records:

- `ColorState`: `Source`, `Working`, or `DisplayPrepared`;
- `ColorEncoding`: Unknown/SRGB/LinearSRGB/SceneLinear/DisplayEncoded;
- `ColorProfileRef`: kind plus stable identity where the producer knows it.

Empty profile identity is allowed for legacy adapters that cannot reconstruct an embedded-profile identity. Consumers must not invent one.

## 3. ImageRendition

`ImageRendition` describes one viewable result and carries:

- source/decoded/output dimensions;
- Preview or Full quality;
- RAW/PSD/sequence/display-proxy provenance;
- edit preview/revision;
- immutable `GenerationTag`;
- source profile metadata and embedded-ICC acceptance flags;
- optional Working and DisplayPrepared surfaces.

A rendition is result data. It does not own the generation or request lifecycle.

Parallel ICC execution preserves that same color conversion contract on failure:
all submitted chunks retire before their transform objects and captured buffers
can be released. Exception cleanup does not publish partial output or substitute
untransformed pixels as a successful color result.
Thumbnail dimension filters consume real sourceWidth/sourceHeight (or a proven
non-proxy native decode), never the reduced payload axes. OCR presentation
normalizes CR, LF and CRLF to Win32 CRLF without changing line content; search
offsets are computed over that same displayed text, including cached results.

Extension-only browse classification is derived from
`external/QiewerAdvancedPreview/preview/include/qiewer_preview/format_catalogue.h`
by both the host image policy and PreviewCore probe. PDF remains under the
document authority. A recognized extension does not prove codec availability,
successful pixel decode, or Native quality. SVG retains the existing Shell
rendition path; its output cannot invent source-pixel dimensions or satisfy the
ordinary raster ViewportReady/Native contract. Its browse route does not admit
sequence detection; the shared catalogue carries that existing boundary.
AI is also excluded from numbered file-sequence playback by the catalogue's
`SequenceCandidate` feature. Folder indexing and direct sequence detection use
the same catalogue-backed predicate, so neither path keeps a separate AI rule.

The same catalogue now carries JPEG-family, editable and alpha-editable features.
Host policy queries these features for both paths and bare extensions without
changing supported formats, routes or codec availability. RAW companion membership,
UI filter/display labels, output suffixes and format-specific animation/HDR rules
retain their distinct existing semantics; APNG is not admitted to browse merely
because it appears in an animation exclusion. Thumbnail snapshots carry the exact
shared payload, source identity, pixel provenance and alreadyBadged flag; taking a
snapshot never promotes Shell pixels into clean main-view or Native authority.

Compare decodes HDR, EXR and Radiance PIC through the shared PreviewCore decoder.
TGA and DDS use the static PreviewCore browse presentation. Compare rejects
these texture sources and targets because its bounded raster path requires CPU
pixels for the pane.
The pane receives an opaque, tone-mapped static raster with source dimensions and
the existing monitor transform. Compare requests a bounded first frame and uses
its ordinary detail upgrade path for a full-size rendition. Single-image
browsing still presents the source through PreviewCore and exposes HDR observation
from the browsing toolbar.
The ordinary single-image gesture owner accepts the current flat PreviewCore
presentation for browsing actions. Hit testing uses the renderer's displayed
image bounds. Right-drag Compare reopens HDR, EXR and Radiance PIC through the
Compare rendition path. Clipboard image copy and OCR prepare a tone-mapped
static raster from the current, verified source. The running-window strip uses
the same display transfer for its bounded card rendition. Mutation and source
write operations keep their own capability checks.
The flat PreviewCore canvas uses the same neutral gray as ordinary raster
browsing. Canvas padding is encoded for the actual output surface separately
from the source pixels, including linear scRGB output.

For Sequence, a request's proxy route is not proof of pixel quality. Decoded
dimensions and full/native provenance decide whether CPU/GPU pixels satisfy
the current edge demand. A retained low-quality frame can display as fallback
while the existing Sequence owner requests and replaces it with better pixels.

A higher-quality replay of the same raster edit state is still rendition data.
It cannot create a document checkpoint or change the saved-state comparison.
Raster action/history and normalized crop/flip semantics belong to the existing
`DocumentSession`, as specified in `QIEWER_DOCUMENT_MODEL.md`.

Whole-image quarter turns are retained in the existing CropTransformState,
separately from the crop's fine correction angle. The existing Rotate90 recipe
executor permutes pixels and swaps the canvas axes; crop/flip bounds follow that
orientation. Crop-tool preview may hide its pending crop/fine-angle transform,
but it still presents accepted whole-image orientation. Rendered source mapping,
full-size save replay and Undo use that same Session value. A rotation animation
begins only after the corresponding complete preview has been accepted.

## 4. SurfaceView and RegionRequest

`SurfaceView` is a validated rectangle into one `ImageSurface`; it does not duplicate pixels or ownership.

`RegionRequest` contains source id, source rectangle, resolution level, halo, quality and a carried `GenerationTag`.

`ImageSourceCapabilities` must be truthful. `LegacyFullFrameCapabilities()` intentionally reports `region=false` and `nativePyramid=false`. A backend may advertise Region/NativePyramid only if it really performs partial/native-pyramid source decode; cropping a full decode does not qualify.

`PriorityClass` ordering is:

1. VisibleViewport
2. ForegroundFull
3. ImmediateNeighbor
4. ShortRetention
5. Thumbnail
6. Background

Priority is scheduling metadata inside an owner; it does not create a global scheduler.

## 5. GenerationTag contract

`GenerationTag` is an immutable numeric tag carried by Surface/Rendition/Region/IPC work. Only the original Runtime/Session authority may increment or invalidate its generation. Adapters, renderers, workers and surfaces may compare/carry the value only.

For IPC, `CanCommit(received,current)` is true only for a nonzero equal tag. Passing this test is necessary but not sufficient when the capability also validates path/page/request identity.

## 6. Canonical color direction

Bounded WebP decoder scaling produces premultiplied source PBGRA, before the
existing WIC metadata-based embedded-profile/orientation and monitor transforms.
Static lossy/lossless decoding still parses the required compressed stream;
output scaling is not source-region decoding. Animation, mismatched metadata or
unsupported inputs retain the existing decoder route.
TIFF browse sampling accepts only validated contiguous 8-bit RGB or CMYK strips
with supported compression and no extra samples. It preserves raw RGB/CMYK for
the existing input transform; it never interprets CMYK as RGB or bypasses ICC.
Selected source rows span the entire image. One-strip TIFF necessarily inflates
the entire strip. These approximate first frames retain original dimensions and
`firstFrameOnly` provenance and cannot satisfy Fit quality, even on a small window;
settled Fit and explicit Native use the normal quality paths.

When WIC scaling changes an oriented 32bpp CMYK source to PBGRA, the viewer
uses the validated embedded CMYK profile to transform the lazy source to sRGB
PBGRA before scaling. Only target-size pixels are copied; this route does not
advertise partial source decode. Native CMYK, CMYK alpha and the existing
default-profile/manual fallback retain their current paths. An absent, broken
or unsupported embedded profile cannot authorize the scaler's implicit color
conversion and still uses the existing decoder fallback.

```text
Source metadata / camera data
  -> Input Transform
  -> Working
  -> Display Transform
  -> DisplayPrepared
  -> Monitor / HDR output
```

Rules:

- Source bytes are not assumed to be sRGB when metadata says otherwise.
- Input transform occurs once on the Source -> Working boundary.
- Working data is the place for scene/working-space math.
- Display transform occurs once on Working -> DisplayPrepared.
- Monitor/HDR presentation consumes the prepared state appropriate to that presentation path; it must not redo the source/input transform.
- A renderer never guesses color space from file extension or pixel values.
- A decoder must not silently bake monitor output into pixels still labeled Source/Working.
- `DisplayPrepared` pixels must not be sent through the same display transform again.

The Model3D renderer adds its default camera-relative key, side fill and back
lights in scene-linear shading before tone mapping. The side and back lights
use lower intensity than the key. Ordinary models use restrained fill and
ambient illumination so the key shadow and changes in surface normal retain
visible depth; their shadow receiver bias is smaller than material preview's.
Shift-drag rotates the model light rig.
PBR material preview retains its dedicated adjustable key and HDR controls.

Raster Chroma results follow the same source/working direction. The bounded
interactive result is a rendition only; the owning `DocumentSession` records
the sampled color, selection mode, tolerance, edge and seed as semantic
operations. Full-quality preview and save replay `ApplyChromaKey` from the
immutable source, preserving premultiplied RGB edge decontamination instead of
promoting preview alpha as the save authority. The immutable prior Session state is replayed
before Chroma when the user sampled a displayed crop, retaining color and
annotation coordinates as well as geometry. A Session alpha buffer,
when present, is an additional manual mask applied after semantic replay and
does not replace or duplicate the Chroma result alpha.

This is the no-double-transform rule.

Raster Session colour replay accepts the normalized `srgbPixels` working
buffer only. An absent working buffer is a render failure; monitor-prepared
`displayPixels` cannot be promoted into editing data. Render clones retain
source CMYK, draft and first-frame provenance. A requested display copy remains
labelled Working/sRGB until the existing display preparation applies its transform.
BuildPreviewProxy follows the same boundary: an editor proxy requires Working
pixels. An explicitly requested display-only fallback remains display-only;
working and prepared display buffers are resampled independently with their
descriptors and alpha/provenance intact. Failed monitor conversion explicitly
labels its identity sRGB display fallback rather than leaving unknown colour.

Within the existing Session renderer, exposure uses linear-light EV; temperature
and tint are bounded sRGB channel gains. Tone, saturation, vibrance and HSL are
bounded display-referred adjustments. Negative vibrance never reverses chroma.
Texture uses a compact two-pass alpha-weighted box mean (`radius = clamp(edge / 1536, 1, 3)`) with a smooth noise gate and rational edge roll-off for positive boosts and non-inverting attenuation for negative smoothing, while clarity uses a broader guided filter mean with midtone weighting. Both preserve uniform regions and bound
their detail contribution. Dehaze estimates a local dark-channel transmission
and visible airlight, with a transmission floor; negative amounts add the same
estimated atmospheric veil. These are Qiewer algorithms, not a compatibility
claim for another editor's private processing.

Spatial effects run after ordinary colour adjustment and before vignette,
grain and inversion, on premultiplied working BGRA with straight-colour math
and unchanged alpha. Their temporary fields belong to the render invocation,
check its cancellation callback, and create no cache or Session authority.
Exactly neutral exposure and HSL stages are bypassed; a neutral global-colour
stage is skipped for spatial/grain/vignette/invert-only replay. Nonzero values
retain the same shared preview/save algorithm, order and premultiplied alpha.
Nonzero exposure reuses its exact floating-point result for equal working
channel/alpha byte pairs within one render invocation. Only encountered alpha
rows are evaluated; values stay float until the existing final pack. This
bounded, temporary lookup is neither a rendition cache nor a second algorithm
and is released with the render, including cancellation or failure.
During parameter scrubbing, global-colour-only requests reuse one read-only
Working input per gesture/view geometry on that same executor. Fit downsamples
the whole input to the central viewport demand; non-Fit copies only visible
source rows and bounds the ROI to that demand. The transient rendition carries
source dimensions and a separate source rectangle; it never enters history or
settled caches. ROI presentation retains the full-frame transform and replaces
alpha rather than compositing it twice. Mask, crop, annotations, Restore, spatial
effects, grain and vignette retain their required canonical input.
Global colour and final vignette/grain/invert passes use at most sixteen row
slices through the existing ParallelFor pool, with a small-image serial fallback.
Each slice owns its lazy exposure table and disjoint output rows. Cancellation
is checked within rows; all slices join before cancellation/failure returns.
Spatial filter ordering, float formulae and premultiplied alpha are unchanged.
Viewport/profile changes invalidate that result's presentation qualification;
mouse-up always requests the canonical settled working quality. Save replay
continues to reopen and render the source resolution.
Vignette uses pixel-centre normalized coordinates. Grain interpolates the existing
procedural field on a fixed 1024-cell long-edge image grid, so proxy and native
replay use the same field at the same normalized location. Local filter radii
scale with rendition size; bounded previews remain approximations of native
filtering, rather than becoming export pixel authority.

## 7. Existing ordinary raster path

Batch conversion prefers a source-native WIC pixel surface when the selected
encoder can preserve its color model. This carries CMYK JPEG/TIFF samples into
CMYK-capable JPEG/TIFF outputs, Gray samples into compatible grayscale outputs,
and RGB samples with a valid embedded RGB profile into compatible outputs with
that same profile. Supported lower- and higher-bit-depth or indexed inputs are
normalized to a compatible 8-bit format without changing their color model.
Orientation is applied before export; resizing stays in the source model. The
emitted color model and any source ICC profile are verified before publication.
A profile may accompany only samples that remain in that profile's color space;
normalized sRGB pixels must not be tagged with the old source profile. JPEG
alpha is still composited onto white in the source RGB color space when that
profile can be retained; compatible PNG/TIFF paths keep alpha. Unsupported
source/target combinations use the established normalized-sRGB `DecodeImageFile`
/ `ResizeForCustomCompression` path.

Both paths export through `EncodeImageToFile`, preserving its identity-bound
staging and metadata behavior. Animated inputs remain rejected. The dialog's
thumbnail is a projection, never the authority for exported pixels. Source dimensions
describe the real source; requested output dimensions are a plan, and byte size
is reported only from the actual completed output. Target formats are defined
once by `kBatchConversionFormats`; encoder GUID selection is an execution
mapping.

Ordinary JPEG/PNG and established WIC/libjpeg/TinyEXR paths may continue to use `DecodedImage` where production code already does. `DecodedImage -> ImageSurface/ImageRendition` adapters provide the shared contract without forcing every fast path through Document, IPC or a new decoder.

`DecodedImage::sourceCmyk` is source provenance for decode-peak admission and
the normal viewer's CMYK proof control. It does not relabel stored pixels or
change browse decode routing. The on-demand proof applies absolute colorimetric
ICC directly to source ink values, using an embedded or existing default CMYK
profile and the current monitor profile (sRGB if unavailable). Proof pixels are
display-prepared only. Browse, editing, export and thumbnail paths keep their
existing input and display transforms.

Delete/migrate a legacy raster path only for measured capability/performance benefit with its own Gate.

## 8. RAW

RawCore consumes unpacked RAW-domain samples and produces `linearWorkingRgb`. This is Working/scene-linear data. RawCore does camera/raw math and optional CUDA acceleration; it does not own monitor ICC/presentation.

The existing legacy bitmap adapter is a compatibility boundary from Working data to the established 8-bit viewer path. Unsupported RAW layouts use guarded legacy fallback rather than mislabeling unsupported data.

## 9. Unified Image Output (`ImageOutputIntent::AutoExportImage`, `ManualConvert`, `--quick-compress`, In-App Save)

Explorer's `QiewerExportImage` (`--export-image` and legacy `--export-psd`) and all
four in-app image context menus (`ShowImageContextMenu`, `ShowComparePaneContextMenu`,
`ShowNormalThumbnailBrowserContextMenu`, `ShowCompareThumbnailBrowserContextMenu`)
route through `StartAutoImageExport` / `RunAutoImageExportDialog` into the same
`ShowBatchConversionDialog(..., MakeBatchConversionCallbacks(), ImageOutputIntent::AutoExportImage)`
executor. `AutoExportImage`, `ManualConvert` (`ImageOutputIntent`), single-file
`RunQuickCompressionCommandLine` (`--quick-compress`), and in-app save paths
(`SaveImageOverPath`, `SaveImageOverOriginal`, `SaveImageToChosenPath`, `StartCompression`)
share the same encoding (`EncodeImageToFile`), single-open verification
(`VerifyEncodedImageFile` / `VerifySavedImageFile`), `FileCommitTransaction`
(`PublishNew` / `ReplaceSource`), and `SHChangeNotify` capabilities, while each mode
retains its own UI/document/session ownership. Eligible `AutoExportImage` extensions
derive solely from `fasticc::IsAutoExportImageExtension`
(`FormatFeature::{Psd, Ai, Raw}`), gated by `OperationGate::CanStartAutoImageExport`
(`CanStartBatchConversion` for `kOperationBatchConvert`), with clicked context-menu
targets and `AutoImageExportRequestContext` validated across unsaved-edit (`dirty_`)
prompts so edits are neither silently discarded nor replaced by `displayPixels`/thumbnails.

- **PSD/PSB**: `DecodePsdComposite` decodes at full native composite dimensions
  with no monitor profile (`8-bit`, or `16-bit -> 8-bit` MSB precision reduction),
  supporting RGB (`ConvertEmbeddedIccBgraToSrgb`), Gray (`ConvertEmbeddedIccGrayToSrgb`),
  and CMYK (`ConvertEmbeddedIccCmykToSrgb`) ICC profiles as well as `BatchNativeColorInput`
  preservation when the target container supports the color model (opaque CMYK -> JPEG
  retains CMYK + CMYK ICC; Gray/RGB+ICC retain native model/ICC when compatible;
  transparent CMYK -> PNG converts via ICC transform to sRGB with no CMYK ICC).
  `AutoExportImage` skips redundant sRGB conversion when a ready native buffer suffices
  and lazily falls back on unsupported native encoder negotiation. PSD/PSB files
  never bypass the composite decoder with in-process WIC `CreateDecoderFromFilename`
  metadata probing.
- **AI**: `AiElementDocument::Open` + streaming `ForEachAiArtboardForImageOutput`
  (using cancellation-aware `RenderArtboardForExport` directly without retained-scene
  overhead) renders one artboard at a time at full vector scale (`144 DPI`, bounded
  by `12288px` edge / `64M` pixel budget, carrying exact per-page DPI scaled on
  resize) into premultiplied sRGB (`32bppPBGRA`). Each page is encoded, verified,
  and published before rendering the next (`<stem>_page_1..N` for multi-artboard
  documents), with prior committed pages preserved and reported if a later page
  fails or is cancelled. Invalid/unsupported AI documents fail explicitly without
  XMP or Shell thumbnail fallback.
- **RAW**: `DecodeRawFullForImageOutput` runs `DecodeRawFullIsolated` (`raw_worker`
  full development with camera color/white-balance/orientation) and decodes the
  full bitmap via `DecodeWithWicMemory(..., L"", true, ...)`. RAW sources stay
  isolated from in-process WIC metadata decoding and never fall back to
  `DecodeRawPreviewIsolated`, embedded JPEG previews, or Shell thumbnails.
- **Automatic target, metadata, & verification**: The full decoded/native image's real
  alpha pixels select PNG (`HasMeaningfulAlpha` or `native.meaningfulAlpha`),
  otherwise JPEG (quality 95; JPEG saves never require alpha verification).
  Normalized sRGB saves strip incompatible ICC tags and normalize copied EXIF
  `ColorSpace` tags (`40961`) to `1` (`sRGB`). `VerifyEncodedImageFile` performs
  single-open validation of container, frame count, full dimensions, meaningful
  alpha (for PNG), pixel color model / ICC bytes (for native outputs), and sRGB/RGB
  ICC consistency (rejecting CMYK pixel formats or CMYK/Gray ICC leaks on normalized
  sRGB outputs unless `verifyNormalizedSrgbColor == false` for explicit lossless
  pass-through) before atomic `FileCommitTransaction::PublishNew` / `ReplaceSource`
  and `SHChangeNotify`.
- **In-App Edit Overwrite & Interactive Save Copy**: In-app overwrite saves
  (`SaveImageOverPath`, `SaveImageOverOriginal`) preserve the source's container
  format and color space: CMYK JPEG/TIFF sources convert rendered Working sRGB
  pixels back to `32bppCMYK` via the source's embedded CMYK ICC (or
  `SafeDefaultCmykProfile()`, which prioritizes `JapanColor2001Coated.icc` before
  `USWebCoatedSWOP.icc` and `RSWOP.icm`) and verify the emitted CMYK color model/ICC before
  replacement; RGB sources with a valid embedded RGB ICC preserve that profile on
  compatible non-PNG containers. Interactive Save Copy (`ShowSaveCopyOptionsDialog`
  in `src/ui/save_copy_dialog.*`, invoked before `QueueEditCommit` / `SaveCurrentEdits`
  copy commits) lets users select mainstream output formats (`JPEG`, `PNG`, `GIF`,
  `TIFF`, `BMP`), JPEG quality, and—when the source is CMYK—choose between `CMYK`
  (for CMYK-capable JPEG/TIFF) and `RGB (sRGB)`, while defaulting via `ResolveDefaultCopyFormat`
  from `AppSettings::saveOpaqueAsJpeg` (default `true`) and `AppSettings::editDefaultSaveFormat`.
- **Viewer CMYK Display & Format-Badge Conversion Policy**: Originally-CMYK sources
  (across CMYK raster formats and CMYK PDFs) render via standard screen-adapted ICC
  transforms and display a read-only `<FMT> · CMYK` badge in Normal and Compare modes
  without a D50 absolute-colorimetric paper-proof toggle. Interactive badge-driven
  `RGB ↔ CMYK` conversion is enabled only for originally-RGB sources, and its in-session
  CMYK preview converts via standard ICC (`ConvertEmbeddedIccCmykToSrgb` / WIC fallback)
  rather than D50 paper-white proofing.

The PSD record projection preserves signed document-pixel bounds, including
pixels outside the canvas. Original layer RGBA can be decoded lazily at those
bounds for supported formats. The original Alpha is independent of the
pixel mask. The projection carries group blend mode, opacity, fill opacity,
and mask bounds, flags, default outside Alpha, and vector path coordinates.
Curves LUTs, text affine transforms, effects, and Smart Object source and
instance placement are available as parsed metadata. The native serializer
retains additional blocks and their padding for features it does not rewrite.

The PSD viewport shader composites supported RGB8 layer stacks in document
color space. Premultiplied textures are sampled before their straight colors
are used in the blend formula. A clipped stack retains the base layer's
coverage, and Curves applies channel tables before the master table. The
viewport renderer includes legacy and modern RGB Color Overlay on supported
layer stacks. A modern style descriptor must have supported effect settings
or disabled effects for the renderer to accept it. A solid vector shape can
use its saved layer coverage. An opaque native RGB8 PSD or PSB embedded in an
unscaled, axis-aligned Smart Object instance can supply a shared source bitmap.
The renderer compares its premultiplied pixels with the saved instance pixels
before sharing the resource. Other Smart Object instances use their saved RGBA.

For untagged RGB8 text the viewport models Photoshop's 1.45 text blend gamma
with the sRGB transfer function. The gamma affects color interpolation and
preserves the composited Alpha. The completed graph uses Direct2D to convert a
supported embedded RGB profile to sRGB for display. Supported RGB16 stacks
sample native raw and PackBits channels and blend in premultiplied RGBA32F.
An RGB16 stack that requires active pixel masks, Curves, layer effects or new
text rasters uses raster presentation. RGB32, non-RGB and other unsupported
stacks also use raster presentation.

Native RGB8 text reconstruction composites the old and new layer stacks over
the affected region on the CPU. It checks the original reconstruction against
the saved merged pixels and requires coverage that its RGB output can preserve.
An unverified glyph patch remains provisional. The session's write path
requires a verified native composite independently of GPU preview availability.

## 10. AI

AI import normalizes existing PDFium/native-recovery objects into renderer-neutral geometry/text/style/image/provenance. Neutral content and `QiewerDocument` shadow data do not replace the existing AI session authority. Retained rendering/spatial indexing consumes neutral content and tracks dirty render state, not a second document session.

PDFium used here is an AI object backend, not the ordinary PDF browse backend.

## 11. Shared/external backing

A Surface backed by an external/GPU/shared resource holds only the lifetime/token contract supplied by its owner. IPC `ResourceLease` and transferred Win32/DXGI handles have explicit release/reset lifetime; they are not copied into a second resource manager.

## 12. Required review questions

Any new pixel path must answer:

- What is the actual sample/layout/alpha/backing?
- Is its color state Source, Working or DisplayPrepared?
- Who owns the source profile identity?
- Which exact stage applies input and display transforms?
- Who owns generation/cancel/commit?
- Does the backend really support region decode?
- Does it preserve the ordinary fast path?

## 13. Logical paths and file-version snapshots

`MakeLogicalPathKey` in `path_utils` is the single process-local indexing rule
for ordinary CPU Native/Proxy, GPU Native/Proxy, thumbnail pixel/bitmap,
prefetch/in-flight/protection and folder fingerprint lookups. `LogicalPathKey`
is a typed logical index; its retained `DisplayPath` is used explicitly at file
operation boundaries. It is neither a physical file identity nor a generation.
Existing edit preview tokens use a separate presentation namespace.

Ordinary Win32 paths resolve relative inputs against the captured request/folder
cwd, normalize separators and dot segments without crossing the drive/share
root, and fold case only after background ingest has established insensitive
semantics along the ancestor chain. Sensitive, reparse/unsupported and unknown
policies use exact case. A linguistic case expansion that differs from Windows
ordinal comparison also retains exact spelling for that name, while preserving
the collected directory policy for other names. Ambiguous drive/root-relative
inputs and ordinary trailing dot/space spellings have no cache key.
Extended/device namespaces keep
literal spelling and do not alias ordinary paths, including extended UNC and
long paths. Hard links, symlinks and 8.3 names have no promised logical alias
reuse; file-version validation remains independent.

`FolderFileFingerprint` carries the background-acquired `FileIdentityRecord`,
including its existing physical/fallback identity and normalized path. Size/time
enumeration alone never establishes a trusted identity. UI cache hits read this
snapshot without stat/open/canonicalization; missing identity means MISS and the
existing load/scan worker replenishes it. Refresh invalidates changed paths in
CPU/GPU/thumbnail qualities and folder snapshots; decode pre/post identity and
the existing final generation/currentness checks remain required.


## Ordinary raster presentation and detail quality

For static ordinary raster browsing in Fit mode, Presentation Terminal is an
ICC/display-prepared rendition whose two decoded axes cover the aspect-correct
visible viewport with 25 percent filter/overscan headroom, capped at source size.
Unknown source dimensions, Draft, animation, sequence and edit renditions do not
prove this terminal. A larger source alone cannot require a visible Native swap.
Resize, DPI, orientation or display preparation may make an old proxy insufficient.
Explorer cache-only bitmap dimensions are thumbnail dimensions, never source
dimensions. Keep unknown source metadata unknown. Settled ordinary raster
feedback that cannot prove Viewport Ready requests the existing bounded source
decode even when no larger source dimensions are yet known.

Native is Detail Terminal for 100 percent, actual zoom demand and pixel/edit/save
operations. Its existing identity, currentness and stable atomic presentation
checks remain required. Idle Native may populate the existing CPU detail slot
without changing the accepted Fit presentation. Proxy and Native use the same
logical path, trusted identity and owner budgets; a late smaller ordinary proxy
cannot downgrade a larger resident proxy for that source version. Eviction still
permits a cold decode and the existing 720-pixel FastView fallback.

Ordinary JPEG browse geometry may use source aspect only when the decoder verifies
that the preview pixels span the complete oriented source. The logical view width
stays equal to the decoded buffer width, preserving raster-relative zoom and
pixel-local callers; its logical height is that width multiplied by the verified
oriented source height/width ratio, including fractional heights. Fit, destination
and zoom anchors use this logical extent. Screen-to-raster pointer mapping continues
to use the actual buffer dimensions. Proxy-to-detail conversion uses the resolved
logical dimensions on both axes, so verified preview and detail share one aspect;
unverified Shell thumbnails retain their own bitmap geometry and never inherit
guessed source dimensions.

A trusted, resident Fit rendition that already proves Viewport Ready supplies the
first accepted frame on navigation, including a Native cache hit with no GPU bitmap.
Large uploads keep the previous complete presentation until the existing cooperative
foreground staging is complete; they must not introduce a low-quality first frame
solely because the cached pixels are Native. Cold or insufficient cache entries and
specialized format/detail policies retain their existing feedback routes.

Large same-source quality replacement copies the already display-prepared
PBGRA rows or guttered tiles through the same cooperative presentation slot.
It applies no additional color or alpha transform. The captured monitor profile
and color refresh generation qualify every slice and final swap. Incomplete
staging stays off screen. The existing proxy-to-native scale/center/anchor conversion
occurs once, only when the complete current bitmap is accepted. Both ease
start/target scales move into the new raster space with the current/target zoom;
image anchors use the resolved logical width and height ratios. Verified JPEG
geometry uses one source aspect on both axes, preventing rounded embedded-preview
dimensions from moving the vertical anchor on the following frame.

Viewport Ready performs the existing ICC/display preparation. `icc` wall-time
percentiles and `icc_thread_cpu` thread CPU totals in existing diagnostics measure
work, including parallel ICC tasks; they do not grant quality or commit eligibility.

A bounded JPEG Fit request applies the same aspect-correct viewport bound to
the final working raster, not only to reduced-IDCT selection. A fast IDCT rung
may return Native-sized pixels when its smaller rung cannot cover the viewport;
the existing preview resampler then produces the requested Fit rendition before
monitor preparation and cache admission. Preserve oriented source dimensions,
ICC outcome, cancellation and the separate Native/detail slot. Edge-zero requests
remain full-resolution, and oversized Native payloads do not become speculative
Fit cache hits merely because this bounded decode has already run.

The PSD editor host-composite callback uses DecodePsdComposite source ICC/CMYK
input conversion and consumes its premultiplied sRGB pixels, never monitor
prepared output. Conversion to native RgbRaster removes premultiplication and
retains alpha. It supplies merged source preview pixels only and cannot imply
support for native text mutation in an unsupported document color mode.

### Phase 3 presentation, HDR, and raster/RAW kernel contract

- **Main 2D presentation & HDR opt-in (M3-1)**: `ViewerApp` presents through Direct2D 1.1 `ID2D1DeviceContext` over a DXGI Flip-Model swap chain (`DXGI_SWAP_EFFECT_FLIP_DISCARD`, with `QIEWER_LEGACY_D2D_HWND_RT=1` rollback). Settled scaled draws use `D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC`, >=3× pixel inspection uses `NEAREST_NEIGHBOR`, interactive pan/zoom uses `LINEAR`, and ~1:1 draws snap destinations to integer device pixels. Opt-in 10/16-bit HDR (`QIEWER_HDR_SWAPCHAIN=1` on HDR-capable displays) uses `DXGI_FORMAT_R16G16B16A16_FLOAT` (`DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709`) preserving the single-direction no-double-transform rule.
- **Float raster editing & spatial filters (M3-3)**: `EditSession` evaluates global, spatial (Dehaze/Texture/Clarity), and finish stages in one unquantized straight-float `[b, g, r, a]` working buffer before final sRGB encoding with zero-bias Interleaved Gradient Noise dithering (`[-0.49, +0.49]`) on continuous adjustments. `LocalGuidedFilter` runs multithreaded with hue-preserving luminance ratios and deterministic slice-reduced Dehaze airlight estimation.
- **Anti-aliased downscaling & geometry transforms (M3-3)**: `image_scale` applies widened anti-aliased Lanczos3 kernels on downscaling (`filterScale < 1`) with float horizontal staging and runtime CPUID/OSXSAVE-dispatched AVX2+FMA (`src/image_scale_avx2.cpp`) plus SSE2 fallback. `EditRecipe` executes rotated crops (Catmull-Rom) and 90°/180°/270°/flip transforms in parallel (32×32 tiled transpose).
- **RawCore, ChromaKey, and PNG perceptual kernels (M3-3)**: `RawCore` runs parallel Bayer prep/demosaic with 16384-entry sRGB/legacy LUTs and a 20×20 CUDA `__shared__` halo tile accelerator (CPU fallback mandatory); `ChromaKey` uses parallel mask softening and O(N) 2-pass Chamfer foreground color propagation; `PngQuantizer`/`PngPerceptual` use unpremultiply LUTs and parallel perceptual scoring while keeping alpha byte-exact at every lossy quality.


The temporary entry frame is a separate premultiplied sRGB presentation copy
from the currently displayed file identity's working `srgbPixels` (never
monitor-prepared `displayPixels`), capped at a 1536-pixel edge. The editor
composites its premultiplied BGRA over the canvas checkerboard for display,
matching the sRGB composite preview prepared from the opened document for
editing and save workflows.
