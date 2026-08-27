# Validation

Completed for v2:

- GCC C++17 Release build with `-Wall -Wextra -Wpedantic`: pass.
- CMake standalone build: pass.
- Generator/export unit tests: pass.
- AddressSanitizer + UndefinedBehaviorSanitizer tests: pass.
- ZIP bundle checked with standard `unzip -t`: pass for all six generated TGA maps.
- Cancellation smoke test: pass.
- 4096x4096 synthetic full-map generation on the current Linux tool container:
  - default parameters: ~1.55 s generation, ~282 MB peak RSS;
  - Ground preset (Seamless + Delight): ~2.51 s generation, ~282 MB peak RSS.

Those timings are reference measurements only, not Windows/i5-13600KF claims.
The Windows-only WIC PNG/JPEG branch is source-reviewed here but must be compiled
and smoke-tested in the actual Windows Qiewer/AdvancedPreview build after merge.
