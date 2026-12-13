cmake_minimum_required(VERSION 3.20)
project(Qiewer LANGUAGES C CXX)

option(BUILD_TESTING "Build Qiewer tests" ON)
option(QIEWER_ENABLE_TEST_HOOKS "Enable controlled test entry points and fault injection (never ship)" OFF)
if(QIEWER_ENABLE_TEST_HOOKS)
    add_compile_definitions(QIEWER_ENABLE_TEST_HOOKS=1)
endif()
enable_testing()

set(QIEWER_VERSION "4.5.201")

# The C++ provider header is the version authority for all shipping consumers.
set(_provider_version_header "${CMAKE_CURRENT_SOURCE_DIR}/src/thumbnail_provider_versions.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_provider_version_header}")
file(READ "${_provider_version_header}" _provider_versions)
string(REGEX MATCH [=[kRasterProvider\[\] = L"([0-9.]+)"]=] _raster_match "${_provider_versions}")
set(QIEWER_RASTER_PROVIDER_VERSION "${CMAKE_MATCH_1}")
string(REGEX MATCH [=[kShellProvider\[\] = L"([0-9]+)"]=] _shell_match "${_provider_versions}")
set(QIEWER_SHELL_PROVIDER_VERSION "${CMAKE_MATCH_1}")
if(NOT QIEWER_RASTER_PROVIDER_VERSION OR NOT QIEWER_SHELL_PROVIDER_VERSION)
    message(FATAL_ERROR "Invalid thumbnail provider version authority")
endif()

# Normal configure/build is intentionally offline. The clean build + installer
# action may bootstrap missing pinned dependencies before deleting its build tree.
option(FASTICC_FETCH_LIBJPEG_TURBO "Deprecated: use tools/bootstrap_deps.ps1" OFF)
option(QIEWER_FETCH_TINYEXR "Deprecated: use tools/bootstrap_deps.ps1" OFF)
option(QIEWER_FETCH_LIBRAW "Deprecated: use tools/bootstrap_deps.ps1" OFF)
if(FASTICC_FETCH_LIBJPEG_TURBO OR QIEWER_FETCH_TINYEXR OR QIEWER_FETCH_LIBRAW)
    message(WARNING
        "Qiewer dependency fetch options are deprecated and ignored. "
        "Use tools/bootstrap_deps.ps1 for explicit recovery.")
    set(FASTICC_FETCH_LIBJPEG_TURBO OFF CACHE BOOL "Deprecated" FORCE)
    set(QIEWER_FETCH_TINYEXR OFF CACHE BOOL "Deprecated" FORCE)
    set(QIEWER_FETCH_LIBRAW OFF CACHE BOOL "Deprecated" FORCE)
endif()
option(QIEWER_THUMBNAIL_ASAN "Enable MSVC AddressSanitizer for the thumbnail DLL and isolated probe" OFF)
option(QIEWER_THUMBNAIL_DEBUG_HEAP "Use the shared MSVC debug CRT for thumbnail heap validation" OFF)

