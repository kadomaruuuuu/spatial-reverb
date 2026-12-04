cmake_minimum_required(VERSION 3.25)

# The state and the presets write doubles with std::to_chars, which Apple's
# libc++ offers from macOS 13.3.
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.3" CACHE STRING "Minimum macOS version")
endif()

project(SpatialReverb
    VERSION 0.1.0
    DESCRIPTION "Physically based spatial reverb plugin"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SPATIAL_BUILD_PLUGIN "Build the JUCE plugin and its tests (downloads JUCE)" ON)
option(SPATIAL_BUILD_TESTS "Build the test executables" ON)
option(SPATIAL_WARNINGS_AS_ERRORS "Treat compiler warnings in project code as errors" OFF)
set(SPATIAL_SANITIZER "" CACHE STRING
    "Sanitizers: \"address;undefined\" or \"thread\" (whole build), or \"realtime\" (Clang, test executables only)")

if(DEFINED ENV{SPATIAL_DOWNLOAD_CACHE} AND NOT "$ENV{SPATIAL_DOWNLOAD_CACHE}" STREQUAL "")
    set(_spatial_default_download_cache "$ENV{SPATIAL_DOWNLOAD_CACHE}")
else()
    set(_spatial_default_download_cache "${PROJECT_SOURCE_DIR}/.cache/downloads")
endif()
set(SPATIAL_DOWNLOAD_CACHE "${_spatial_default_download_cache}" CACHE PATH
    "Folder that keeps downloaded dependency archives between builds")

if(MSVC)
    # The sources are UTF-8 (Japanese texts and comments), and the test files
    # hold more sections than an object file allows by default.
    add_compile_options(/utf-8 /bigobj)
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(SpatialSanitizers)
include(SpatialWarnings)
include(SpatialDependencies)
include(SpatialHrtf)

add_subdirectory(core)
add_subdirectory(hrtf)
add_subdirectory(cli)

if(SPATIAL_BUILD_PLUGIN)
    add_subdirectory(plugin)
endif()

if(SPATIAL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
