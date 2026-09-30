# Fast navigation and lazy loading

The directory scan may discover `001.jpg`, `chair.fbx`, `002.jpg`, `studio.exr` and `wood_basecolor.png`, but the ordinary 2D browse chain exposes only the 2D image entries. `chair.fbx` is a standalone document opened explicitly in its own Qiewer window.

## Directory scan

Use `ShouldIncludeInBrowse()` / `ProbeExtensionOnly()` only. No OpenEXR header read, PBR directory scan, FBX parse or GPU upload is permitted in the folder enumeration loop.

## Route policy

- `HostRaster`: Qiewer keeps its current prefetch/cache rules.
- `ModelPlaceholder`: never admit it to ordinary 2D Next/Previous/F-thumbnail/Compare navigation. Use it only for an explicitly opened model document; stage a lightweight placeholder before realtime interaction.
- `DeferredPreview2D`: while Qiewer says navigation is fast/bursting, arm a settle request instead of decoding. The package recommends 140 ms for preview-owned formats; Qiewer may reuse its existing browse-settle timer if that is simpler.

## Generation rule

Every settle/worker request captures Qiewer's current `loadGeneration_` and path. A later navigation invalidates it. No stale result may upload/commit into the visible viewport.

## Prefetch rule

Qiewer's ordinary adjacent/thumbnail prefetch queues must skip `ModelPlaceholder`. `DeferredPreview2D` stays in the 2D image chain but keeps its deferred-decode policy. A model may exist in the directory snapshot for explicit-open bookkeeping, but it must never become an ordinary thumbnail/Next/Previous/Compare candidate.

This is the most important mainline hook after extending `ScanImageFolder()`.
