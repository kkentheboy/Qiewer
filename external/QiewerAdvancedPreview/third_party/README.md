# Dependency source staging

This directory is intentionally empty in the clean PR archive except for this note.
`tools/prepare_deps.ps1` downloads pinned `ufbx.h`, `ufbx.c`, and `cgltf.h` into their respective subdirectories before configure/build.
OpenEXR/Imath/libdeflate are built under `_deps/` and are not vendored into the PR archive.
