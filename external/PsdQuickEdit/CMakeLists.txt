cmake_minimum_required(VERSION 3.20)

add_library(QiewerPsdQuickEdit STATIC
    ../../src/icc_color.cpp
    ../../src/performance_metrics.cpp
    ../../src/file_commit_transaction.cpp
    ../../src/file_identity.cpp
    ../../src/path_utils.cpp
    src/psd_quick_edit_window.cpp
    src/psd_text_core.cpp
    src/psd_backend.cpp
    src/psd_document_adapter.cpp
    src/psd_viewport_compositor.cpp
    src/text_rasterizer_win.cpp
    src/thumbnail_encoder_win.cpp
    src/image_replace_win.cpp
    src/psd_batch_package.cpp
)

# NMake's localized include output may omit these implementation slices from
# compiler dependencies. Keep edits to a slice rebuilding its owning unit.
set_property(SOURCE src/psd_quick_edit_window.cpp APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/psd_quick_edit_window.layers.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/psd_quick_edit_window.preview.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/psd_quick_edit_window.canvas.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/psd_quick_edit_window.io.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/psd_quick_edit_window.controls.inc"
)

target_compile_features(QiewerPsdQuickEdit PRIVATE cxx_std_20)
target_include_directories(QiewerPsdQuickEdit PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/src"
)
target_compile_definitions(QiewerPsdQuickEdit PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    # Qiewer itself is built with the static MSVC CRT (/MT in Release, /MTd in Debug).
    # Keep this static library on the exact same runtime; otherwise the final exe
    # fails with LNK2038 RuntimeLibrary MD_DynamicRelease vs MT_StaticRelease.
    set_property(TARGET QiewerPsdQuickEdit PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPsdQuickEdit PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()

target_link_libraries(QiewerPsdQuickEdit PUBLIC
    d2d1
    d3d11
    d3dcompiler
    dxguid
    dwrite
    windowscodecs
    shlwapi
    comdlg32
    ole32
    imm32
    shell32
    comctl32
    user32
    gdi32
    dwmapi
    xmllite
    urlmon
    oleaut32
)
if(TARGET QiewerHslColorPickerObj)
    target_link_libraries(QiewerPsdQuickEdit PUBLIC QiewerHslColorPickerObj)
else()
    target_sources(QiewerPsdQuickEdit PRIVATE ../../src/ui/hsl_color_picker_popup.cpp)
endif()

add_executable(QiewerPsdQuickEditTests tests/core_selftest.cpp ../../src/diagnostics.cpp)
target_link_libraries(QiewerPsdQuickEditTests PRIVATE QiewerPsdQuickEdit d3d11 dxgi dwmapi)
target_compile_features(QiewerPsdQuickEditTests PRIVATE cxx_std_20)
if(MSVC)
    set_property(TARGET QiewerPsdQuickEditTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPsdQuickEditTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus /UNDEBUG)
endif()
add_test(NAME QiewerPsdQuickEditTests COMMAND QiewerPsdQuickEditTests --core)
set_tests_properties(QiewerPsdQuickEditTests PROPERTIES RUN_SERIAL TRUE)
add_test(NAME QiewerPsdQuickEditGuiTests COMMAND QiewerPsdQuickEditTests --gui)
set_tests_properties(QiewerPsdQuickEditGuiTests PROPERTIES
    RUN_SERIAL TRUE
    LABELS "gui-interactive;psd-gui")

add_executable(QiewerPsdBackendBoundaryTests tests/backend_boundary_selftest.cpp ../../src/diagnostics.cpp)
target_link_libraries(QiewerPsdBackendBoundaryTests PRIVATE QiewerPsdQuickEdit)
target_compile_features(QiewerPsdBackendBoundaryTests PRIVATE cxx_std_20)
target_compile_definitions(QiewerPsdBackendBoundaryTests PRIVATE NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerPsdBackendBoundaryTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPsdBackendBoundaryTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus /UNDEBUG)
endif()
add_test(NAME QiewerPsdBackendBoundaryTests COMMAND QiewerPsdBackendBoundaryTests)