set(QIEWER_TINYEXR_VERSION "1.0.13")
set(QIEWER_TINYEXR_DEPS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/_deps/tinyexr-v${QIEWER_TINYEXR_VERSION}")
set(QIEWER_TINYEXR_ROOT "${QIEWER_TINYEXR_DEPS_ROOT}/tinyexr-${QIEWER_TINYEXR_VERSION}")
if(WIN32 AND (NOT EXISTS "${QIEWER_TINYEXR_ROOT}/tinyexr.h" OR
              NOT EXISTS "${QIEWER_TINYEXR_ROOT}/deps/miniz/miniz.c" OR
              NOT EXISTS "${QIEWER_TINYEXR_ROOT}/deps/miniz/miniz.h"))
    message(FATAL_ERROR
        "Qiewer: incomplete TinyEXR dependency. Run powershell -NoProfile "
        "-ExecutionPolicy Bypass -File tools/bootstrap_deps.ps1")
endif()

set(QIEWER_LIBRAW_VERSION "0.22.2")
set(QIEWER_LIBRAW_DEPS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/_deps/libraw-${QIEWER_LIBRAW_VERSION}-win64")
set(QIEWER_LIBRAW_DLL "")

if(WIN32)
    file(GLOB_RECURSE QIEWER_LIBRAW_HEADER_CANDIDATES
        "${QIEWER_LIBRAW_DEPS_ROOT}/*/libraw/libraw.h")
    if(QIEWER_LIBRAW_HEADER_CANDIDATES)
        list(GET QIEWER_LIBRAW_HEADER_CANDIDATES 0 QIEWER_LIBRAW_HEADER)
        get_filename_component(QIEWER_LIBRAW_INCLUDE_DIR "${QIEWER_LIBRAW_HEADER}" DIRECTORY)
        get_filename_component(QIEWER_LIBRAW_INCLUDE_DIR "${QIEWER_LIBRAW_INCLUDE_DIR}" DIRECTORY)
    else()
        message(FATAL_ERROR
            "Qiewer: LibRaw headers are missing. Run powershell -NoProfile "
            "-ExecutionPolicy Bypass -File tools/bootstrap_deps.ps1")
    endif()

    file(GLOB_RECURSE QIEWER_LIBRAW_DLL_CANDIDATES
        "${QIEWER_LIBRAW_DEPS_ROOT}/*libraw.dll")
    if(QIEWER_LIBRAW_DLL_CANDIDATES)
        list(GET QIEWER_LIBRAW_DLL_CANDIDATES 0 QIEWER_LIBRAW_DLL)
        message(STATUS "Qiewer: bundled LibRaw runtime: ${QIEWER_LIBRAW_DLL}")
    else()
        message(FATAL_ERROR
            "Qiewer: LibRaw runtime is missing. Run powershell -NoProfile "
            "-ExecutionPolicy Bypass -File tools/bootstrap_deps.ps1")
    endif()

    set(QIEWER_ZSTD_RUNTIME "${CMAKE_CURRENT_SOURCE_DIR}/_deps/zstd-1.5.7-win64/libzstd.dll")

    # Qiewer Auto Optimize / image acceleration uses the pinned official OpenCV 4.13.0 Windows package.
    # Normal configure remains offline: tools/bootstrap_deps.ps1 is the only dependency recovery path.
    set(QIEWER_OPENCV_VERSION "4.13.0")
    set(QIEWER_OPENCV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/_deps/opencv-${QIEWER_OPENCV_VERSION}/opencv")
    set(QIEWER_OPENCV_CONFIG_DIR "${QIEWER_OPENCV_ROOT}/build/x64/vc16/lib")
    set(QIEWER_OPENCV_RUNTIME "${QIEWER_OPENCV_ROOT}/build/x64/vc16/bin/opencv_world4130.dll")
    set(QIEWER_OPENCV_CASCADE_DIR "${QIEWER_OPENCV_ROOT}/sources/data/haarcascades")
    if(NOT EXISTS "${QIEWER_OPENCV_ROOT}/build/include/opencv2/core.hpp" OR
       NOT EXISTS "${QIEWER_OPENCV_CONFIG_DIR}/OpenCVConfig.cmake" OR
       NOT EXISTS "${QIEWER_OPENCV_RUNTIME}" OR
       NOT EXISTS "${QIEWER_OPENCV_CASCADE_DIR}/haarcascade_frontalface_alt2.xml" OR
       NOT EXISTS "${QIEWER_OPENCV_CASCADE_DIR}/haarcascade_eye.xml")
        message(FATAL_ERROR
            "Qiewer: OpenCV 4.13.0 dependency is missing/incomplete. Run powershell -NoProfile "
            "-ExecutionPolicy Bypass -File tools/bootstrap_deps.ps1")
    endif()
    find_package(OpenCV 4.13 REQUIRED COMPONENTS core imgproc imgcodecs photo objdetect
        PATHS "${QIEWER_OPENCV_CONFIG_DIR}" NO_DEFAULT_PATH)
    set(QIEWER_OPENCV_ENABLED ON)
endif()

if(NOT WIN32)
    # Portable source/tests can still configure without the Windows dependency bundle.
    find_package(OpenCV 4.13 QUIET COMPONENTS core imgproc imgcodecs photo objdetect)
    if(OpenCV_FOUND)
        set(QIEWER_OPENCV_ENABLED ON)
    else()
        set(QIEWER_OPENCV_ENABLED OFF)
    endif()
endif()

if(QIEWER_OPENCV_ENABLED)
    set(QIEWER_AUTO_OPTIMIZE_SOURCE src/auto_optimize.cpp src/auto_optimize_restore_adapter.cpp)
    if(WIN32)
        set(QIEWER_RESTORE_ENGINE_SOURCE
            src/restore_engine.cpp
            src/ipc/restore_worker_client_win.cpp)
    else()
        set(QIEWER_RESTORE_ENGINE_SOURCE src/restore_engine.cpp)
    endif()
else()
    set(QIEWER_AUTO_OPTIMIZE_SOURCE src/auto_optimize.cpp)
    set(QIEWER_RESTORE_ENGINE_SOURCE)
endif()

set(FASTICC_JPEG_TARGET "")
set(FASTICC_JPEG_VERSION "libjpeg-turbo-3.2.0")
set(FASTICC_BUNDLED_DEPS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/_deps")
set(FASTICC_BUNDLED_JPEG_ROOT "${FASTICC_BUNDLED_DEPS_ROOT}/libjpeg-turbo-install")
set(FASTICC_BUNDLED_JPEG_INCLUDE "${FASTICC_BUNDLED_JPEG_ROOT}/include")
set(FASTICC_BUNDLED_JPEG_LIBRARY "${FASTICC_BUNDLED_JPEG_ROOT}/lib/jpeg-static.lib")
set(FASTICC_BUNDLED_NASM "${FASTICC_BUNDLED_DEPS_ROOT}/nasm/src/fasticc_nasm_external/nasm.exe")

if(WIN32 AND EXISTS "${FASTICC_BUNDLED_JPEG_INCLUDE}/jpeglib.h" AND EXISTS "${FASTICC_BUNDLED_JPEG_LIBRARY}")
    add_library(fasticc_jpeg_bundled INTERFACE)
    target_include_directories(fasticc_jpeg_bundled INTERFACE "${FASTICC_BUNDLED_JPEG_INCLUDE}")
    target_link_libraries(fasticc_jpeg_bundled INTERFACE "${FASTICC_BUNDLED_JPEG_LIBRARY}")
    set(FASTICC_JPEG_TARGET fasticc_jpeg_bundled)
    message(STATUS "Qiewer: using extracted project/_deps libjpeg-turbo (offline, prebuilt SIMD)")
    if(EXISTS "${FASTICC_BUNDLED_NASM}")
        message(STATUS "Qiewer: bundled NASM available at project/_deps (no download required)")
    endif()
else()
    message(FATAL_ERROR
        "Qiewer: bundled libjpeg-turbo is missing. Run powershell -NoProfile "
        "-ExecutionPolicy Bypass -File tools/bootstrap_deps.ps1")
endif()

# Deterministic source fingerprint for crash logs. This distinguishes two local
# builds that share the same product version without relying on Git metadata.
file(GLOB_RECURSE QIEWER_FINGERPRINT_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.inc"
    "${CMAKE_CURRENT_SOURCE_DIR}/thumbnail/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/thumbnail/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/thumbnail/*.def"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/*.rc"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/*.manifest")
list(APPEND QIEWER_FINGERPRINT_FILES "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt")
list(SORT QIEWER_FINGERPRINT_FILES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${QIEWER_FINGERPRINT_FILES})
set(QIEWER_FINGERPRINT_INPUT "")
foreach(QIEWER_FINGERPRINT_FILE IN LISTS QIEWER_FINGERPRINT_FILES)
    file(SHA256 "${QIEWER_FINGERPRINT_FILE}" QIEWER_FILE_HASH)
    file(RELATIVE_PATH QIEWER_RELATIVE_FILE "${CMAKE_CURRENT_SOURCE_DIR}" "${QIEWER_FINGERPRINT_FILE}")
    string(APPEND QIEWER_FINGERPRINT_INPUT "${QIEWER_RELATIVE_FILE}:${QIEWER_FILE_HASH};")
endforeach()
string(SHA256 QIEWER_SOURCE_FINGERPRINT "${QIEWER_FINGERPRINT_INPUT}")

if(WIN32)
    enable_language(RC)

    add_library(QiewerThumbnail SHARED
        thumbnail/QiewerThumbnail.cpp
        thumbnail/QiewerThumbnail.def
        src/shell_integration/qiewer_shell_selection.cpp
    )
    target_compile_features(QiewerThumbnail PRIVATE cxx_std_17)
    target_compile_definitions(QiewerThumbnail PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
    )
    target_link_libraries(QiewerThumbnail PRIVATE
        advapi32
        gdi32
        ole32
        shell32
        shcore
        shlwapi
        user32
        windowscodecs
        windowsapp
        runtimeobject
    )
    set_target_properties(QiewerThumbnail PROPERTIES
        OUTPUT_NAME "QiewerThumbnail"
        VERSION "${QIEWER_SHELL_PROVIDER_VERSION}.0.0")
    if(MSVC)
        set_property(TARGET QiewerThumbnail PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerThumbnail PRIVATE
            /W4 /WX /permissive- /utf-8
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/GL>)
        target_link_options(QiewerThumbnail PRIVATE
            $<$<CONFIG:Release>:/LTCG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>)
    endif()

    add_executable(QiewerShellDropHost WIN32
        src/shell_integration/qiewer_shell_drop_host.cpp
        src/shell_integration/qiewer_shell_selection.cpp)
    target_compile_features(QiewerShellDropHost PRIVATE cxx_std_17)
    target_compile_definitions(QiewerShellDropHost PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerShellDropHost PRIVATE ole32 shell32 user32 uuid
        d2d1 dwrite windowscodecs gdi32)
    # The installed DropTarget reports failures through this sibling process.
    add_dependencies(QiewerThumbnail QiewerShellDropHost)
    if(MSVC)
        set_property(TARGET QiewerShellDropHost PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerShellDropHost PRIVATE /W4 /WX /permissive- /utf-8)
    endif()

    if(FASTICC_JPEG_TARGET)
        add_library(qiewer_tinyexr_miniz STATIC
            "${QIEWER_TINYEXR_ROOT}/deps/miniz/miniz.c"
        )
        target_include_directories(qiewer_tinyexr_miniz PRIVATE
            "${QIEWER_TINYEXR_ROOT}/deps/miniz"
        )
        if(MSVC)
            set_property(TARGET qiewer_tinyexr_miniz PROPERTY
                MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
            target_compile_options(qiewer_tinyexr_miniz PRIVATE /W0 /WX-)
        endif()

        add_library(QiewerCmykThumbnail SHARED
            tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp
            tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.def
            src/jpeg_fast_decoder.cpp
            src/file_identity.cpp
            src/path_utils.cpp
            src/performance_metrics.cpp
        )
        target_compile_features(QiewerCmykThumbnail PRIVATE cxx_std_17)
        target_include_directories(QiewerCmykThumbnail PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${QIEWER_TINYEXR_ROOT}"
            "${QIEWER_TINYEXR_ROOT}/deps/miniz"
        )
        target_compile_definitions(QiewerCmykThumbnail PRIVATE
            WIN32_LEAN_AND_MEAN
            NOMINMAX
            _WIN32_WINNT=0x0A00
            FASTICC_HAVE_LIBJPEG=1
        )
        target_link_libraries(QiewerCmykThumbnail PRIVATE
            ${FASTICC_JPEG_TARGET}
            qiewer_tinyexr_miniz
            gdi32
            ole32
            shell32
            shlwapi
            windowscodecs
            d2d1
            d3d11
            dxgi
        )
        set_target_properties(QiewerCmykThumbnail PROPERTIES
            OUTPUT_NAME "QiewerCmykThumbnail"
            VERSION "${QIEWER_RASTER_PROVIDER_VERSION}"
        )
        if(MSVC)
            # TinyEXR 1.0.13 contains one intentional/unavoidable unreachable-code
            # diagnostic under MSVC 19.44. With /GL that C4702 is reported during
            # LTCG link and /WX turns the third-party warning into LNK1257. Keep
            # Qiewer's /W4 /WX policy intact and suppress only C4702 for the one
            # translation unit that embeds the TinyEXR implementation.
            set_source_files_properties(
                tools/cmyk_thumbnail_fix/QiewerCmykThumbnail.cpp
                PROPERTIES COMPILE_OPTIONS "/wd4702")
            set_property(TARGET QiewerCmykThumbnail PROPERTY
                MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
            target_compile_options(QiewerCmykThumbnail PRIVATE
                /W4 /WX /permissive- /utf-8
                $<$<CONFIG:Release>:/O2>
                $<$<CONFIG:Release>:/GL>)
            target_link_options(QiewerCmykThumbnail PRIVATE
                $<$<CONFIG:Release>:/LTCG>
                $<$<CONFIG:Release>:/OPT:REF>
                $<$<CONFIG:Release>:/OPT:ICF>)
        endif()
    endif()

    set(QIEWER_PREVIEW_BUILD_HARNESS OFF CACHE BOOL "" FORCE)
    add_subdirectory(external/QiewerAdvancedPreview)
    add_subdirectory(external/PsdQuickEdit)
    add_subdirectory(external/AiElementEdit)

    # Explorer/Qiewer model thumbnails are actual model renders, but the heavy
    # parser must never execute inside explorer.exe. This helper is short-lived,
    # bounded by the thumbnail provider job object and writes only a small BMP.
    add_executable(QiewerModelPreviewHost
        tools/model_preview_host.cpp
    )
    target_compile_features(QiewerModelPreviewHost PRIVATE cxx_std_17)
    target_compile_definitions(QiewerModelPreviewHost PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerModelPreviewHost PRIVATE Qiewer::PreviewCore)
    set_target_properties(QiewerModelPreviewHost PROPERTIES
        OUTPUT_NAME "QiewerModelPreviewHost"
        VERSION "${QIEWER_VERSION}")
    if(MSVC)
        set_property(TARGET QiewerModelPreviewHost PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerModelPreviewHost PRIVATE
            /W4 /WX /permissive- /utf-8
            $<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/GL>)
        target_link_options(QiewerModelPreviewHost PRIVATE
            $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
    endif()

    # PR01: ViewerApp remains one composition-root class. These files are private
    # implementation fragments included inside the class, not independent owners/TUs.
    set_source_files_properties(
        src/viewer_app_chrome.inc
        src/viewer_app_clipboard.inc
        src/viewer_app_edit.inc
        src/viewer_app_pdf.inc
        src/viewer_app_sequence.inc
        src/viewer_app_batch_conversion.inc
        src/split_ui.inc
        src/collage_ui.inc
        PROPERTIES HEADER_FILE_ONLY TRUE)

    set(QIEWER_GUI_SOURCE src/main.cpp)
    if(NOT QIEWER_ENABLE_TEST_HOOKS)
        set(INPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")
        set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/main.production.cpp")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${INPUT}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_production_main.cmake")
        include("${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_production_main.cmake")
        set(QIEWER_GUI_SOURCE "${OUTPUT}")
        unset(INPUT)
        unset(OUTPUT)
    endif()
    add_executable(Qiewer WIN32
        ${QIEWER_GUI_SOURCE}
        src/viewer_app_chrome.inc
        src/viewer_app_clipboard.inc
        src/viewer_app_edit.inc
        src/viewer_app_pdf.inc
        src/viewer_app_sequence.inc
        src/viewer_app_batch_conversion.inc
        src/path_utils.cpp
        src/image_format_policy.cpp
        src/win32_dialogs.cpp
        src/settings_persistence.cpp
        src/file_associations.cpp
        src/image_decode.cpp
        src/wic_image_decode.cpp
        src/raster_decode/webp_scaled_decode.cpp
        src/raster_decode/tiff_sampled_decode.cpp
        src/icc_color.cpp
        src/animated_image_decode.cpp
        src/embedded_preview_decode.cpp
        src/ui_async_gate.cpp
        src/viewer_pipeline_runtime.cpp
        src/ui_motion_runtime.cpp
        src/file_identity.cpp
        src/file_commit_transaction.cpp
        src/operation_gate.cpp
        src/atomic_file_writer.cpp
        src/context_popup_layout.cpp
        src/toolbar_layout.cpp
        src/ui/editor_inspector_paint.cpp
        src/ui/hsl_color_picker_popup.cpp
        src/ui/model_optimize_panel.cpp
        src/ui/save_copy_dialog.cpp
        src/viewport_geometry.cpp
        src/viewport_interaction_route.cpp
        src/input_route_policy.cpp
        src/split_geometry.cpp
        src/advanced_preview_host.cpp
        src/settings.cpp
        src/file_scan.cpp
        src/raw_worker.cpp
        src/ipc/media_worker_client_win.cpp
        src/raw_core/raw_core.cpp
        src/raw_core/raw_core_libraw_adapter.cpp
        src/jpeg_transform.cpp
        src/jpeg_fast_decoder.cpp
        src/sequence_runtime.cpp
        src/animation_runtime.cpp
        src/apng_runtime.cpp
        src/playback_ticker.cpp
        src/save_policy.cpp
        ${QIEWER_AUTO_OPTIMIZE_SOURCE}
        ${QIEWER_RESTORE_ENGINE_SOURCE}
        src/editor_integration.cpp
        src/edit_workspace_runtime.cpp
        src/edit_commit_coordinator.cpp
        src/qiewer_document.h
        src/qiewer_layer.h
        src/qiewer_layer_tree.h
        src/pdf_document.cpp
        src/pdf_text_search.cpp
        src/pdf_async_runtime.cpp
        src/image_scale.cpp
        src/image_scale_avx2.cpp
        src/chroma_key.cpp
        src/thread_pool.cpp
        src/preview_proxy.cpp
        src/edit_recipe.cpp
        src/edit_session.cpp
        src/restore_artifact_cache.cpp
        src/diagnostics.cpp
        src/thumbnail_registration.cpp
        src/thumbnail_handler_state.cpp
        src/browse_runtime.cpp
        src/compare_family.cpp
        src/compare_async_runtime.cpp
        src/split_detector.cpp
        src/split_session.cpp
        src/collage_layout.cpp
        src/collage_session.cpp
        src/oklch_preview.cpp
        src/split_ui.inc
        src/collage_ui.inc
        src/compression_runtime.cpp
        src/batch_conversion_ui.cpp
        src/tooltip_catalog.cpp
        src/png_structure.cpp
        src/png_lossless_reencode.cpp
        src/png_quantizer.cpp
        src/png_perceptual.cpp
        src/performance_metrics.cpp
        src/temporary_group.cpp
        src/ocr/tencent_ocr_auth.cpp
        src/ocr/tencent_ocr_client.cpp
        src/ocr/ocr_controller.cpp
        src/ocr/ocr_overlay.cpp
        resources/app.rc
    )

    target_compile_features(Qiewer PRIVATE cxx_std_17)
    # Keep source provenance in diagnostics without changing the compiler flags
    # of every Viewer translation unit when a single source file changes.
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/qiewer_source_fingerprint.h"
        CONTENT "#pragma once\n#define QIEWER_SOURCE_FINGERPRINT \"${QIEWER_SOURCE_FINGERPRINT}\"\n")
    target_include_directories(Qiewer PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/resources"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
        "${QIEWER_LIBRAW_INCLUDE_DIR}")
    target_compile_definitions(Qiewer PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
        FASTICC_ENABLE_JPEG_TRACE=1
        QIEWER_HAS_GENERATED_SOURCE_FINGERPRINT=1
        QIEWER_VERSION_DEFINE="${QIEWER_VERSION}"
        QIEWER_VERSION_WIDE=L\"${QIEWER_VERSION}\"
    )

    if(FASTICC_JPEG_TARGET)
        target_compile_definitions(Qiewer PRIVATE FASTICC_HAVE_LIBJPEG=1)
        target_link_libraries(Qiewer PRIVATE ${FASTICC_JPEG_TARGET})
    endif()

    if(QIEWER_OPENCV_ENABLED)
        include(cmake/raster_codecs.cmake)
        target_link_libraries(Qiewer PRIVATE QiewerRasterWebp QiewerRasterTiff)
        target_compile_definitions(Qiewer PRIVATE FASTICC_HAVE_OPENCV=1)
        target_include_directories(Qiewer PRIVATE ${OpenCV_INCLUDE_DIRS})
        target_link_libraries(Qiewer PRIVATE ${OpenCV_LIBS})
    endif()

    target_link_libraries(Qiewer PRIVATE
        Qiewer::PreviewBridge
        QiewerPsdQuickEdit
        QiewerAiElementEdit
        d2d1
        d3d11
        dxgi
        dxguid
        dwrite
        windowscodecs
        gdiplus
        shlwapi
        comdlg32
        ole32
        oleaut32
        advapi32
        shell32
        psapi
        gdi32
        user32
        winmm
        comctl32
        dbghelp
        winhttp
        bcrypt
        crypt32
        shcore
        windowsapp
        runtimeobject
    )

    if(MSVC)
        target_link_libraries(Qiewer PRIVATE delayimp)
        set_property(TARGET Qiewer PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(Qiewer PRIVATE
            /W4 /WX /permissive- /utf-8
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/GL>
        )
        target_link_options(Qiewer PRIVATE
            /MANIFEST:EMBED
            "/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/resources/app.manifest"
            /DELAYLOAD:winhttp.dll
            /DELAYLOAD:bcrypt.dll
            /DELAYLOAD:crypt32.dll
            /DELAYLOAD:D3DCOMPILER_47.dll
            $<$<BOOL:${QIEWER_OPENCV_ENABLED}>:/DELAYLOAD:opencv_world4130.dll>
            $<$<CONFIG:Release>:/LTCG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>
        )
    endif()

    set_target_properties(Qiewer PROPERTIES
        OUTPUT_NAME "Qiewer"
        VERSION "${QIEWER_VERSION}")

    # AI element editing loads PDFium dynamically. Normal Qiewer/PDF/PSD paths
    # do not link it and remain functional when the runtime is absent.
    set(QIEWER_PDFIUM_RUNTIME "${CMAKE_CURRENT_SOURCE_DIR}/_deps/pdfium/bin/pdfium.dll" CACHE FILEPATH
        "Optional PDFium runtime used only by AI element editing")
    if(EXISTS "${QIEWER_PDFIUM_RUNTIME}")
        add_custom_command(TARGET Qiewer POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_PDFIUM_RUNTIME}" "$<TARGET_FILE_DIR:Qiewer>/pdfium.dll"
            COMMENT "Qiewer: staging PDFium runtime for AI element editing")
        add_custom_target(QiewerStagePdfium
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_PDFIUM_RUNTIME}" "$<TARGET_FILE_DIR:Qiewer>/pdfium.dll"
            DEPENDS "${QIEWER_PDFIUM_RUNTIME}"
            COMMENT "Qiewer: ensuring PDFium runtime is staged")
    else()
        message(STATUS "PDFium runtime not found; AI preview works, AI element editing is disabled until tools/setup_pdfium_runtime.ps1 is run")
        add_custom_target(QiewerStagePdfium
            COMMAND "${CMAKE_COMMAND}" -E echo
                "PDFium runtime not installed; run tools/setup_pdfium_runtime.ps1 to enable AI element editing")
    endif()

    if(EXISTS "${QIEWER_ZSTD_RUNTIME}")
        add_custom_command(TARGET Qiewer POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_ZSTD_RUNTIME}" "$<TARGET_FILE_DIR:Qiewer>/libzstd.dll"
            COMMENT "Qiewer: staging Zstandard runtime for Illustrator native vectors")
        add_custom_target(QiewerStageZstd
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_ZSTD_RUNTIME}" "$<TARGET_FILE_DIR:Qiewer>/libzstd.dll"
            DEPENDS Qiewer "${QIEWER_ZSTD_RUNTIME}"
            COMMENT "Qiewer: ensuring Zstandard runtime is staged")
    else()
        add_custom_target(QiewerStageZstd
            COMMAND "${CMAKE_COMMAND}" -E echo
                "Zstandard runtime not installed; run tools/bootstrap_deps.ps1 to enable Illustrator private-vector recovery")
    endif()


    if(QIEWER_OPENCV_ENABLED AND WIN32)
        add_custom_command(TARGET Qiewer POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_OPENCV_RUNTIME}" "$<TARGET_FILE_DIR:Qiewer>/opencv_world4130.dll"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_OPENCV_CASCADE_DIR}/haarcascade_frontalface_alt2.xml"
                "$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades/haarcascade_frontalface_alt2.xml"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_OPENCV_CASCADE_DIR}/haarcascade_eye.xml"
                "$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades/haarcascade_eye.xml"
            COMMENT "Qiewer: staging OpenCV runtime and skin-owner cascades")
        add_custom_target(QiewerStageOpenCV
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_OPENCV_RUNTIME}" "$<TARGET_FILE_DIR:Qiewer>/opencv_world4130.dll"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_OPENCV_CASCADE_DIR}/haarcascade_frontalface_alt2.xml"
                "$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades/haarcascade_frontalface_alt2.xml"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_OPENCV_CASCADE_DIR}/haarcascade_eye.xml"
                "$<TARGET_FILE_DIR:Qiewer>/opencv_haarcascades/haarcascade_eye.xml"
            DEPENDS Qiewer "${QIEWER_OPENCV_RUNTIME}"
            COMMENT "Qiewer: ensuring OpenCV runtime is staged")
    endif()

    # QiewerCoreTests loads the same Restore SDK ABI as the product. Keep the
    # runtime staging authority in the existing clean, offline helper and make
    # the test build establish that runtime before its executable is built.
    set(QIEWER_RESTORE_RUNTIME_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/_deps/restore-sdk-runtime")
    find_program(QIEWER_POWERSHELL_EXECUTABLE NAMES powershell.exe pwsh.exe)
    if(NOT QIEWER_POWERSHELL_EXECUTABLE)
        message(FATAL_ERROR "Qiewer: PowerShell is required to stage the Restore SDK runtime")
    endif()
    add_custom_target(QiewerStageRestoreSdkRuntime
        COMMAND "${QIEWER_POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/stage_restore_sdk_runtime.ps1"
            -OutputDir "${QIEWER_RESTORE_RUNTIME_DIR}"
        BYPRODUCTS
            "${QIEWER_RESTORE_RUNTIME_DIR}/restore_sdk.dll"
            "${QIEWER_RESTORE_RUNTIME_DIR}/restore_runtime_manifest.txt"
            "${QIEWER_RESTORE_RUNTIME_DIR}/haarcascades/haarcascade_frontalface_alt2.xml"
            "${QIEWER_RESTORE_RUNTIME_DIR}/haarcascades/haarcascade_eye.xml"
        COMMENT "Qiewer: staging the authority-owned Restore SDK runtime"
        VERBATIM)
    add_custom_target(QiewerStageRestoreForViewer
        COMMAND "${QIEWER_POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/copy_restore_runtime.ps1"
            -SourceDir "${QIEWER_RESTORE_RUNTIME_DIR}"
            -DestinationDir "$<TARGET_FILE_DIR:Qiewer>"
        DEPENDS QiewerStageRestoreSdkRuntime
        COMMENT "Qiewer: copy verified Restore runtime for viewer"
        VERBATIM)


    if(QIEWER_LIBRAW_DLL)
        add_custom_command(TARGET Qiewer POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_LIBRAW_DLL}" "$<TARGET_FILE_DIR:Qiewer>/libraw.dll"
            COMMENT "Qiewer: staging bundled LibRaw runtime")
        # Packaging may run when Qiewer.exe itself is already up to date. This
        # explicit target always re-checks/stages the runtime so a deleted/stale
        # build\libraw.dll cannot make an otherwise valid package silently omit RAW.
        add_custom_target(QiewerStageLibRaw
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_LIBRAW_DLL}" "$<TARGET_FILE_DIR:Qiewer>/libraw.dll"
            DEPENDS Qiewer
            COMMENT "Qiewer: ensuring bundled LibRaw runtime is staged")
    endif()


    # Isolated helper used by the thumbnail DLL to render native .ai preview handlers
    # outside Explorer. Keep this target available because both packaging scripts and
    # QiewerThumbnail.dll expect QiewerAiPreviewHost.exe next to the installed binaries.
    add_executable(QiewerAiPreviewHost
        tools/ai_preview_host.cpp
    )
    target_compile_features(QiewerAiPreviewHost PRIVATE cxx_std_17)
    target_compile_definitions(QiewerAiPreviewHost PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
    )
    target_link_libraries(QiewerAiPreviewHost PRIVATE
        advapi32
        gdi32
        ole32
        shell32
        shlwapi
        user32
    )
    set_target_properties(QiewerAiPreviewHost PROPERTIES
        OUTPUT_NAME "QiewerAiPreviewHost"
        VERSION "${QIEWER_VERSION}")
    if(MSVC)
        set_property(TARGET QiewerAiPreviewHost PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerAiPreviewHost PRIVATE
            /W4 /WX /permissive- /utf-8
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/GL>)
        target_link_options(QiewerAiPreviewHost PRIVATE
            $<$<CONFIG:Release>:/LTCG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>)
    endif()

    # Persistent background/foreground worker for PNG lossless re-encode and
    # RAW/shooting-metadata decode. Keeps LibRaw/WIC isolation out of Qiewer.exe.
    add_executable(QiewerMediaWorker
        tools/media_worker.cpp
        src/png_lossless_reencode.cpp
        src/png_structure.cpp
        src/raw_worker.cpp
        src/raw_core/raw_core.cpp
        src/raw_core/raw_core_libraw_adapter.cpp
        src/atomic_file_writer.cpp
        src/diagnostics.cpp
        src/file_identity.cpp
        src/path_utils.cpp
        src/performance_metrics.cpp
        src/thread_pool.cpp
    )
    target_compile_features(QiewerMediaWorker PRIVATE cxx_std_17)
    target_include_directories(QiewerMediaWorker PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_BINARY_DIR}/generated"
        "${QIEWER_LIBRAW_INCLUDE_DIR}")
    target_compile_definitions(QiewerMediaWorker PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
        QIEWER_MEDIA_WORKER_SERVER=1
        QIEWER_HAS_GENERATED_SOURCE_FINGERPRINT=1
        QIEWER_VERSION_DEFINE="${QIEWER_VERSION}"
        QIEWER_VERSION_WIDE=L\"${QIEWER_VERSION}\")
    target_link_libraries(QiewerMediaWorker PRIVATE
        advapi32
        dbghelp
        gdi32
        ole32
        propsys
        shell32
        shlwapi
        user32
        windowscodecs)
    set_target_properties(QiewerMediaWorker PROPERTIES
        OUTPUT_NAME "QiewerMediaWorker"
        VERSION "${QIEWER_VERSION}")
    if(MSVC)
        set_property(TARGET QiewerMediaWorker PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerMediaWorker PRIVATE
            /W4 /WX /permissive- /utf-8
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/GL>)
        target_link_options(QiewerMediaWorker PRIVATE
            $<$<CONFIG:Release>:/LTCG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>)
    endif()
    if(QIEWER_LIBRAW_DLL)
        add_custom_command(TARGET QiewerMediaWorker POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${QIEWER_LIBRAW_DLL}" "$<TARGET_FILE_DIR:QiewerMediaWorker>/libraw.dll"
            COMMENT "QiewerMediaWorker: staging bundled LibRaw runtime")
    endif()

    # Persistent isolated worker for restore_sdk.dll (zero OpenCV dependency).
    add_executable(QiewerRestoreWorker
        tools/restore_worker.cpp
    )
    target_compile_features(QiewerRestoreWorker PRIVATE cxx_std_17)
    target_include_directories(QiewerRestoreWorker PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerRestoreWorker PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerRestoreWorker PRIVATE
        advapi32
        ole32
        shell32
        shlwapi
        user32)
    set_target_properties(QiewerRestoreWorker PROPERTIES
        OUTPUT_NAME "QiewerRestoreWorker"
        VERSION "${QIEWER_VERSION}")
    if(MSVC)
        set_property(TARGET QiewerRestoreWorker PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerRestoreWorker PRIVATE
            /W4 /WX /permissive- /utf-8
            $<$<CONFIG:Release>:/O2>
            $<$<CONFIG:Release>:/GL>)
        target_link_options(QiewerRestoreWorker PRIVATE
            $<$<CONFIG:Release>:/LTCG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>)
    endif()

    add_dependencies(Qiewer QiewerMediaWorker QiewerRestoreWorker)

    add_executable(QiewerThumbnailRegistrationProbe
        tools/thumbnail_registration_probe.cpp
        src/thumbnail_registration.cpp
        src/thumbnail_handler_state.cpp
    )
    target_compile_features(QiewerThumbnailRegistrationProbe PRIVATE cxx_std_17)
    target_include_directories(QiewerThumbnailRegistrationProbe PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerThumbnailRegistrationProbe PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerThumbnailRegistrationProbe PRIVATE
        advapi32 ole32 shell32 shlwapi windowscodecs)
    if(MSVC)
        set_property(TARGET QiewerThumbnailRegistrationProbe PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerThumbnailRegistrationProbe PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    # This executable exercises real Windows registration and shell refresh paths.
    # Keep it buildable for an explicitly approved system-integration pass, but
    # never expose it through CTest: automated tests must not touch the real
    # registry or notify Explorer.

    add_executable(QiewerFormatConversionShellHostTests tools/tests/test_format_conversion_shell_host.cpp)
    target_compile_features(QiewerFormatConversionShellHostTests PRIVATE cxx_std_17)
    target_compile_definitions(QiewerFormatConversionShellHostTests PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerFormatConversionShellHostTests PRIVATE ole32 shell32 uuid)
    add_dependencies(QiewerFormatConversionShellHostTests Qiewer QiewerThumbnail QiewerShellDropHost)
    if(MSVC)
        target_compile_options(QiewerFormatConversionShellHostTests PRIVATE /utf-8)
    endif()
    # Both transport probes open the visible batch-conversion dialog. Keep the
    # independent host buildable for explicit manual validation, outside CTest.
    # These two modes exercise transport errors/quoting without any GUI or
    # registration and are safe in the ordinary automated validation entry.
    add_test(NAME QiewerShellSelectionErrorTests
        COMMAND QiewerFormatConversionShellHostTests --selection-errors)
    add_test(NAME QiewerShellArgumentQuotingTests
        COMMAND QiewerFormatConversionShellHostTests --quote-only)
    set_tests_properties(QiewerShellSelectionErrorTests QiewerShellArgumentQuotingTests
        PROPERTIES TIMEOUT 10)

    add_executable(QiewerThumbnailProviderProbe
        tools/thumbnail_provider_probe.cpp
        src/thumbnail_registration.cpp
        src/thumbnail_handler_state.cpp
    )
    target_compile_features(QiewerThumbnailProviderProbe PRIVATE cxx_std_17)
    target_include_directories(QiewerThumbnailProviderProbe PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerThumbnailProviderProbe PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerThumbnailProviderProbe PRIVATE
        advapi32 gdi32 ole32 psapi shell32 shlwapi windowscodecs)
    if(MSVC)
        set_property(TARGET QiewerThumbnailProviderProbe PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerThumbnailProviderProbe PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    if(MSVC AND QIEWER_THUMBNAIL_ASAN)
        foreach(QIEWER_ASAN_TARGET QiewerThumbnail QiewerThumbnailProviderProbe)
            target_compile_options(${QIEWER_ASAN_TARGET} PRIVATE /fsanitize=address /Zi)
            target_link_options(${QIEWER_ASAN_TARGET} PRIVATE /fsanitize=address /INCREMENTAL:NO /DEBUG)
        endforeach()
    endif()
    if(MSVC AND QIEWER_THUMBNAIL_DEBUG_HEAP)
        foreach(QIEWER_DEBUG_HEAP_TARGET QiewerThumbnail QiewerThumbnailProviderProbe)
            set_property(TARGET ${QIEWER_DEBUG_HEAP_TARGET} PROPERTY
                MSVC_RUNTIME_LIBRARY "MultiThreadedDebugDLL")
        endforeach()
        target_compile_definitions(QiewerThumbnailProviderProbe PRIVATE QIEWER_DEBUG_HEAP=1)
    endif()
    add_test(NAME QiewerThumbnailProviderProbe COMMAND QiewerThumbnailProviderProbe --isolated-stress)
    set_tests_properties(QiewerThumbnailProviderProbe PROPERTIES
        LABELS "isolated;thumbnail-provider"
        ENVIRONMENT "QIEWER_ALLOW_SYSTEM_INTEGRATION=")
    add_test(NAME QiewerModelRenderedThumbnail COMMAND QiewerThumbnailProviderProbe --model-thumbnails)
    set_tests_properties(QiewerModelRenderedThumbnail PROPERTIES
        LABELS "isolated;thumbnail-provider;model"
        ENVIRONMENT "QIEWER_ALLOW_SYSTEM_INTEGRATION=")
    add_test(NAME QiewerModelStreamThumbnail COMMAND QiewerThumbnailProviderProbe
        --model-stream-thumbnail "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_assets/model_stream_fixture.fbx")
    set_tests_properties(QiewerModelStreamThumbnail PROPERTIES
        LABELS "isolated;thumbnail-provider;model;stream"
        ENVIRONMENT "QIEWER_ALLOW_SYSTEM_INTEGRATION=")
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME QiewerExrBehaviorContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_exr_behavior_contract.py")
    add_test(NAME QiewerStandaloneViewerNavigationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_standalone_viewer_navigation_contract.py")
    add_test(NAME QiewerPdfOcrSplitModalContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pdf_ocr_split_modal_contract.py")
    add_test(NAME QiewerAllSupportedThumbnailTakeoverContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_all_supported_thumbnail_takeover_contract.py")
    add_test(NAME QiewerInstallerSelectedDefaultAssociationsContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_installer_selected_default_associations_contract.py")
    add_test(NAME QiewerPdfZoomSyncContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pdf_zoom_sync_contract.py")
    add_test(NAME QiewerPbrFixtureContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pbr_fixture_contract.py")
    add_test(NAME QiewerAdvancedPreviewSourceValidate
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/tools/validate_source.py")
    add_test(NAME QiewerAdvancedPreviewShutdownBudgetContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_advanced_preview_shutdown_budget_contract.py")
    add_test(NAME QiewerDeferredPreview2DContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_b4_deferred_preview_2d.py")
    add_test(NAME QiewerPdfShortReturnContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_b5_pdf_short_return.py")
    add_test(NAME QiewerUiInteractionContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ui_interaction_contract.py")
    add_test(NAME QiewerUiStateCleanupRegressionContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ui_state_cleanup_regression_contract.py")
    add_test(NAME QiewerBrowseOcrUiContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_browse_ocr_ui_regressions.py")
    add_test(NAME QiewerCompareReplaceSyncContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare_replace_sync_contract.py")
    add_test(NAME QiewerThumbnailToolbarModelIsolationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_thumbnail_toolbar_model_isolation_contract.py")
    add_test(NAME QiewerThumbnailTakeoverPreviewContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_thumbnail_takeover_preview_contract.py")
    add_test(NAME QiewerOpenExplorerThumbnailRefreshContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_open_explorer_thumbnail_refresh_contract.py")
    add_test(NAME QiewerThumbnailClsidGenerationUpgradeContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_thumbnail_clsid_generation_upgrade_contract.py")
    add_test(NAME QiewerThumbnailTypeOverlaySuppressionContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_thumbnail_type_overlay_suppression_contract.py")
    add_test(NAME QiewerThumbnailBadgeAspectRatioContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_thumbnail_badge_aspect_ratio_contract.py")
    add_test(NAME QiewerCompareShellRegistrationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare_shell_registration_contract.py")
    # The visible batch-conversion GUI regression is manual-only:
    # python tools/test_batch_conversion_gui.py <Qiewer.exe> <project-output-dir>
    # Do not register it with CTest or the automatic validation aggregate.
    add_test(NAME QiewerSplitModeContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_split_mode_contract.py")
    add_test(NAME QiewerAsyncNavigationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_async_navigation_contract.py")
    add_test(NAME QiewerDirectNativeBenchmarkContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_direct_native_benchmark_contract.py")
    add_test(NAME QiewerSourceProvenanceContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_source_provenance_contract.py")
    add_test(NAME QiewerTiledPresentationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_tiled_presentation_contract.py")
    add_test(NAME QiewerR10rProductFixContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_r10r_product_fix_contract.py")
    add_test(NAME QiewerR11NavChromeFeedbackContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_r11_nav_chrome_feedback_contract.py")
    add_test(NAME QiewerFixAllCacheAnimationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_fixall_cache_animation_contract.py")
    add_test(NAME QiewerAnimatedSequenceContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_animated_sequence_contract.py")
    add_test(NAME QiewerCompareVersionStripContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare_version_strip_contract.py")
    add_test(NAME QiewerFullRoundAuditContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_full_round_audit_contract.py")
    add_test(NAME QiewerStateTimingRaceContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_state_timing_race_contract.py")
    add_test(NAME QiewerViewportHeavyWorkContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_viewport_heavy_work_contract.py")
    add_test(NAME QiewerCacheThreadDeepAuditContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_cache_thread_deep_audit_contract.py")
    add_test(NAME QiewerCmykThumbnailInstallerContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_cmyk_thumbnail_fix_contract.py")
    add_test(NAME QiewerCompareFamilyNavigationContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare_family_navigation_contract.py")
    add_test(NAME QiewerCompareGestureEmptyPickerContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare_gesture_empty_picker_contract.py")
    add_test(NAME QiewerCompressionCompareInspectionContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compression_compare_inspection_contract.py")
    add_test(NAME QiewerEditWorkspaceContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_edit_workspace_contract.py")
    add_test(NAME QiewerThumbnailBrowserUiRevisionContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_thumbnail_browser_ui_revision_contract.py")
    add_test(NAME QiewerPsdUnifiedEditWorkspaceContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_psd_unified_edit_workspace_contract.py")
    add_test(NAME QiewerAiP0ViewportExportFlickerContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ai_p0_viewport_export_flicker_contract.py")
    add_test(NAME QiewerEditorShellSharedContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_editor_shell_shared_contract.py")
    add_test(NAME QiewerTimerIdUniquenessContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_timer_id_uniqueness_contract.py")
    add_test(NAME QiewerCommonAsyncAuthorityContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_common_async_authority_contract.py")
    add_test(NAME QiewerAsyncCommitAuthorityContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_async_commit_authority_contract.py")
    add_test(NAME QiewerAsyncLifecycleContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_async_lifecycle_contract.py")
    add_test(NAME QiewerArchitectureOwnershipContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_architecture_ownership_contract.py")
    add_test(NAME QiewerViewerAppPhysicalSplitContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_viewer_app_physical_split_contract.py")
    add_test(NAME QiewerP0StaticContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/test_p0_static_contract.py")
    add_test(NAME QiewerAiElementEditStaticP0Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/external/AiElementEdit/tests/test_static_contract.py")
    add_test(NAME QiewerAiVectorBadgeRefreshContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_ai_vector_badge_refresh_contract.py")
    add_test(NAME QiewerPsdQuickEditStaticP0Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/external/PsdQuickEdit/tests/test_static_contract.py")
    add_test(NAME QiewerOpenCvRestoreV13Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_opencv_restore_v13_contract.py")
    add_test(NAME QiewerRawCoreShadowContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_raw_core_shadow_contract.py")
    add_test(NAME QiewerRawPreviewDiagnosticsContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_raw_preview_diagnostics_contract.py")
    add_test(NAME QiewerPr13PdfWorkerContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pr13_pdf_worker_contract.py")
    add_test(NAME QiewerImageCacheOwnershipContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_image_cache_ownership_contract.py")
    add_test(NAME QiewerImageLoadOwnershipContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_image_load_ownership_contract.py")
    add_test(NAME QiewerRunningImagePanelContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_running_image_panel_contract.py")
    add_test(NAME QiewerDeleteFeedbackContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_delete_feedback_contract.py")
    add_test(NAME QiewerOverscrollRuntimeContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_overscroll_runtime_contract.py")
    add_test(NAME QiewerDesktopExplorerOrderContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_desktop_explorer_order_contract.py")
    add_test(NAME QiewerRestoreDependencyGate
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_restore_dependency_gate.py")
    add_test(NAME QiewerHumanRevision008Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_008_contract.py")
    add_test(NAME QiewerHumanRevision009Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_009_contract.py")
    add_test(NAME QiewerHumanRevision010Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_010_contract.py")
    add_test(NAME QiewerHumanRevision011Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_011_contract.py")
    add_test(NAME QiewerHumanRevision012Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_012_contract.py")
    add_test(NAME QiewerHumanRevision013Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_013_contract.py")
    add_test(NAME QiewerHumanRevision014Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_014_contract.py")
    add_test(NAME QiewerHumanRevision015Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_015_contract.py")
    add_test(NAME QiewerHumanRevision016Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_016_contract.py")
    add_test(NAME QiewerDeadCodeCleanup017Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_dead_code_cleanup_017_contract.py")
    add_test(NAME QiewerDeadCodeCleanup018Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_dead_code_cleanup_018_contract.py")
    add_test(NAME QiewerHumanRevision019Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_019_contract.py")
    add_test(NAME QiewerHumanRevision019R1Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_019_r1_contract.py")
    add_test(NAME QiewerEditCommitAuthorityContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_edit_commit_authority_contract.py")
    add_test(NAME QiewerHumanRevision020Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_020_contract.py")
    add_test(NAME QiewerHumanRevision021Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_021_contract.py")
    add_test(NAME QiewerFileCommitAuthorityContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_file_commit_authority_contract.py")
    add_test(NAME QiewerHumanRevision022Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_022_contract.py")
    add_test(NAME QiewerOperationGateAuthorityContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_operation_gate_authority_contract.py")
    add_test(NAME QiewerHumanRevision023Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_023_contract.py")
    add_test(NAME QiewerArchitectureBypassAuditContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_architecture_bypass_audit_contract.py")
    add_test(NAME QiewerHumanRevision024Contract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_human_revision_024_contract.py")
    add_test(NAME QiewerTestReachabilityAudit
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/audit_test_reachability.py")
    add_test(NAME QiewerR3AllBatchesContract
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_r3_all_batches_contract.py")
endif()

add_executable(QiewerRawCoreTests
    tools/tests/test_raw_core.cpp
    src/raw_core/raw_core.cpp
    src/thread_pool.cpp
)
target_compile_features(QiewerRawCoreTests PRIVATE cxx_std_17)
target_include_directories(QiewerRawCoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerRawCoreTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerRawCoreTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerRawCoreTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerRawCoreTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerRawCoreTests COMMAND QiewerRawCoreTests)


if(WIN32)
    add_executable(QiewerRawCudaDriverTests
        tools/tests/test_raw_cuda_driver.cpp
        src/raw_core/raw_core.cpp
        src/thread_pool.cpp
    )
    target_compile_features(QiewerRawCudaDriverTests PRIVATE cxx_std_17)
    target_include_directories(QiewerRawCudaDriverTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerRawCudaDriverTests PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    if(MSVC)
        set_property(TARGET QiewerRawCudaDriverTests PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerRawCudaDriverTests PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerRawCudaDriverTests COMMAND QiewerRawCudaDriverTests)
endif()

if(MSVC)
    set_source_files_properties(src/image_scale_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
else()
    set_source_files_properties(src/image_scale_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
endif()

add_executable(QiewerCoreTests    tools/tests/test_core.cpp
    src/file_identity.cpp
    src/path_utils.cpp
    src/sequence_runtime.cpp
    src/animation_runtime.cpp
    src/apng_runtime.cpp
    ${QIEWER_AUTO_OPTIMIZE_SOURCE}
    ${QIEWER_RESTORE_ENGINE_SOURCE}
    src/save_policy.cpp
    src/image_scale.cpp
    src/image_scale_avx2.cpp
    src/chroma_key.cpp
    src/thread_pool.cpp
    src/preview_proxy.cpp
    src/edit_recipe.cpp
    src/edit_session.cpp
    src/restore_artifact_cache.cpp
    src/browse_runtime.cpp
    src/compare_family.cpp
    src/split_detector.cpp
    src/split_session.cpp
    src/oklch_preview.cpp
    src/jpeg_fast_decoder.cpp
    src/png_structure.cpp
    src/png_quantizer.cpp
    src/png_perceptual.cpp
    src/performance_metrics.cpp
    src/thumbnail_handler_state.cpp
    src/ui/hsl_color_picker_popup.cpp
)
target_compile_features(QiewerCoreTests PRIVATE cxx_std_17)
target_include_directories(QiewerCoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(QIEWER_OPENCV_ENABLED)
    target_compile_definitions(QiewerCoreTests PRIVATE FASTICC_HAVE_OPENCV=1)
    target_include_directories(QiewerCoreTests PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(QiewerCoreTests PRIVATE ${OpenCV_LIBS})
endif()
target_compile_definitions(QiewerCoreTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(FASTICC_JPEG_TARGET)
    target_compile_definitions(QiewerCoreTests PRIVATE FASTICC_HAVE_LIBJPEG=1)
    target_link_libraries(QiewerCoreTests PRIVATE ${FASTICC_JPEG_TARGET})
endif()
if(MSVC)
    set_property(TARGET QiewerCoreTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerCoreTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerCoreTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerCoreTests COMMAND QiewerCoreTests)
if(WIN32)
    # Restore-linked tests must resolve the already staged, authority-owned
    # runtime instead of depending on the caller's ambient PATH.
    set_tests_properties(QiewerCoreTests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${QIEWER_RESTORE_RUNTIME_DIR}"
        ENVIRONMENT
            "QIEWER_RESTORE_SDK_DLL=${QIEWER_RESTORE_RUNTIME_DIR}/restore_sdk.dll;QIEWER_RESTORE_CASCADE_ROOT=${QIEWER_RESTORE_RUNTIME_DIR}/haarcascades")
    add_dependencies(QiewerCoreTests QiewerStageRestoreSdkRuntime QiewerRestoreWorker)
    target_link_libraries(QiewerCoreTests PRIVATE dwmapi)
endif()

add_executable(QiewerPathUtilsTests
    tools/tests/test_path_utils.cpp
    src/path_utils.cpp
    src/image_format_policy.cpp
)
target_compile_features(QiewerPathUtilsTests PRIVATE cxx_std_17)
target_include_directories(QiewerPathUtilsTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/preview/include")
target_compile_definitions(QiewerPathUtilsTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerPathUtilsTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPathUtilsTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerPathUtilsTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerPathUtilsTests COMMAND QiewerPathUtilsTests)

add_executable(QiewerSettingsPersistenceTests
    tools/tests/test_settings_persistence.cpp
    src/settings_persistence.cpp
    src/file_associations.cpp
    src/atomic_file_writer.cpp
    src/file_commit_transaction.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerSettingsPersistenceTests PRIVATE cxx_std_17)
target_include_directories(QiewerSettingsPersistenceTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerSettingsPersistenceTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(QiewerSettingsPersistenceTests PRIVATE crypt32 shell32 ole32)
if(MSVC)
    set_property(TARGET QiewerSettingsPersistenceTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerSettingsPersistenceTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerSettingsPersistenceTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerSettingsPersistenceTests COMMAND QiewerSettingsPersistenceTests)

add_executable(QiewerFileAssociationTests
    tools/tests/test_file_associations.cpp
    src/file_associations.cpp
)
target_compile_features(QiewerFileAssociationTests PRIVATE cxx_std_17)
target_include_directories(QiewerFileAssociationTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerFileAssociationTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerFileAssociationTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerFileAssociationTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerFileAssociationTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerFileAssociationTests COMMAND QiewerFileAssociationTests)

add_executable(QiewerImageDecodeTests
    tools/tests/test_image_decode.cpp
    src/image_decode.cpp
    src/wic_image_decode.cpp
    src/performance_metrics.cpp
)
target_compile_features(QiewerImageDecodeTests PRIVATE cxx_std_17)
target_include_directories(QiewerImageDecodeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerImageDecodeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(QiewerImageDecodeTests PRIVATE windowscodecs ole32)
if(MSVC)
    set_property(TARGET QiewerImageDecodeTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerImageDecodeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerImageDecodeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerImageDecodeTests COMMAND QiewerImageDecodeTests)

add_executable(QiewerIccColorTests
    tools/tests/test_icc_color.cpp
    src/icc_color.cpp
)
target_compile_features(QiewerIccColorTests PRIVATE cxx_std_17)
target_include_directories(QiewerIccColorTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerIccColorTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerIccColorTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerIccColorTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerIccColorTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerIccColorTests COMMAND QiewerIccColorTests)

add_executable(QiewerAnimatedImageDecodeTests
    tools/tests/test_animated_image_decode.cpp
    src/animated_image_decode.cpp
    src/animation_runtime.cpp
)
target_compile_features(QiewerAnimatedImageDecodeTests PRIVATE cxx_std_17)
target_include_directories(QiewerAnimatedImageDecodeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerAnimatedImageDecodeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerAnimatedImageDecodeTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAnimatedImageDecodeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerAnimatedImageDecodeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerAnimatedImageDecodeTests COMMAND QiewerAnimatedImageDecodeTests)

add_executable(QiewerEmbeddedPreviewDecodeTests
    tools/tests/test_embedded_preview_decode.cpp
    src/embedded_preview_decode.cpp
)
target_compile_features(QiewerEmbeddedPreviewDecodeTests PRIVATE cxx_std_17)
target_include_directories(QiewerEmbeddedPreviewDecodeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerEmbeddedPreviewDecodeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerEmbeddedPreviewDecodeTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerEmbeddedPreviewDecodeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerEmbeddedPreviewDecodeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerEmbeddedPreviewDecodeTests COMMAND QiewerEmbeddedPreviewDecodeTests)

add_executable(QiewerUiAsyncGateTests
    tools/tests/test_ui_async_gate.cpp
    src/ui_async_gate.cpp
)
target_compile_features(QiewerUiAsyncGateTests PRIVATE cxx_std_17)
target_include_directories(QiewerUiAsyncGateTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerUiAsyncGateTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerUiAsyncGateTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerUiAsyncGateTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerUiAsyncGateTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerUiAsyncGateTests COMMAND QiewerUiAsyncGateTests)

add_executable(QiewerPresentationOverlayLeaseTests
    tools/tests/test_presentation_overlay_lease.cpp
)
target_compile_features(QiewerPresentationOverlayLeaseTests PRIVATE cxx_std_17)
target_include_directories(QiewerPresentationOverlayLeaseTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerPresentationOverlayLeaseTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerPresentationOverlayLeaseTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPresentationOverlayLeaseTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerPresentationOverlayLeaseTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerPresentationOverlayLeaseTests COMMAND QiewerPresentationOverlayLeaseTests)


add_executable(QiewerViewerPipelineRuntimeTests
    tools/tests/test_viewer_pipeline_runtime.cpp
    src/viewer_pipeline_runtime.cpp
    src/file_identity.cpp
    src/ui_async_gate.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerViewerPipelineRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerViewerPipelineRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerViewerPipelineRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerViewerPipelineRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerViewerPipelineRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerViewerPipelineRuntimeTests COMMAND QiewerViewerPipelineRuntimeTests)

add_executable(QiewerImageLoadRuntimeTests
    tools/tests/test_image_load_runtime.cpp
    src/ui_async_gate.cpp
)
target_compile_features(QiewerImageLoadRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerImageLoadRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerImageLoadRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerImageLoadRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerImageLoadRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerImageLoadRuntimeTests COMMAND QiewerImageLoadRuntimeTests)

add_executable(QiewerImageCacheRuntimeTests
    tools/tests/test_image_cache_runtime.cpp
    src/file_identity.cpp
    src/ui_async_gate.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerImageCacheRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerImageCacheRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerImageCacheRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerImageCacheRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerImageCacheRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerImageCacheRuntimeTests COMMAND QiewerImageCacheRuntimeTests)

add_executable(QiewerDeferredPreview2DTests
    tools/tests/test_deferred_preview_2d.cpp
    src/advanced_preview_host.cpp
    src/file_commit_transaction.cpp
    src/diagnostics.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerDeferredPreview2DTests PRIVATE cxx_std_17)
target_compile_definitions(QiewerDeferredPreview2DTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_include_directories(QiewerDeferredPreview2DTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/preview/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/integration/qiewer"
)
target_link_libraries(QiewerDeferredPreview2DTests PRIVATE
    Qiewer::PreviewBridge
    d3d11
    dxgi
    user32
    gdi32
    ole32
    shlwapi
)
if(MSVC)
    set_property(TARGET QiewerDeferredPreview2DTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerDeferredPreview2DTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerDeferredPreview2DTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerDeferredPreview2DTests COMMAND QiewerDeferredPreview2DTests)
set_tests_properties(QiewerDeferredPreview2DTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(QiewerTiledPresentationLayoutTests
    tools/tests/test_tiled_presentation_layout.cpp
)
target_compile_features(QiewerTiledPresentationLayoutTests PRIVATE cxx_std_17)
target_include_directories(QiewerTiledPresentationLayoutTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerTiledPresentationLayoutTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerTiledPresentationLayoutTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerTiledPresentationLayoutTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerTiledPresentationLayoutTests COMMAND QiewerTiledPresentationLayoutTests)

add_executable(QiewerFolderBrowseRuntimeTests
    tools/tests/test_folder_browse_runtime.cpp
    src/ui_async_gate.cpp
    src/path_utils.cpp
    src/file_identity.cpp
    src/file_scan.cpp
    src/image_format_policy.cpp
)
target_compile_features(QiewerFolderBrowseRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerFolderBrowseRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(QiewerFolderBrowseRuntimeTests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/integration/qiewer"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/preview/include")
if(WIN32)
    target_link_libraries(QiewerFolderBrowseRuntimeTests PRIVATE shlwapi ole32 oleaut32 shell32 propsys)
endif()
if(MSVC)
    set_property(TARGET QiewerFolderBrowseRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerFolderBrowseRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerFolderBrowseRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerFolderBrowseRuntimeTests COMMAND QiewerFolderBrowseRuntimeTests)

if(WIN32)
    add_executable(QiewerRawJpegBrowsePreferenceTests
        tools/tests/test_raw_jpeg_browse_preference.cpp
    )
    target_compile_features(QiewerRawJpegBrowsePreferenceTests PRIVATE cxx_std_17)
    target_compile_definitions(QiewerRawJpegBrowsePreferenceTests PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_include_directories(QiewerRawJpegBrowsePreferenceTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(QiewerRawJpegBrowsePreferenceTests PRIVATE advapi32)
    if(MSVC)
        set_property(TARGET QiewerRawJpegBrowsePreferenceTests PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerRawJpegBrowsePreferenceTests PRIVATE /W4 /WX /permissive- /utf-8)
    else()
        target_compile_options(QiewerRawJpegBrowsePreferenceTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME QiewerRawJpegBrowsePreferenceTests COMMAND QiewerRawJpegBrowsePreferenceTests)
endif()

add_executable(QiewerTemporaryGroupRuntimeTests
    tools/tests/test_temporary_group_runtime.cpp
    src/ui_async_gate.cpp
    src/temporary_group.cpp
    src/path_utils.cpp
    src/file_identity.cpp
    src/atomic_file_writer.cpp
)
target_compile_features(QiewerTemporaryGroupRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerTemporaryGroupRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(WIN32)
    target_link_libraries(QiewerTemporaryGroupRuntimeTests PRIVATE ole32 shell32)
endif()
if(MSVC)
    set_property(TARGET QiewerTemporaryGroupRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerTemporaryGroupRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerTemporaryGroupRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerTemporaryGroupRuntimeTests COMMAND QiewerTemporaryGroupRuntimeTests)

if(WIN32)
    # Native recycle experiments remain opt-in. The registered test exercises
    # CLI admission and path boundaries without touching files or the Shell.
    add_executable(QiewerRecycleNativeProbe EXCLUDE_FROM_ALL
        tools/recycle_native_probe.cpp
        src/file_commit_transaction.cpp
        src/file_identity.cpp
        src/path_utils.cpp
        src/atomic_file_writer.cpp
    )
    target_compile_features(QiewerRecycleNativeProbe PRIVATE cxx_std_17)
    target_compile_definitions(QiewerRecycleNativeProbe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_include_directories(QiewerRecycleNativeProbe PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(MSVC)
        target_compile_options(QiewerRecycleNativeProbe PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerRecycleNativeProbeAdmission COMMAND QiewerRecycleNativeProbe --self-test)

    add_executable(QiewerRecipeSaveRuntimeTests
        tools/tests/test_recipe_save_runtime.cpp
        src/file_commit_transaction.cpp
        src/file_identity.cpp
        src/path_utils.cpp
        src/atomic_file_writer.cpp
    )
    target_compile_features(QiewerRecipeSaveRuntimeTests PRIVATE cxx_std_17)
    target_compile_definitions(QiewerRecipeSaveRuntimeTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_include_directories(QiewerRecipeSaveRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    if(MSVC)
        set_property(TARGET QiewerRecipeSaveRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerRecipeSaveRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerRecipeSaveRuntimeTests COMMAND QiewerRecipeSaveRuntimeTests)
endif()

add_executable(QiewerCompareAsyncRuntimeTests
    tools/tests/test_compare_async_runtime.cpp
    src/compare_async_runtime.cpp
    src/ui_async_gate.cpp
)
target_compile_features(QiewerCompareAsyncRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerCompareAsyncRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerCompareAsyncRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerCompareAsyncRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerCompareAsyncRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerCompareAsyncRuntimeTests COMMAND QiewerCompareAsyncRuntimeTests)

add_executable(QiewerPdfAsyncRuntimeTests
    tools/tests/test_pdf_async_runtime.cpp
    src/pdf_async_runtime.cpp
    src/ui_async_gate.cpp
)
target_compile_features(QiewerPdfAsyncRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerPdfAsyncRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerPdfAsyncRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPdfAsyncRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerPdfAsyncRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerPdfAsyncRuntimeTests COMMAND QiewerPdfAsyncRuntimeTests)

add_executable(QiewerSequenceRuntimeStateTests
    tools/tests/test_sequence_runtime_state.cpp
    src/sequence_runtime.cpp
)
target_compile_features(QiewerSequenceRuntimeStateTests PRIVATE cxx_std_17)
target_include_directories(QiewerSequenceRuntimeStateTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerSequenceRuntimeStateTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerSequenceRuntimeStateTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerSequenceRuntimeStateTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerSequenceRuntimeStateTests COMMAND QiewerSequenceRuntimeStateTests)

add_executable(QiewerEditCommitCoordinatorTests
    tools/tests/test_edit_commit_coordinator.cpp
    src/edit_commit_coordinator.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerEditCommitCoordinatorTests PRIVATE cxx_std_17)
target_include_directories(QiewerEditCommitCoordinatorTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerEditCommitCoordinatorTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerEditCommitCoordinatorTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerEditCommitCoordinatorTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerEditCommitCoordinatorTests COMMAND QiewerEditCommitCoordinatorTests)

add_executable(QiewerFileCommitTransactionTests
    tools/tests/test_file_commit_transaction.cpp
    src/file_commit_transaction.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerFileCommitTransactionTests PRIVATE cxx_std_17)
target_include_directories(QiewerFileCommitTransactionTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerFileCommitTransactionTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerFileCommitTransactionTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerFileCommitTransactionTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerFileCommitTransactionTests COMMAND QiewerFileCommitTransactionTests)

add_executable(QiewerFileCommitRaceTests
    tools/tests/test_file_commit_races.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerFileCommitRaceTests PRIVATE cxx_std_17)
target_include_directories(QiewerFileCommitRaceTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerFileCommitRaceTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerFileCommitRaceTests PRIVATE /W4 /WX /permissive- /utf-8 /UNDEBUG)
else()
    target_compile_options(QiewerFileCommitRaceTests PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
endif()
add_test(NAME QiewerFileCommitRaceTests COMMAND QiewerFileCommitRaceTests)
set_tests_properties(QiewerFileCommitRaceTests PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(QiewerJpegExifBoundsTests
    tools/tests/test_jpeg_exif_bounds.cpp
    src/file_identity.cpp
    src/path_utils.cpp
    src/jpeg_fast_decoder.cpp
    src/jpeg_transform.cpp
    src/performance_metrics.cpp
)
target_compile_features(QiewerJpegExifBoundsTests PRIVATE cxx_std_17)
target_compile_definitions(QiewerJpegExifBoundsTests PRIVATE FASTICC_HAVE_LIBJPEG=1 WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(QiewerJpegExifBoundsTests PRIVATE ${FASTICC_JPEG_TARGET} gdiplus)
if(MSVC)
    set_property(TARGET QiewerJpegExifBoundsTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerJpegExifBoundsTests PRIVATE /W4 /WX /permissive- /utf-8)
endif()
add_test(NAME QiewerJpegExifBoundsTests COMMAND QiewerJpegExifBoundsTests)
set_tests_properties(QiewerJpegExifBoundsTests PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(QiewerThumbnailRegistrationIsolatedTests
    tools/tests/test_thumbnail_registration_isolated.cpp
    src/thumbnail_handler_state.cpp
)
target_compile_features(QiewerThumbnailRegistrationIsolatedTests PRIVATE cxx_std_20)
target_include_directories(QiewerThumbnailRegistrationIsolatedTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerThumbnailRegistrationIsolatedTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(QiewerThumbnailRegistrationIsolatedTests PRIVATE advapi32 gdi32 ole32 oleaut32 shell32 shlwapi windowscodecs uuid)

add_executable(QiewerPbrOutputCommitTests
    tools/tests/test_pbr_output_commit.cpp
    src/diagnostics.cpp
    src/file_commit_transaction.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerPbrOutputCommitTests PRIVATE cxx_std_17)
target_include_directories(QiewerPbrOutputCommitTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/preview/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/external/QiewerAdvancedPreview/integration/qiewer")
target_compile_definitions(QiewerPbrOutputCommitTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(QiewerPbrOutputCommitTests PRIVATE Qiewer::PreviewBridge d3d11 dxgi user32 gdi32 ole32 shlwapi advapi32)

add_executable(QiewerPsdOutputStageTests external/PsdQuickEdit/tests/output_stage_selftest.cpp)
target_compile_features(QiewerPsdOutputStageTests PRIVATE cxx_std_20)
target_compile_definitions(QiewerPsdOutputStageTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(QiewerPsdOutputStageTests PRIVATE QiewerPsdQuickEdit)

add_executable(QiewerAiExportCommitTests tools/tests/test_ai_export_commit.cpp)
target_compile_features(QiewerAiExportCommitTests PRIVATE cxx_std_20)
target_compile_definitions(QiewerAiExportCommitTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(QiewerAiExportCommitTests PRIVATE QiewerAiElementEdit)
add_custom_command(TARGET QiewerAiExportCommitTests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${QIEWER_ZSTD_RUNTIME}" "$<TARGET_FILE_DIR:QiewerAiExportCommitTests>/libzstd.dll")

foreach(qiewer_repair_test IN ITEMS QiewerThumbnailRegistrationIsolatedTests QiewerPbrOutputCommitTests QiewerPsdOutputStageTests QiewerAiExportCommitTests)
    if(MSVC)
        set_property(TARGET ${qiewer_repair_test} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(${qiewer_repair_test} PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus /UNDEBUG)
    endif()
    add_test(NAME ${qiewer_repair_test} COMMAND ${qiewer_repair_test})
    set_tests_properties(${qiewer_repair_test} PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endforeach()
set_tests_properties(QiewerAiExportCommitTests PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME QiewerShellRecoveryIsolatedTests COMMAND "${QIEWER_POWERSHELL_EXECUTABLE}"
    -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/test_shell_recovery.ps1")
# test_dev_conversion_preview.ps1 exercises dev-environment registry staging outside CTest;
# tooling validation runs it only when installer/qiewer-dev-conversion.ps1 changes.

add_executable(QiewerOperationGateTests
    tools/tests/test_operation_gate.cpp
    src/operation_gate.cpp
)
target_compile_features(QiewerOperationGateTests PRIVATE cxx_std_17)
target_include_directories(QiewerOperationGateTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerOperationGateTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerOperationGateTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerOperationGateTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerOperationGateTests COMMAND QiewerOperationGateTests)

add_executable(QiewerEditWorkspaceRuntimeTests
    tools/tests/test_edit_workspace_runtime.cpp
    src/edit_workspace_runtime.cpp
    src/file_identity.cpp
        src/qiewer_document.h
        src/qiewer_layer.h
        src/qiewer_layer_tree.h
    src/ui_async_gate.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerEditWorkspaceRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerEditWorkspaceRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerEditWorkspaceRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerEditWorkspaceRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerEditWorkspaceRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerEditWorkspaceRuntimeTests COMMAND QiewerEditWorkspaceRuntimeTests)

add_executable(QiewerAsyncLifecycleTests
    tools/tests/test_async_lifecycle.cpp
    src/ui_async_gate.cpp
)
target_compile_features(QiewerAsyncLifecycleTests PRIVATE cxx_std_17)
target_include_directories(QiewerAsyncLifecycleTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerAsyncLifecycleTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAsyncLifecycleTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerAsyncLifecycleTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerAsyncLifecycleTests COMMAND QiewerAsyncLifecycleTests)

add_executable(QiewerBrowseNavigationStateTests
    tools/tests/test_browse_navigation_state.cpp
    src/browse_runtime.cpp
    $<$<BOOL:${WIN32}>:src/ui_motion_runtime.cpp>
)
target_compile_features(QiewerBrowseNavigationStateTests PRIVATE cxx_std_17)
target_include_directories(QiewerBrowseNavigationStateTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerBrowseNavigationStateTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerBrowseNavigationStateTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerBrowseNavigationStateTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerBrowseNavigationStateTests COMMAND QiewerBrowseNavigationStateTests)

add_executable(QiewerContextPopupLayoutTests
    tools/tests/test_context_popup_layout.cpp
    src/context_popup_layout.cpp
)
target_compile_features(QiewerContextPopupLayoutTests PRIVATE cxx_std_17)
target_include_directories(QiewerContextPopupLayoutTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerContextPopupLayoutTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerContextPopupLayoutTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerContextPopupLayoutTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerContextPopupLayoutTests COMMAND QiewerContextPopupLayoutTests)

add_executable(QiewerToolbarLayoutTests
    tools/tests/test_toolbar_layout.cpp
    src/toolbar_layout.cpp
)
target_compile_features(QiewerToolbarLayoutTests PRIVATE cxx_std_17)
target_include_directories(QiewerToolbarLayoutTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerToolbarLayoutTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerToolbarLayoutTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerToolbarLayoutTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerToolbarLayoutTests COMMAND QiewerToolbarLayoutTests)

add_executable(QiewerCollageTests
    tools/tests/test_collage_layout.cpp
    src/collage_layout.cpp
    src/collage_session.cpp
)
target_compile_features(QiewerCollageTests PRIVATE cxx_std_17)
target_include_directories(QiewerCollageTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerCollageTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerCollageTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerCollageTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerCollageTests COMMAND QiewerCollageTests)

add_executable(QiewerViewportGeometryTests
    tools/tests/test_viewport_geometry.cpp
    src/viewport_geometry.cpp
)
target_compile_features(QiewerViewportGeometryTests PRIVATE cxx_std_17)
target_include_directories(QiewerViewportGeometryTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerViewportGeometryTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerViewportGeometryTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerViewportGeometryTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerViewportGeometryTests COMMAND QiewerViewportGeometryTests)

add_executable(QiewerViewportInteractionRouteTests
    tools/tests/test_viewport_interaction_route.cpp
    src/viewport_interaction_route.cpp
)
target_compile_features(QiewerViewportInteractionRouteTests PRIVATE cxx_std_17)
target_include_directories(QiewerViewportInteractionRouteTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerViewportInteractionRouteTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerViewportInteractionRouteTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerViewportInteractionRouteTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerViewportInteractionRouteTests COMMAND QiewerViewportInteractionRouteTests)

add_executable(QiewerInputRoutePolicyTests
    tools/tests/test_input_route_policy.cpp
    src/input_route_policy.cpp
)
target_compile_features(QiewerInputRoutePolicyTests PRIVATE cxx_std_17)
target_include_directories(QiewerInputRoutePolicyTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerInputRoutePolicyTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerInputRoutePolicyTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerInputRoutePolicyTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerInputRoutePolicyTests COMMAND QiewerInputRoutePolicyTests)

add_executable(QiewerSplitGeometryTests
    src/split_session.cpp
    tools/tests/test_split_geometry.cpp
    src/split_geometry.cpp
)
target_compile_features(QiewerSplitGeometryTests PRIVATE cxx_std_17)
target_include_directories(QiewerSplitGeometryTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerSplitGeometryTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerSplitGeometryTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerSplitGeometryTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerSplitGeometryTests COMMAND QiewerSplitGeometryTests)

add_executable(QiewerSplitDetectorTests
    tools/tests/test_split_detector.cpp
    src/split_detector.cpp
    src/split_session.cpp
    src/split_geometry.cpp
)
target_compile_features(QiewerSplitDetectorTests PRIVATE cxx_std_17)
target_include_directories(QiewerSplitDetectorTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(QIEWER_OPENCV_ENABLED)
    target_compile_definitions(QiewerSplitDetectorTests PRIVATE FASTICC_HAVE_OPENCV=1)
    target_include_directories(QiewerSplitDetectorTests PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(QiewerSplitDetectorTests PRIVATE ${OpenCV_LIBS})
endif()
if(MSVC)
    set_property(TARGET QiewerSplitDetectorTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerSplitDetectorTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerSplitDetectorTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerSplitDetectorTests COMMAND QiewerSplitDetectorTests)

add_executable(QiewerEditHistoryTests
    tools/tests/test_edit_history.cpp
    src/edit_session.cpp
    src/restore_artifact_cache.cpp
    ${QIEWER_AUTO_OPTIMIZE_SOURCE}
    ${QIEWER_RESTORE_ENGINE_SOURCE}
    src/edit_recipe.cpp
    src/thread_pool.cpp
    src/image_scale.cpp
    src/image_scale_avx2.cpp
    src/chroma_key.cpp
    src/preview_proxy.cpp
    src/performance_metrics.cpp
)
target_compile_features(QiewerEditHistoryTests PRIVATE cxx_std_17)
target_include_directories(QiewerEditHistoryTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(QIEWER_OPENCV_ENABLED)
    target_compile_definitions(QiewerEditHistoryTests PRIVATE FASTICC_HAVE_OPENCV=1)
    target_include_directories(QiewerEditHistoryTests PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(QiewerEditHistoryTests PRIVATE ${OpenCV_LIBS})
endif()
if(MSVC)
    set_property(TARGET QiewerEditHistoryTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerEditHistoryTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerEditHistoryTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerEditHistoryTests COMMAND QiewerEditHistoryTests)
if(WIN32)
    # This target exercises the same Restore adapter as QiewerCoreTests.
    # Keep its CTest loader context independent of the caller's ambient PATH.
    set_tests_properties(QiewerEditHistoryTests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${QIEWER_RESTORE_RUNTIME_DIR}"
        ENVIRONMENT
            "QIEWER_RESTORE_SDK_DLL=${QIEWER_RESTORE_RUNTIME_DIR}/restore_sdk.dll;QIEWER_RESTORE_CASCADE_ROOT=${QIEWER_RESTORE_RUNTIME_DIR}/haarcascades")
    add_dependencies(QiewerEditHistoryTests QiewerStageRestoreSdkRuntime QiewerRestoreWorker)
endif()

if(WIN32)
    add_executable(QiewerMediaWorkerTests
        tools/tests/test_media_worker.cpp
        src/ipc/media_worker_client_win.cpp
        src/file_identity.cpp
        src/path_utils.cpp
    )
    target_compile_features(QiewerMediaWorkerTests PRIVATE cxx_std_17)
    target_include_directories(QiewerMediaWorkerTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerMediaWorkerTests PRIVATE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerMediaWorkerTests PRIVATE
        advapi32 ole32 shell32 shlwapi user32 windowscodecs)
    if(MSVC)
        set_property(TARGET QiewerMediaWorkerTests PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerMediaWorkerTests PRIVATE /W4 /WX /permissive- /utf-8 /UNDEBUG)
    endif()
    add_dependencies(QiewerMediaWorkerTests QiewerMediaWorker)
    add_test(NAME QiewerMediaWorkerTests COMMAND QiewerMediaWorkerTests)

    if(QIEWER_OPENCV_ENABLED)
        add_executable(QiewerRestoreWorkerTests
            tools/tests/test_restore_worker.cpp
            ${QIEWER_RESTORE_ENGINE_SOURCE}
        )
        target_compile_features(QiewerRestoreWorkerTests PRIVATE cxx_std_17)
        target_include_directories(QiewerRestoreWorkerTests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            ${OpenCV_INCLUDE_DIRS})
        target_compile_definitions(QiewerRestoreWorkerTests PRIVATE
            FASTICC_HAVE_OPENCV=1
            UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
        target_link_libraries(QiewerRestoreWorkerTests PRIVATE
            ${OpenCV_LIBS}
            advapi32 ole32 shell32 shlwapi user32)
        if(MSVC)
            set_property(TARGET QiewerRestoreWorkerTests PROPERTY
                MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
            target_compile_options(QiewerRestoreWorkerTests PRIVATE /W4 /WX /permissive- /utf-8 /UNDEBUG)
        endif()
        if(EXISTS "${QIEWER_OPENCV_RUNTIME}")
            add_custom_command(TARGET QiewerRestoreWorkerTests POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${QIEWER_OPENCV_RUNTIME}" "$<TARGET_FILE_DIR:QiewerRestoreWorkerTests>/opencv_world4130.dll"
                COMMENT "QiewerRestoreWorkerTests: staging OpenCV runtime")
        endif()
        add_dependencies(QiewerRestoreWorkerTests QiewerRestoreWorker QiewerStageRestoreSdkRuntime)
        add_test(NAME QiewerRestoreWorkerTests COMMAND QiewerRestoreWorkerTests)
        set_tests_properties(QiewerRestoreWorkerTests PROPERTIES
            ENVIRONMENT_MODIFICATION
                "PATH=path_list_prepend:${QIEWER_RESTORE_RUNTIME_DIR}"
            ENVIRONMENT
                "QIEWER_RESTORE_SDK_DLL=${QIEWER_RESTORE_RUNTIME_DIR}/restore_sdk.dll;QIEWER_RESTORE_CASCADE_ROOT=${QIEWER_RESTORE_RUNTIME_DIR}/haarcascades")
    endif()

    add_executable(QiewerThumbnailBadgeTests
        tools/tests/test_thumbnail_badge.cpp)
    target_compile_features(QiewerThumbnailBadgeTests PRIVATE cxx_std_17)
    target_include_directories(QiewerThumbnailBadgeTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerThumbnailBadgeTests PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        set_property(TARGET QiewerThumbnailBadgeTests PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerThumbnailBadgeTests PRIVATE
            /W4 /WX /permissive- /utf-8 /UNDEBUG)
    endif()
    add_test(NAME QiewerThumbnailBadgeTests COMMAND QiewerThumbnailBadgeTests)
endif()

if(WIN32)
    add_executable(QiewerOcrTests
        tools/tests/test_ocr.cpp
        src/ocr/tencent_ocr_auth.cpp
        src/ocr/tencent_ocr_client.cpp
        src/ocr/ocr_controller.cpp
    )
    target_compile_features(QiewerOcrTests PRIVATE cxx_std_17)
    target_include_directories(QiewerOcrTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerOcrTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerOcrTests PRIVATE
        winhttp
        bcrypt
        windowsapp
        runtimeobject
    )
    if(MSVC)
        set_property(TARGET QiewerOcrTests PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerOcrTests PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerOcrTests COMMAND QiewerOcrTests)
endif()

add_executable(QiewerDocumentTests
    tools/tests/test_qiewer_document.cpp
)
target_compile_features(QiewerDocumentTests PRIVATE cxx_std_17)
target_include_directories(QiewerDocumentTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerDocumentTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerDocumentTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerDocumentTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerDocumentTests COMMAND QiewerDocumentTests)

add_executable(QiewerCompareSessionRuntimeTests
    tools/tests/test_compare_session_runtime.cpp
    src/compare_async_runtime.cpp
    src/file_identity.cpp
    src/ui_async_gate.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerCompareSessionRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerCompareSessionRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerCompareSessionRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerCompareSessionRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerCompareSessionRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerCompareSessionRuntimeTests COMMAND QiewerCompareSessionRuntimeTests)

add_executable(QiewerPdfSessionRuntimeTests
    tools/tests/test_pdf_session_runtime.cpp
    src/pdf_async_runtime.cpp
    src/ui_async_gate.cpp
    src/file_identity.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerPdfSessionRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerPdfSessionRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerPdfSessionRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerPdfSessionRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerPdfSessionRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerPdfSessionRuntimeTests COMMAND QiewerPdfSessionRuntimeTests)

if(BUILD_TESTING AND Python3_Interpreter_FOUND)
    add_test(NAME QiewerComparePdfSessionOwnershipContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare_pdf_session_ownership_contract.py)
endif()

add_executable(QiewerSequenceSessionRuntimeTests
    tools/tests/test_sequence_session_runtime.cpp
    src/sequence_runtime.cpp
)
target_compile_features(QiewerSequenceSessionRuntimeTests PRIVATE cxx_std_17)
target_include_directories(QiewerSequenceSessionRuntimeTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerSequenceSessionRuntimeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerSequenceSessionRuntimeTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerSequenceSessionRuntimeTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerSequenceSessionRuntimeTests COMMAND QiewerSequenceSessionRuntimeTests)

add_executable(QiewerEditWorkspaceSessionStateTests
    tools/tests/test_edit_workspace_session_state.cpp
    src/edit_workspace_runtime.cpp
    src/file_identity.cpp
        src/qiewer_document.h
        src/qiewer_layer.h
        src/qiewer_layer_tree.h
    src/ui_async_gate.cpp
    src/path_utils.cpp
)
target_compile_features(QiewerEditWorkspaceSessionStateTests PRIVATE cxx_std_17)
target_include_directories(QiewerEditWorkspaceSessionStateTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerEditWorkspaceSessionStateTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerEditWorkspaceSessionStateTests PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(QiewerEditWorkspaceSessionStateTests PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
add_test(NAME QiewerEditWorkspaceSessionStateTests COMMAND QiewerEditWorkspaceSessionStateTests)

# The C++ test executables are built by the Release gate, but several of them
# use standard assert() checks. Keep those checks active and isolate the test
# targets from the Windows min/max macros without changing the Release app.
set(QIEWER_CPP_TEST_TARGETS
    QiewerCoreTests
    QiewerPathUtilsTests
    QiewerSettingsPersistenceTests
    QiewerFileAssociationTests
    QiewerImageDecodeTests
    QiewerIccColorTests
    QiewerAnimatedImageDecodeTests
    QiewerEmbeddedPreviewDecodeTests
    QiewerUiAsyncGateTests
    QiewerViewerPipelineRuntimeTests
    QiewerImageLoadRuntimeTests
    QiewerImageCacheRuntimeTests
    QiewerDeferredPreview2DTests
    QiewerTiledPresentationLayoutTests
    QiewerFolderBrowseRuntimeTests
    QiewerRawJpegBrowsePreferenceTests
    QiewerTemporaryGroupRuntimeTests
    QiewerCompareAsyncRuntimeTests
    QiewerPdfAsyncRuntimeTests
    QiewerSequenceRuntimeStateTests
    QiewerEditWorkspaceRuntimeTests
    QiewerEditCommitCoordinatorTests
    QiewerFileCommitTransactionTests
    QiewerFileCommitRaceTests
    QiewerJpegExifBoundsTests
    QiewerThumbnailRegistrationIsolatedTests
    QiewerPbrOutputCommitTests
    QiewerPsdOutputStageTests
    QiewerAiExportCommitTests
    QiewerOperationGateTests
    QiewerAsyncLifecycleTests
    QiewerBrowseNavigationStateTests
    QiewerContextPopupLayoutTests
    QiewerToolbarLayoutTests
    QiewerViewportGeometryTests
    QiewerViewportInteractionRouteTests
    QiewerInputRoutePolicyTests
    QiewerSplitGeometryTests
    QiewerSplitDetectorTests
    QiewerCollageTests
    QiewerEditHistoryTests
    QiewerDocumentTests
    QiewerCompareSessionRuntimeTests
    QiewerPdfSessionRuntimeTests
    QiewerSequenceSessionRuntimeTests
    QiewerEditWorkspaceSessionStateTests
    QiewerPresentationOverlayLeaseTests
)
foreach(qiewer_test_target IN LISTS QIEWER_CPP_TEST_TARGETS)
    if(MSVC)
        target_compile_options(${qiewer_test_target} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${qiewer_test_target} PRIVATE -UNDEBUG)
    endif()
    if(WIN32)
        target_compile_definitions(${qiewer_test_target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    endif()
endforeach()

# Single CMake authority for every executable that CTest may launch. Release
# packaging depends on this aggregate so adding a test cannot silently leave
# its executable unbuilt and turn into a misleading CTest "Not Run" result.
set(QIEWER_RELEASE_VALIDATION_TARGET_CANDIDATES
    ${QIEWER_CPP_TEST_TARGETS}
    QiewerRawCoreTests
    QiewerRawCudaDriverTests
    QiewerThumbnailBadgeTests
    QiewerThumbnail
    QiewerShellDropHost
    QiewerCmykThumbnail
    QiewerAiPreviewHost
    QiewerMediaWorker
    QiewerModelPreviewHost
    QiewerModelWorker
    QiewerRestoreWorker
    QiewerMediaWorkerTests
    QiewerRestoreWorkerTests
    QiewerThumbnailRegistrationProbe
    QiewerThumbnailProviderProbe
    QiewerFormatConversionShellHostTests
    QiewerPdfWorker
    QiewerRecipeSaveRuntimeTests
    QiewerRecycleNativeProbe
    QiewerOcrTests
    QiewerPreviewPbrTests
    QiewerModelWorkerTests
    QiewerModelWorkerHostCrashTests
    QiewerModelWorkerSoakTests
    QiewerModelOptimizeTests
    QiewerPsdQuickEditTests
    QiewerPsdBackendBoundaryTests
    QiewerAiElementEditTests
    QiewerAiRetainedSceneTests
    QiewerPdfWorkerSmokeTests
    QiewerPdfWorkerFacadeTests)
set(QIEWER_RELEASE_VALIDATION_TARGETS)
foreach(qiewer_validation_target IN LISTS QIEWER_RELEASE_VALIDATION_TARGET_CANDIDATES)
    if(TARGET ${qiewer_validation_target})
        list(APPEND QIEWER_RELEASE_VALIDATION_TARGETS ${qiewer_validation_target})
    endif()
endforeach()
if(WIN32 AND BUILD_TESTING AND QIEWER_ENABLE_TEST_HOOKS)
    add_executable(QiewerProductionTestHooksTests tools/tests/test_production_test_hooks.cpp)
    target_compile_features(QiewerProductionTestHooksTests PRIVATE cxx_std_17)
    target_include_directories(QiewerProductionTestHooksTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerProductionTestHooksTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    if(MSVC)
        target_compile_options(QiewerProductionTestHooksTests PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerProductionTestHooksTests COMMAND QiewerProductionTestHooksTests)
    list(APPEND QIEWER_RELEASE_VALIDATION_TARGETS QiewerProductionTestHooksTests)
    add_executable(QiewerDiagnosticsRetentionTests tools/tests/test_diagnostics_retention.cpp src/diagnostics.cpp)
    target_compile_features(QiewerDiagnosticsRetentionTests PRIVATE cxx_std_17)
    target_include_directories(QiewerDiagnosticsRetentionTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerDiagnosticsRetentionTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(QiewerDiagnosticsRetentionTests PRIVATE shell32 ole32)
    if(MSVC)
        target_compile_options(QiewerDiagnosticsRetentionTests PRIVATE /W4 /WX /permissive- /utf-8)
    endif()
    add_test(NAME QiewerDiagnosticsRetentionTests COMMAND QiewerDiagnosticsRetentionTests)
    list(APPEND QIEWER_RELEASE_VALIDATION_TARGETS QiewerDiagnosticsRetentionTests)
endif()
add_custom_target(QiewerReleaseValidationTargets
    DEPENDS ${QIEWER_RELEASE_VALIDATION_TARGETS})

if(BUILD_TESTING AND Python3_Interpreter_FOUND)
    add_test(NAME QiewerReleaseValidationTargetCoverageContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_release_validation_target_coverage.py)

    add_test(NAME QiewerPr07QiewerDocumentContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pr07_qiewer_document_contract.py)

    add_test(NAME QiewerPr08DocumentCoreContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pr08_document_core_contract.py)

    add_test(NAME QiewerSequenceEditSessionOwnershipContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_sequence_edit_session_ownership_contract.py)
    add_test(NAME QiewerModularizationV3Phase7PrefetchSchedulerContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_modularization_v3_phase7_prefetch_scheduler_contract.py)
    add_test(NAME QiewerPackSourceContentContract
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pack_source_content_contract.py)
endif()
