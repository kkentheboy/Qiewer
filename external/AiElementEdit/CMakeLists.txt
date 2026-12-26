cmake_minimum_required(VERSION 3.20)

add_library(QiewerAiElementEdit STATIC
    ../../src/diagnostics.cpp
    ../../src/file_commit_transaction.cpp
    ../../src/file_identity.cpp
    ../../src/path_utils.cpp
    ../../src/performance_metrics.cpp
    ../../src/embedded_preview_decode.cpp
    ../../src/ipc/pdf_worker_client_win.cpp
    ../../src/pdf_document_worker_proxy.cpp
    ../../src/pdf_text_search_worker_proxy.cpp
    src/ai_document_source.cpp
    src/ai_native_pdf_bridge.cpp
    src/ai_pdfium_runtime.cpp
    src/ai_element_document.cpp
    src/ai_neutral_normalizer.cpp
    src/ai_neutral_document_adapter.cpp
    src/ai_neutral_shadow.cpp
    src/ai_retained_scene.cpp
    src/ai_retained_renderer.cpp
    src/ai_element_worker.cpp
    src/ai_element_edit_window.cpp
)

set_source_files_properties(src/ai_element_document.cpp PROPERTIES COMPILE_DEFINITIONS QIEWER_AI_ELEMENT_DOCUMENT_LEGACY_IMPL=1)
set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/pdf_document.cpp" DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY COMPILE_DEFINITIONS
    PdfDocumentSession=PdfDocumentSessionInProcess IsPdfDocumentPath=IsPdfDocumentPathInProcess
    LoadPdfDocumentDescriptor=LoadPdfDocumentDescriptorInProcess RenderPdfPagePreview=RenderPdfPagePreviewInProcess
    RenderPdfPagePreviewBatch=RenderPdfPagePreviewBatchInProcess RenderPdfPagePng=RenderPdfPagePngInProcess RenderPdfPagesPng=RenderPdfPagesPngInProcess)
set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/pdf_text_search.cpp" DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY COMPILE_DEFINITIONS
    ExtractPdfTextPages=ExtractPdfTextPagesInProcess SearchPdfTextLayer=SearchPdfTextLayerInProcess CheckPdfHasTextLayer=CheckPdfHasTextLayerInProcess)

