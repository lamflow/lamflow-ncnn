cmake_minimum_required(VERSION 3.22)
project(lamflow_yolov8_jni LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT DEFINED LAMFLOW_ANDROID_SDK_DIR OR NOT EXISTS "${LAMFLOW_ANDROID_SDK_DIR}/lib/cmake/lamflow/lamflowConfig.cmake")
    message(FATAL_ERROR "LAMFLOW_ANDROID_SDK_DIR must point to an extracted LamFlow Android SDK")
endif()
if(NOT DEFINED NCNN_ANDROID_DIR OR NOT EXISTS "${NCNN_ANDROID_DIR}/lib/cmake/ncnn/ncnnConfig.cmake")
    message(FATAL_ERROR "NCNN_ANDROID_DIR must point to an extracted NCNN Android Vulkan arm64-v8a SDK")
endif()
if(NOT DEFINED LAMFLOW_NCNN_SRC_DIR OR NOT EXISTS "${LAMFLOW_NCNN_SRC_DIR}/ncnn_infer.hpp")
    message(FATAL_ERROR "LAMFLOW_NCNN_SRC_DIR must point to lamflow-ncnn/src containing ncnn_infer.hpp")
endif()

list(APPEND CMAKE_FIND_ROOT_PATH
    "${LAMFLOW_ANDROID_SDK_DIR}"
    "${NCNN_ANDROID_DIR}"
)

find_package(lamflow REQUIRED CONFIG
    PATHS "${LAMFLOW_ANDROID_SDK_DIR}/lib/cmake/lamflow"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)
find_package(ncnn REQUIRED CONFIG
    PATHS "${NCNN_ANDROID_DIR}/lib/cmake/ncnn"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)

# Prebuilt Android NCNN exports -fno-rtti/-fno-exceptions as INTERFACE_COMPILE_OPTIONS;
# strip them so C++17 lamflow::kernels and std::shared_mutex compile cleanly.
if(TARGET ncnn)
    get_target_property(_ncnn_opts ncnn INTERFACE_COMPILE_OPTIONS)
    if(_ncnn_opts)
        list(REMOVE_ITEM _ncnn_opts "-fno-rtti" "-fno-exceptions")
        set_target_properties(ncnn PROPERTIES INTERFACE_COMPILE_OPTIONS "${_ncnn_opts}")
    endif()
endif()

add_library(lamflow_yolov8_jni SHARED
    ndk_compat.cc
    yolo_kernels.cc
    yolo_engine.cc
    jni_bridge.cc
)

target_include_directories(lamflow_yolov8_jni PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${LAMFLOW_NCNN_SRC_DIR}"
)

target_compile_options(lamflow_yolov8_jni PRIVATE -O3 -Wall -Wextra)

target_link_libraries(lamflow_yolov8_jni PRIVATE
    lamflow::core
    lamflow::kernels
    ncnn
    log
    android
)
