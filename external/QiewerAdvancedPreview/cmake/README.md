# CMake integration

The first integration intentionally keeps CMake wiring in the module root `CMakeLists.txt` so Qiewer can vendor this directory with a single `add_subdirectory()`.
No Qiewer-mainline-specific CMake helper is required here yet.
