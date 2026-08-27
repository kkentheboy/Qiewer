# Format routing

| Source | Normal browse | Advanced button | Heavy load rule |
|---|---|---|---|
| JPG/PNG/TIFF/RAW/etc | existing Qiewer path | PBR only when related maps are found | existing Qiewer rules |
| FBX/OBJ/STL/GLB/GLTF | lightweight placeholder | Model3D | decode only after button click |
| EXR | PreviewCore HDR 2D | Hdr360 when explicit envmap or 2:1 candidate | header first; pixel decode deferred during fast browse |
| HDR/PIC | PreviewCore HDR 2D | Hdr360 when 2:1 candidate | header first; pixel decode deferred during fast browse |
| TGA/DDS | PreviewCore 2D | PBR when related maps are found | decode deferred during fast browse |

EXR rules:

- `envmap=LATLONG`: explicit environment evidence; Hdr360 capability. Normal browse still remains 2D until the user clicks Advanced Preview.
- 2:1 without envmap: candidate only; normal browse stays 2D. Clicking Advanced Preview may enter 360.
- multilayer/AOV channel names do not force 360.

Do **not** route ordinary Qiewer formats through PreviewCore merely because PreviewCore/WIC could decode them. Existing mature Qiewer decode remains authoritative.