target_compile_features(QiewerAiElementEdit PRIVATE cxx_std_20)
target_include_directories(QiewerAiElementEdit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/src")
target_compile_definitions(QiewerAiElementEdit PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
if(MSVC)
    set_property(TARGET QiewerAiElementEdit PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAiElementEdit PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()
target_link_libraries(QiewerAiElementEdit PUBLIC windowscodecs comctl32 comdlg32 shell32 shlwapi ole32 user32 gdi32 msimg32 advapi32 d2d1 dwrite dwmapi)
if(TARGET QiewerHslColorPickerObj)
    target_link_libraries(QiewerAiElementEdit PUBLIC QiewerHslColorPickerObj)
else()
    target_sources(QiewerAiElementEdit PRIVATE ../../src/ui/hsl_color_picker_popup.cpp)
endif()

if(WIN32)
    add_executable(QiewerPdfWorker ../../tools/pdf_backend_worker.cpp ../../src/pdf_document.cpp ../../src/pdf_text_search.cpp src/ai_pdfium_runtime.cpp ../../src/diagnostics.cpp
        ../../src/file_commit_transaction.cpp ../../src/file_identity.cpp ../../src/path_utils.cpp)
    target_compile_features(QiewerPdfWorker PRIVATE cxx_std_20)
    target_include_directories(QiewerPdfWorker PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerPdfWorker PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    if(QIEWER_ENABLE_TEST_HOOKS)
        target_compile_definitions(QiewerPdfWorker PRIVATE QIEWER_PDF_WORKER_TEST_HOOKS=1)
    endif()
    target_link_libraries(QiewerPdfWorker PRIVATE windowscodecs shell32 shlwapi ole32 shcore windowsapp runtimeobject advapi32)
    set_target_properties(QiewerPdfWorker PROPERTIES OUTPUT_NAME "QiewerPdfWorker" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}" RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}")
    if(MSVC)
        set_property(TARGET QiewerPdfWorker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerPdfWorker PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
    endif()
    set(QIEWER_PR13_PDFIUM_RUNTIME "${CMAKE_SOURCE_DIR}/_deps/pdfium/bin/pdfium.dll")
    if(EXISTS "${QIEWER_PR13_PDFIUM_RUNTIME}")
        add_custom_command(TARGET QiewerPdfWorker POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${QIEWER_PR13_PDFIUM_RUNTIME}" "${CMAKE_BINARY_DIR}/pdfium.dll" COMMENT "QiewerPdfWorker: staging PDFium runtime for existing text extraction")
    endif()
    add_dependencies(QiewerAiElementEdit QiewerPdfWorker)

    add_executable(QiewerPdfWorkerSmokeTests ../../tools/pdf_worker_smoke_test.cpp ../../src/ipc/pdf_worker_client_win.cpp ../../src/pdf_document.cpp ../../src/pdf_text_search.cpp src/ai_pdfium_runtime.cpp ../../src/diagnostics.cpp
        ../../src/file_commit_transaction.cpp ../../src/file_identity.cpp ../../src/path_utils.cpp)
    target_compile_features(QiewerPdfWorkerSmokeTests PRIVATE cxx_std_20)
    target_include_directories(QiewerPdfWorkerSmokeTests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerPdfWorkerSmokeTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerPdfWorkerSmokeTests PRIVATE windowscodecs shell32 shlwapi ole32 shcore windowsapp runtimeobject advapi32)
    set_target_properties(QiewerPdfWorkerSmokeTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}" RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}")
    if(MSVC)
        set_property(TARGET QiewerPdfWorkerSmokeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerPdfWorkerSmokeTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
    endif()
    add_dependencies(QiewerPdfWorkerSmokeTests QiewerPdfWorker)
    add_test(NAME QiewerPdfWorkerSmokeTests COMMAND QiewerPdfWorkerSmokeTests)
    set_tests_properties(QiewerPdfWorkerSmokeTests PROPERTIES RESOURCE_LOCK "pdf_worker")

    add_executable(QiewerPdfWorkerFacadeTests ../../tools/pdf_worker_facade_test.cpp ../../tools/pdf_document_inprocess_wrapper.cpp ../../tools/pdf_text_inprocess_wrapper.cpp ../../src/pdf_async_runtime.cpp ../../src/ui_async_gate.cpp ../../src/file_identity.cpp ../../src/path_utils.cpp)
    target_compile_features(QiewerPdfWorkerFacadeTests PRIVATE cxx_std_20)
    target_include_directories(QiewerPdfWorkerFacadeTests PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(QiewerPdfWorkerFacadeTests PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_link_libraries(QiewerPdfWorkerFacadeTests PRIVATE QiewerAiElementEdit windowscodecs shell32 shlwapi ole32 shcore windowsapp runtimeobject)
    set_target_properties(QiewerPdfWorkerFacadeTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}" RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}")
    # The facade's in-process backend is intentionally compiled through narrow
    # wrapper translation units. Keep the included implementation as an
    # explicit source dependency so backend edits rebuild the wrapper even when
    # generated dependency metadata is stale.
    set_property(SOURCE "${CMAKE_SOURCE_DIR}/tools/pdf_document_inprocess_wrapper.cpp"
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/src/pdf_document.cpp")
    set_property(SOURCE "${CMAKE_SOURCE_DIR}/tools/pdf_text_inprocess_wrapper.cpp"
        APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/src/pdf_text_search.cpp")
    if(MSVC)
        set_property(TARGET QiewerPdfWorkerFacadeTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_options(QiewerPdfWorkerFacadeTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
    endif()
    add_dependencies(QiewerPdfWorkerFacadeTests QiewerPdfWorker)
    add_test(NAME QiewerPdfWorkerFacadeTests COMMAND QiewerPdfWorkerFacadeTests)
    set_tests_properties(QiewerPdfWorkerFacadeTests PROPERTIES TIMEOUT 180 RESOURCE_LOCK "pdf_worker" RUN_SERIAL TRUE)
endif()

add_executable(QiewerAiElementEditTests tests/core_selftest.cpp)
target_link_libraries(QiewerAiElementEditTests PRIVATE QiewerAiElementEdit)
target_compile_features(QiewerAiElementEditTests PRIVATE cxx_std_20)
target_compile_definitions(QiewerAiElementEditTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    set_property(TARGET QiewerAiElementEditTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAiElementEditTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()
add_test(NAME QiewerAiElementEditTests COMMAND QiewerAiElementEditTests --core)
set_tests_properties(QiewerAiElementEditTests PROPERTIES RUN_SERIAL TRUE)
add_test(NAME QiewerAiElementEditGuiTests COMMAND QiewerAiElementEditTests --gui)
set_tests_properties(QiewerAiElementEditGuiTests PROPERTIES
    RUN_SERIAL TRUE
    LABELS "gui-interactive;ai-gui")
if(EXISTS "${QIEWER_PR13_PDFIUM_RUNTIME}")
    add_custom_command(TARGET QiewerAiElementEditTests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${QIEWER_PR13_PDFIUM_RUNTIME}" "$<TARGET_FILE_DIR:QiewerAiElementEditTests>/pdfium.dll"
        COMMENT "QiewerAiElementEditTests: staging existing PDFium runtime for production export regressions")
endif()

add_executable(QiewerAiRetainedSceneTests tests/retained_scene_selftest.cpp src/ai_retained_scene.cpp)
target_compile_features(QiewerAiRetainedSceneTests PRIVATE cxx_std_20)
target_include_directories(QiewerAiRetainedSceneTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerAiRetainedSceneTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAiRetainedSceneTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()
add_test(NAME QiewerAiRetainedSceneTests COMMAND QiewerAiRetainedSceneTests)

if(DEFINED QIEWER_ZSTD_RUNTIME AND EXISTS "${QIEWER_ZSTD_RUNTIME}")
    add_custom_command(TARGET QiewerAiElementEditTests POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${QIEWER_ZSTD_RUNTIME}" "$<TARGET_FILE_DIR:QiewerAiElementEditTests>/libzstd.dll" COMMENT "QiewerAiElementEditTests: staging Zstandard runtime")
endif()
