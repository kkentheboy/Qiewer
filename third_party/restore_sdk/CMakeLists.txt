cmake_minimum_required(VERSION 3.20)
project(RestoreCpp VERSION 0.2.7 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8)
endif()

# Product authority is the checked-in src/restore_engine.cpp. The historical V13
# compatibility semantics are materialized in that source and are no longer applied
# through build-time C++ text replacement.

find_package(OpenCV 4 REQUIRED COMPONENTS core imgproc imgcodecs photo objdetect)

# RestoreCpp 0.2.x uses xtensor only for NumPy-style array semantics.
# 0.26.0 is intentionally pinned because the project remains C++17.
set(RESTORE_XTENSOR_LOCAL_ROOT "" CACHE PATH "Optional local xtensor source root")
set(RESTORE_XTL_LOCAL_ROOT "" CACHE PATH "Optional local xtl source root")
set(RESTORE_XTENSOR_INCLUDE_DIR "")
set(RESTORE_XTL_INCLUDE_DIR "")

if(RESTORE_XTL_LOCAL_ROOT AND EXISTS "${RESTORE_XTL_LOCAL_ROOT}/CMakeLists.txt")
    add_subdirectory("${RESTORE_XTL_LOCAL_ROOT}" "${CMAKE_BINARY_DIR}/_deps/xtl-local" EXCLUDE_FROM_ALL)
    if(EXISTS "${RESTORE_XTL_LOCAL_ROOT}/include/xtl")
        set(RESTORE_XTL_INCLUDE_DIR "${RESTORE_XTL_LOCAL_ROOT}/include")
    endif()
endif()
if(RESTORE_XTENSOR_LOCAL_ROOT AND EXISTS "${RESTORE_XTENSOR_LOCAL_ROOT}/CMakeLists.txt")
    add_subdirectory("${RESTORE_XTENSOR_LOCAL_ROOT}" "${CMAKE_BINARY_DIR}/_deps/xtensor-local" EXCLUDE_FROM_ALL)
    if(EXISTS "${RESTORE_XTENSOR_LOCAL_ROOT}/include/xtensor/containers/xadapt.hpp")
        set(RESTORE_XTENSOR_INCLUDE_DIR "${RESTORE_XTENSOR_LOCAL_ROOT}/include")
    endif()
