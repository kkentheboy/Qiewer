cmake_minimum_required(VERSION 3.20)

add_library(QiewerAiElementEdit STATIC
    ../../src/embedded_preview_decode.cpp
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

set_source_files_properties(src/ai_element_document.cpp PROPERTIES
    COMPILE_DEFINITIONS QIEWER_AI_ELEMENT_DOCUMENT_LEGACY_IMPL=1)

target_compile_features(QiewerAiElementEdit PRIVATE cxx_std_20)
target_include_directories(QiewerAiElementEdit PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(QiewerAiElementEdit PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

if(MSVC)
    set_property(TARGET QiewerAiElementEdit PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAiElementEdit PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()

target_link_libraries(QiewerAiElementEdit PUBLIC
    windowscodecs
    comctl32
    comdlg32
    shell32
    shlwapi
    ole32
    user32
    gdi32
    msimg32
)

add_executable(QiewerAiElementEditTests tests/core_selftest.cpp)
target_link_libraries(QiewerAiElementEditTests PRIVATE QiewerAiElementEdit)
target_compile_features(QiewerAiElementEditTests PRIVATE cxx_std_20)
if(MSVC)
    set_property(TARGET QiewerAiElementEditTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAiElementEditTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()
add_test(NAME QiewerAiElementEditTests COMMAND QiewerAiElementEditTests)

add_executable(QiewerAiRetainedSceneTests
    tests/retained_scene_selftest.cpp
    src/ai_retained_scene.cpp
)
target_compile_features(QiewerAiRetainedSceneTests PRIVATE cxx_std_20)
target_include_directories(QiewerAiRetainedSceneTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(MSVC)
    set_property(TARGET QiewerAiRetainedSceneTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(QiewerAiRetainedSceneTests PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus)
endif()
add_test(NAME QiewerAiRetainedSceneTests COMMAND QiewerAiRetainedSceneTests)

if(NOT Python3_EXECUTABLE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
endif()
add_test(NAME QiewerAiNeutralImportContract
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pr09_neutral_contract.py")
add_test(NAME QiewerAiRetainedRenderContract
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pr10_retained_contract.py")
if(DEFINED QIEWER_ZSTD_RUNTIME AND EXISTS "${QIEWER_ZSTD_RUNTIME}")
    add_custom_command(TARGET QiewerAiElementEditTests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${QIEWER_ZSTD_RUNTIME}" "$<TARGET_FILE_DIR:QiewerAiElementEditTests>/libzstd.dll"
        COMMENT "QiewerAiElementEditTests: staging Zstandard runtime")
endif()
