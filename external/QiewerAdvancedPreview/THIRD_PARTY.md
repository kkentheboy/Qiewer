# Third-party dependencies

This PR package intentionally does **not** ship downloaded dependency sources or build output.
Run `tools/prepare_deps.ps1` (or the VS Code build task) once on Windows to fetch the pinned sources and build the cached static OpenEXR stack.

Pinned dependencies:

- ufbx: commit `fcc5d6ba444cfd3eb80677dba5e37e493941abe5` (v0.23.0 integration)
- cgltf: commit `85cd62382dfea638278962690cf515023f33ed00`
- OpenEXR: `3.3.12`
- Imath: `3.1.12`
- libdeflate: `1.18`

`tools/prepare_deps.ps1` also copies the corresponding license texts into `licenses/` after preparation.
Qiewer's existing TinyEXR ownership is not changed by this package.
