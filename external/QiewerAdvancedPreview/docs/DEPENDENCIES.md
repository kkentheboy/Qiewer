# Dependencies

- ufbx: pinned source, FBX/OBJ loader, no Assimp.
- cgltf: pinned source, GLB/GLTF loader.
- official OpenEXR 3.3.12 + Imath 3.1.12 + libdeflate 1.18: static cached dependency built by `tools/prepare_deps.ps1`.
- Windows WIC: common texture decode.
- D3D11/DXGI/D3DCompiler: rendering.

Qiewer's pre-existing TinyEXR usage (notably Explorer thumbnail code) stays outside this module. This package must not change or replace it in the first merge.

Pinned lightweight source revisions are recorded in `tools/prepare_deps.ps1`; the clean ZIP does not ship build caches.
