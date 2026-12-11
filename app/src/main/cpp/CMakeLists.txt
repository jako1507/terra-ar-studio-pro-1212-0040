cmake_minimum_required(VERSION 3.22.1)
project(terra_ar_pro LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED ARCORE_LIBPATH)
    message(FATAL_ERROR "ARCORE_LIBPATH berilmagan")
endif()

add_library(arcore_sdk_c SHARED IMPORTED)
set_target_properties(arcore_sdk_c PROPERTIES
    IMPORTED_LOCATION ${ARCORE_LIBPATH}/${ANDROID_ABI}/libarcore_sdk_c.so)

add_library(terra_ar SHARED
    core/ThreadOrchestrator.cpp
    cv/NativeSlam.cpp
    ar/ArCoreEngine.cpp
    assets/ModelLoader.cpp
    renderer/PbrRenderer.cpp
    jni_bridge.cpp)

target_include_directories(terra_ar PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(terra_ar PRIVATE -O3 -Wall -frtti -fexceptions)

target_link_libraries(terra_ar
    arcore_sdk_c
    camera2ndk
    mediandk
    GLESv3
    EGL
    android
    log
    jnigraphics)
