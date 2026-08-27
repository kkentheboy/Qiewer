# Suggested PR description

## Qiewer AdvancedPreview integration framework

This PR introduces a hostable 3D/HDR/PBR preview module derived from the validated ModelPeek prototype without embedding a second viewer application into Qiewer.

### Main changes
- separates capability detection from explicit Advanced mode;
- keeps ordinary Qiewer raster decoding authoritative;
- adds browse routing for model, EXR/HDR/PIC, TGA and DDS;
- defers heavy decode during fast navigation and never decodes models until explicit entry;
- provides Model3D, HDR360 and PBR toolbar profiles;
- moves renderer/loaders behind `PreviewSession` and `QiewerPreviewBridge`;
- uses Qiewer's generation/latest-wins ownership rather than module-owned worker/message loops;
- retains a standalone harness so PreviewCore can be tested independent of mainline changes.

### Integration constraints
- no image editing in HDR/3D/PBR mode in this PR;
- no replacement of existing Qiewer JPG/PNG/TIFF/RAW decode paths;
- TinyEXR thumbnail path remains untouched; PreviewCore uses official OpenEXR;
- Model3D must stay outside ordinary F-thumbnail/Next/Previous/Compare navigation; HDR/EXR/TGA/DDS remain image-side and must respect the ordinary raster/Preview2D prefetch ownership.

### UI
A single Advanced Preview button appears immediately to the right of Sequence and enables only when the current file exposes Model3D/HDR360/PBR capability.
