cmake_minimum_required(VERSION 3.24)

project(Cratesift
    VERSION 1.0.0
    DESCRIPTION "Cratesift - lightweight VST3 sample manager with DAW sync and fast offline index"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(CRATESIFT_BUILD_PLUGIN "Build the VST3 plugin bundle" ON)
option(CRATESIFT_BUILD_TESTS "Build core tests and benchmarks" ON)
option(CRATESIFT_ENABLE_LTO "Enable interprocedural optimization in Release" ON)

include(cmake/CompilerWarnings.cmake)
include(cmake/Dependencies.cmake)

add_subdirectory(core)

if(CRATESIFT_BUILD_PLUGIN)
    add_subdirectory(ui)
    add_subdirectory(plugin_vst3)
endif()

if(CRATESIFT_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
