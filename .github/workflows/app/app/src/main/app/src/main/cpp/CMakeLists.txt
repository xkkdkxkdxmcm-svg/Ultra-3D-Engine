cmake_minimum_required(VERSION 3.22.1)
project("ultra3d")

add_library(native_app_glue STATIC
    ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)

target_include_directories(native_app_glue PUBLIC
    ${ANDROID_NDK}/sources/android/native_app_glue)

add_library(ultra3d SHARED
    engine_main.cpp)

target_link_libraries(ultra3d
    android
    native_app_glue
    EGL
    GLESv3
    log)
    
