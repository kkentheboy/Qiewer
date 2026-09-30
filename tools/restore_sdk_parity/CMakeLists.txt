cmake_minimum_required(VERSION 3.20)
project(QiewerRestoreSdkParity LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(OpenCV 4.13 REQUIRED COMPONENTS core imgproc imgcodecs photo objdetect)

add_executable(QiewerRestoreSdkParity
    restore_sdk_auto_parity.cpp
    ../../src/auto_optimize.cpp
    ../../src/auto_optimize_restore_adapter.cpp
    ../../src/restore_engine.cpp
    ../../src/thread_pool.cpp
)
target_include_directories(QiewerRestoreSdkParity PRIVATE
    ../../src
    ../../third_party/restore_sdk
)
target_compile_definitions(QiewerRestoreSdkParity PRIVATE
    FASTICC_HAVE_OPENCV=1
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
target_link_libraries(QiewerRestoreSdkParity PRIVATE ${OpenCV_LIBS})
if(MSVC)
    target_compile_options(QiewerRestoreSdkParity PRIVATE /W4 /WX /permissive- /utf-8)
endif()
