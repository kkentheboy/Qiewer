cmake_minimum_required(VERSION 3.21)
project(QiewerAdvancedPreviewPR VERSION 0.3.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
    message(FATAL_ERROR "Qiewer AdvancedPreview is Windows-only")
endif()

set(_QIEWER_PREVIEW_HARNESS_DEFAULT OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_QIEWER_PREVIEW_HARNESS_DEFAULT ON)
endif()
option(QIEWER_PREVIEW_BUILD_HARNESS "Build standalone PreviewCore harness" ${_QIEWER_PREVIEW_HARNESS_DEFAULT})
option(QIEWER_PREVIEW_ENABLE_QUADWILD "Build the optional QuadWild numerical core" OFF)
set(QIEWER_PREVIEW_OPENEXR_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/_deps/openexr-install" CACHE PATH "Prepared OpenEXR prefix")

set(_QIEWER_PREVIEW_MISSING_DEPS "")
foreach(_required_file
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ufbx/ufbx.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ufbx/ufbx.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cgltf/cgltf.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/meshoptimizer.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/simplifier.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/xatlas/xatlas.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/xatlas/xatlas.cpp"
    "${QIEWER_PREVIEW_OPENEXR_PREFIX}/lib/cmake/OpenEXR/OpenEXRConfig.cmake"
    "${QIEWER_PREVIEW_OPENEXR_PREFIX}/lib/cmake/Imath/ImathConfig.cmake")
    if(NOT EXISTS "${_required_file}")
        list(APPEND _QIEWER_PREVIEW_MISSING_DEPS "${_required_file}")
    endif()
endforeach()
if(_QIEWER_PREVIEW_MISSING_DEPS)
    string(JOIN "\n  - " _missing_text ${_QIEWER_PREVIEW_MISSING_DEPS})
    message(FATAL_ERROR
        "Qiewer AdvancedPreview dependencies are not prepared.\n"
        "Use build_release.bat or tools/vscode_build.bat, or run:\n"
        "  powershell -NoProfile -ExecutionPolicy Bypass -File external/QiewerAdvancedPreview/tools/prepare_deps.ps1\n"
        "Missing:\n  - ${_missing_text}")
endif()

list(PREPEND CMAKE_PREFIX_PATH "${QIEWER_PREVIEW_OPENEXR_PREFIX}")
find_package(Imath CONFIG REQUIRED)
find_package(OpenEXR CONFIG REQUIRED)

add_library(QiewerPreviewCore STATIC
    preview/src/asset_loaders.cpp
    preview/src/preview_probe.cpp
    preview/src/preview_renderer.cpp
    preview/src/preview_session.cpp
    preview/src/pbr/pbr_generator.cpp
    preview/src/pbr/pbr_export.cpp
    preview/src/optimize/mesh_cleanup.cpp
    preview/src/optimize/instant_remesher.cpp
    preview/src/optimize/mesh_optimize_pipeline.cpp
    preview/src/optimize/unlit_texture_transfer.cpp
    preview/src/optimize/model_exporter.cpp
    preview/src/third_party_impl.cpp
    third_party/ufbx/ufbx.c
    third_party/meshoptimizer/allocator.cpp
    third_party/meshoptimizer/indexgenerator.cpp
    third_party/meshoptimizer/simplifier.cpp
    third_party/meshoptimizer/vcacheoptimizer.cpp
    third_party/meshoptimizer/vfetchoptimizer.cpp
    third_party/xatlas/xatlas.cpp
)
add_library(Qiewer::PreviewCore ALIAS QiewerPreviewCore)

target_include_directories(QiewerPreviewCore
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/preview/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ufbx"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cgltf"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/xatlas"
)
target_compile_definitions(QiewerPreviewCore PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
target_link_libraries(QiewerPreviewCore PUBLIC
    OpenEXR::OpenEXR
    d3d11 dxgi d3dcompiler windowscodecs ole32
)

if(QIEWER_PREVIEW_ENABLE_QUADWILD)
    set(_quadwild_prefix "${CMAKE_CURRENT_SOURCE_DIR}/_deps/quadwild/install")
    find_package(Eigen3 CONFIG REQUIRED PATHS "${_quadwild_prefix}/share/eigen3/cmake" NO_DEFAULT_PATH)
    find_package(highs CONFIG REQUIRED PATHS "${_quadwild_prefix}/lib/cmake/highs" NO_DEFAULT_PATH)
    target_sources(QiewerPreviewCore PRIVATE
        preview/src/optimize/quadwild/quadwild_field.cpp
        preview/src/optimize/quadwild/quadwild_integer.cpp
        preview/src/optimize/quadwild/quadwild_templates.cpp)
    target_link_libraries(QiewerPreviewCore PRIVATE Eigen3::Eigen highs::highs)
    target_compile_definitions(QiewerPreviewCore PRIVATE EIGEN_MPL2_ONLY
        PUBLIC QIEWER_PREVIEW_ENABLE_QUADWILD=1)
endif()

add_library(QiewerPreviewBridge STATIC
    integration/qiewer/qiewer_preview_route.cpp
    integration/qiewer/qiewer_preview_bridge.cpp
)
add_library(Qiewer::PreviewBridge ALIAS QiewerPreviewBridge)
target_include_directories(QiewerPreviewBridge
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/preview/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/integration/qiewer"
)
target_link_libraries(QiewerPreviewBridge PUBLIC QiewerPreviewCore)
target_compile_definitions(QiewerPreviewBridge PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)

# PR12: realtime Model3D parsing, texture decode and GPU rendering live in this
# persistent subprocess. Its only rendered output is a DXGI shared NT texture.
get_filename_component(_QIEWER_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_executable(QiewerModelWorker tools/model_worker.cpp)
target_include_directories(QiewerModelWorker PRIVATE "${_QIEWER_REPO_ROOT}/src")
target_link_libraries(QiewerModelWorker PRIVATE QiewerPreviewCore)
target_compile_definitions(QiewerModelWorker PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
set_target_properties(QiewerModelWorker PROPERTIES
    OUTPUT_NAME "QiewerModelWorker"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

if(MSVC)
    foreach(target QiewerPreviewCore QiewerPreviewBridge QiewerModelWorker)
        set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(${target} PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8
            $<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/GL>)
        target_link_options(${target} PRIVATE
            $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    endforeach()
    set_source_files_properties(third_party/ufbx/ufbx.c PROPERTIES LANGUAGE C)
    set_source_files_properties(
        third_party/meshoptimizer/allocator.cpp
        third_party/meshoptimizer/indexgenerator.cpp
        third_party/meshoptimizer/simplifier.cpp
        third_party/meshoptimizer/vcacheoptimizer.cpp
        third_party/meshoptimizer/vfetchoptimizer.cpp
        third_party/xatlas/xatlas.cpp
        PROPERTIES COMPILE_OPTIONS "/W0")
endif()

if(QIEWER_PREVIEW_BUILD_HARNESS)
    add_executable(ModelPeekHarness WIN32 demo/main.cpp)
    target_link_libraries(ModelPeekHarness PRIVATE QiewerPreviewBridge comdlg32 shell32 user32 gdi32)
    target_compile_definitions(ModelPeekHarness PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    )
    if(MSVC)
        set_property(TARGET ModelPeekHarness PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(ModelPeekHarness PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8
            $<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/GL>)
        target_link_options(ModelPeekHarness PRIVATE
            $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    endif()
endif()

add_executable(QiewerPreviewPbrTests tests/pbr_generator_tests.cpp)
target_link_libraries(QiewerPreviewPbrTests PRIVATE QiewerPreviewCore)
target_compile_definitions(QiewerPreviewPbrTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
    set_property(TARGET QiewerPreviewPbrTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPreviewPbrTests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /UNDEBUG)
endif()
add_test(NAME QiewerPreviewPbrTests COMMAND QiewerPreviewPbrTests)

add_executable(QiewerModelOptimizeTests tests/model_optimize_tests.cpp)
target_link_libraries(QiewerModelOptimizeTests PRIVATE QiewerPreviewCore)
target_compile_definitions(QiewerModelOptimizeTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
set_target_properties(QiewerModelOptimizeTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MSVC)
    set_property(TARGET QiewerModelOptimizeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerModelOptimizeTests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /UNDEBUG)
endif()
add_test(NAME QiewerModelOptimizeTests COMMAND QiewerModelOptimizeTests)
set_tests_properties(QiewerModelOptimizeTests PROPERTIES TIMEOUT 120)

add_executable(QiewerModelWorkerTests tests/model_worker_tests.cpp)
target_include_directories(QiewerModelWorkerTests PRIVATE "${_QIEWER_REPO_ROOT}/src")
target_link_libraries(QiewerModelWorkerTests PRIVATE d3d11 dxgi)
target_compile_definitions(QiewerModelWorkerTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
add_dependencies(QiewerModelWorkerTests QiewerModelWorker)
set_target_properties(QiewerModelWorkerTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MSVC)
    set_property(TARGET QiewerModelWorkerTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerModelWorkerTests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /UNDEBUG)
endif()
add_test(NAME QiewerModelWorkerTests COMMAND QiewerModelWorkerTests)
set_tests_properties(QiewerModelWorkerTests PROPERTIES TIMEOUT 120)

add_executable(QiewerModelWorkerHostCrashTests tests/model_worker_host_crash_tests.cpp)
target_include_directories(QiewerModelWorkerHostCrashTests PRIVATE "${_QIEWER_REPO_ROOT}/src")
target_compile_definitions(QiewerModelWorkerHostCrashTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
add_dependencies(QiewerModelWorkerHostCrashTests QiewerModelWorker)
set_target_properties(QiewerModelWorkerHostCrashTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MSVC)
    set_property(TARGET QiewerModelWorkerHostCrashTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerModelWorkerHostCrashTests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /UNDEBUG)
endif()
add_test(NAME QiewerModelWorkerHostCrashTests COMMAND QiewerModelWorkerHostCrashTests)
set_tests_properties(QiewerModelWorkerHostCrashTests PROPERTIES TIMEOUT 60)

# TASK Batch 06 explicitly requires >15 minutes of repeated 3D operation with no
# sustained handle/private-commit/dedicated-VRAM growth. This is a mandatory long
# gate, not a shortened smoke test.
add_executable(QiewerModelWorkerSoakTests tests/model_worker_soak_tests.cpp)
target_include_directories(QiewerModelWorkerSoakTests PRIVATE "${_QIEWER_REPO_ROOT}/src")
target_link_libraries(QiewerModelWorkerSoakTests PRIVATE d3d11 dxgi pdh psapi advapi32)
target_compile_definitions(QiewerModelWorkerSoakTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
add_dependencies(QiewerModelWorkerSoakTests QiewerModelWorker)
set_target_properties(QiewerModelWorkerSoakTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
if(MSVC)
    set_property(TARGET QiewerModelWorkerSoakTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerModelWorkerSoakTests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /UNDEBUG)
endif()
add_test(NAME QiewerModelWorkerSoakTests COMMAND QiewerModelWorkerSoakTests)
set_tests_properties(QiewerModelWorkerSoakTests PROPERTIES TIMEOUT 1200 LABELS "isolated;3d-worker;soak")