else()
    find_package(xtensor 0.26 CONFIG QUIET)
    if(NOT TARGET xtensor AND NOT TARGET xtensor::xtensor)
        include(FetchContent)
        if(NOT TARGET xtl AND NOT TARGET xtl::xtl)
            FetchContent_Declare(
                xtl
                URL https://github.com/xtensor-stack/xtl/archive/refs/tags/0.8.0.zip
                DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            )
            FetchContent_MakeAvailable(xtl)
        endif()
        FetchContent_Declare(
            xtensor
            URL https://github.com/xtensor-stack/xtensor/archive/refs/tags/0.26.0.zip
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(xtensor)
    endif()
endif()

# Header-only dependencies must have explicit include roots available to the
# native targets. Do not rely only on transitive target propagation: some
# xtensor/xtl source-package configurations create build targets whose include
# usage requirements are not visible to an NMake consumer target.
if(NOT RESTORE_XTENSOR_INCLUDE_DIR AND DEFINED xtensor_SOURCE_DIR
   AND EXISTS "${xtensor_SOURCE_DIR}/include/xtensor/containers/xadapt.hpp")
    set(RESTORE_XTENSOR_INCLUDE_DIR "${xtensor_SOURCE_DIR}/include")
endif()
if(NOT RESTORE_XTL_INCLUDE_DIR AND DEFINED xtl_SOURCE_DIR
   AND EXISTS "${xtl_SOURCE_DIR}/include/xtl")
    set(RESTORE_XTL_INCLUDE_DIR "${xtl_SOURCE_DIR}/include")
endif()

# FetchContent's *_SOURCE_DIR variables are not guaranteed to escape every
# nested source-package scope. Its default physical layout is stable, so use it
# as a second explicit source-tree probe. This is required on GitHub-hosted
# NMake builds where xtensor's transitive include usage was not propagated.
if(NOT RESTORE_XTENSOR_INCLUDE_DIR
   AND EXISTS "${CMAKE_BINARY_DIR}/_deps/xtensor-src/include/xtensor/containers/xadapt.hpp")
    set(RESTORE_XTENSOR_INCLUDE_DIR "${CMAKE_BINARY_DIR}/_deps/xtensor-src/include")
endif()
if(NOT RESTORE_XTL_INCLUDE_DIR
   AND EXISTS "${CMAKE_BINARY_DIR}/_deps/xtl-src/include/xtl")
    set(RESTORE_XTL_INCLUDE_DIR "${CMAKE_BINARY_DIR}/_deps/xtl-src/include")
endif()

if(TARGET xtensor::xtensor)
    set(RESTORE_XTENSOR_TARGET xtensor::xtensor)
elseif(TARGET xtensor)
    set(RESTORE_XTENSOR_TARGET xtensor)
else()
    message(FATAL_ERROR "xtensor 0.26.x was not found or prepared")
endif()

if(NOT RESTORE_XTENSOR_INCLUDE_DIR)
    message(FATAL_ERROR "xtensor was prepared but its include root could not be resolved")
endif()
if(NOT RESTORE_XTL_INCLUDE_DIR)
    message(FATAL_ERROR "xtl was prepared but its include root could not be resolved")
endif()

add_library(restore_core STATIC
    src/restore_engine.cpp
    src/source_proxy_v13.cpp
    src/hardware_policy.cpp
    src/repair_plan_analyzer.cpp
    src/restore_pipeline.cpp
    src/restore_skin_v13.cpp
    src/numpy_compat.cpp
    src/parity_checkpoint.cpp
    src/v2/array_ops.cpp
    src/v2/analysis_math.cpp
    src/v2/tone_math.cpp
    src/v2/color_math.cpp
    src/v2/severe_math.cpp
    src/v2/normal_guard_math.cpp
)
target_include_directories(restore_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(RESTORE_XTENSOR_INCLUDE_DIR)
    target_include_directories(restore_core SYSTEM PUBLIC "${RESTORE_XTENSOR_INCLUDE_DIR}")
    message(STATUS "RestoreCpp xtensor include: ${RESTORE_XTENSOR_INCLUDE_DIR}")
endif()
if(RESTORE_XTL_INCLUDE_DIR)
    target_include_directories(restore_core SYSTEM PUBLIC "${RESTORE_XTL_INCLUDE_DIR}")
    message(STATUS "RestoreCpp xtl include: ${RESTORE_XTL_INCLUDE_DIR}")
endif()
target_link_libraries(restore_core PUBLIC ${OpenCV_LIBS} ${RESTORE_XTENSOR_TARGET})
# Python cv2 exposes all-caps LAB names while OpenCV C++ spells Lab/Lab.
# Keep the direct-port source vocabulary while mapping only the API token names.
target_compile_definitions(restore_core PUBLIC
    COLOR_RGB2LAB=COLOR_RGB2Lab
    COLOR_LAB2RGB=COLOR_Lab2RGB
)

# Stable public C ABI. Public consumers include only include/restore_sdk.h; OpenCV and
# the C++ production pipeline remain implementation details behind this target.
add_library(restore_sdk STATIC src/restore_sdk.cpp)
target_include_directories(restore_sdk
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(restore_sdk PRIVATE restore_core)
target_compile_definitions(restore_sdk PRIVATE RESTORE_SDK_IMPLEMENTATION=1)

if(WIN32)
    # Loadable C ABI adapter. It contains the same restore_sdk.cpp implementation and links
    # the same Restore Core; only the transport/binary boundary differs from the static SDK.
    add_library(restore_sdk_shared SHARED src/restore_sdk.cpp)
    target_include_directories(restore_sdk_shared
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_link_libraries(restore_sdk_shared PRIVATE restore_core)
    target_compile_definitions(restore_sdk_shared PRIVATE RESTORE_SDK_SHARED=1 RESTORE_SDK_IMPLEMENTATION=1)
    set_target_properties(restore_sdk_shared PROPERTIES OUTPUT_NAME restore_sdk)

    # Out-of-process adapter: named pipe for control, named shared memory for image payloads.
    add_executable(RestoreCppWorker src/restore_worker.cpp)
    target_include_directories(RestoreCppWorker PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(RestoreCppWorker PRIVATE restore_sdk)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(restore_numpy_compat_tests tests/numpy_compat_tests.cpp src/numpy_compat.cpp)
    target_include_directories(restore_numpy_compat_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_test(NAME restore_numpy_compat_tests COMMAND restore_numpy_compat_tests)

    add_executable(restore_source_proxy_v13_tests tests/source_proxy_v13_tests.cpp src/source_proxy_v13.cpp src/numpy_compat.cpp)
    target_include_directories(restore_source_proxy_v13_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(restore_source_proxy_v13_tests PRIVATE ${OpenCV_LIBS})
    add_test(NAME restore_source_proxy_v13_tests COMMAND restore_source_proxy_v13_tests)

    add_executable(restore_v2_array_ops_tests tests/v2_array_ops_tests.cpp)
    target_link_libraries(restore_v2_array_ops_tests PRIVATE restore_core)
    add_test(NAME restore_v2_array_ops_tests COMMAND restore_v2_array_ops_tests)

    add_executable(restore_v2_tone_math_tests tests/v2_tone_math_tests.cpp)
    target_link_libraries(restore_v2_tone_math_tests PRIVATE restore_core)
    add_test(NAME restore_v2_tone_math_tests COMMAND restore_v2_tone_math_tests)

    add_executable(restore_v2_color_math_tests tests/v2_color_math_tests.cpp)
    target_link_libraries(restore_v2_color_math_tests PRIVATE restore_core)
    add_test(NAME restore_v2_color_math_tests COMMAND restore_v2_color_math_tests)

    add_executable(restore_v2_severe_math_tests tests/v2_severe_math_tests.cpp)
    target_link_libraries(restore_v2_severe_math_tests PRIVATE restore_core)
    add_test(NAME restore_v2_severe_math_tests COMMAND restore_v2_severe_math_tests)

    add_executable(restore_v2_normal_guard_math_tests tests/v2_normal_guard_math_tests.cpp)
    target_link_libraries(restore_v2_normal_guard_math_tests PRIVATE restore_core)
    add_test(NAME restore_v2_normal_guard_math_tests COMMAND restore_v2_normal_guard_math_tests)

    add_executable(restore_sdk_abi_tests tests/restore_sdk_abi_tests.cpp)
    target_include_directories(restore_sdk_abi_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_link_libraries(restore_sdk_abi_tests PRIVATE restore_sdk restore_core)
    target_compile_definitions(restore_sdk_abi_tests PRIVATE
        RESTORE_TEST_CASCADE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/resources/haarcascades"
    )
    add_test(NAME restore_sdk_abi_tests COMMAND restore_sdk_abi_tests)

    add_executable(restore_sdk_lifecycle_tests tests/restore_sdk_lifecycle_tests.cpp)
    target_include_directories(restore_sdk_lifecycle_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(restore_sdk_lifecycle_tests PRIVATE restore_sdk)
    target_compile_definitions(restore_sdk_lifecycle_tests PRIVATE
        RESTORE_TEST_CASCADE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/resources/haarcascades"
    )
    add_test(NAME restore_sdk_lifecycle_tests COMMAND restore_sdk_lifecycle_tests)

    add_executable(restore_sdk_resource_tests tests/restore_sdk_resource_tests.cpp)
    target_include_directories(restore_sdk_resource_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )
    target_link_libraries(restore_sdk_resource_tests PRIVATE restore_sdk restore_core)
    target_compile_definitions(restore_sdk_resource_tests PRIVATE
        RESTORE_TEST_CASCADE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/resources/haarcascades"
        RESTORE_TEST_SKIN_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stage3_skin_v4_active_face.png"
    )
    add_test(NAME restore_sdk_resource_tests COMMAND restore_sdk_resource_tests)
endif()

if(WIN32)
    add_executable(RestoreCppCli src/main.cpp)
    target_link_libraries(RestoreCppCli PRIVATE restore_core)

    add_executable(RestoreCppGui WIN32 src/gui_main.cpp)
    target_link_libraries(RestoreCppGui PRIVATE restore_core comctl32 shell32 user32 gdi32)

    # Python V13 resolves these through cv2.data.haarcascades. Keep the same two
    # OpenCV runtime resources beside both native executables so face-authorized
    # Skin V4 cannot silently collapse to generic-only behavior.
    foreach(_target RestoreCppCli RestoreCppGui RestoreCppWorker)
        add_custom_command(TARGET ${_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${_target}>/haarcascades"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/haarcascades/haarcascade_frontalface_alt2.xml"
                "$<TARGET_FILE_DIR:${_target}>/haarcascades/haarcascade_frontalface_alt2.xml"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/haarcascades/haarcascade_eye.xml"
                "$<TARGET_FILE_DIR:${_target}>/haarcascades/haarcascade_eye.xml")
    endforeach()

    if(BUILD_TESTING)
        add_executable(restore_cross_entry_parity_tests tests/restore_cross_entry_parity_tests.cpp)
        target_include_directories(restore_cross_entry_parity_tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )
        target_link_libraries(restore_cross_entry_parity_tests PRIVATE restore_sdk restore_core)
        target_compile_definitions(restore_cross_entry_parity_tests PRIVATE
            RESTORE_TEST_CASCADE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/resources/haarcascades"
            RESTORE_TEST_PARITY_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stage1_normal_global_cast.png"
            RESTORE_TEST_SDK_DLL="$<TARGET_FILE:restore_sdk_shared>"
            RESTORE_TEST_WORKER_EXE="$<TARGET_FILE:RestoreCppWorker>"
            RESTORE_TEST_CLI_EXE="$<TARGET_FILE:RestoreCppCli>"
        )
        add_dependencies(restore_cross_entry_parity_tests restore_sdk_shared RestoreCppWorker RestoreCppCli)
        add_test(NAME restore_cross_entry_parity_tests COMMAND restore_cross_entry_parity_tests)
    endif()
else()
    message(STATUS "RestoreCpp CLI/GUI entry points are Windows-only; restore_core is still configured.")
endif()
