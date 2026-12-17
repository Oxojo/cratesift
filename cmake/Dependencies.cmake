# Dependency resolution for Cratesift.
#
# All dependencies are fetched with FetchContent. For offline/CI builds every
# dependency can be redirected with the standard CMake cache variable
# FETCHCONTENT_SOURCE_DIR_<UPPERCASE_NAME>=<local path>.

include(FetchContent)

set(FETCHCONTENT_QUIET OFF)

# ---------------------------------------------------------------------------
# VST3 SDK 3.8.1 (MIT)
# ---------------------------------------------------------------------------
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_MODULE_INFO OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)

FetchContent_Declare(vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG v3.8.1_build_84
    GIT_SHALLOW TRUE
    GIT_SUBMODULES base cmake pluginterfaces public.sdk
    GIT_SUBMODULES_RECURSE TRUE
    GIT_PROGRESS TRUE
)
FetchContent_MakeAvailable(vst3sdk)

# The SDK unconditionally defines the validator target; exclude it from the
# default build (it is a MinGW/console-subsystem mismatch on some toolchains).
foreach(_sdk_extra_target validator audiohost editorhost inspectorapp moduleinfotool)
    if(TARGET ${_sdk_extra_target})
        set_target_properties(${_sdk_extra_target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endforeach()
if(MINGW AND TARGET validator)
    set_target_properties(validator PROPERTIES WIN32_EXECUTABLE FALSE)
    target_link_options(validator PRIVATE -mconsole -municode)
endif()

# MinGW has _aligned_malloc in <malloc.h>, but the SDK's alignedalloc.h only
# checks _MSC_VER. Patch the source idempotently for GCC/Clang on Windows.
if(WIN32 AND NOT MSVC)
    set(_aligned_alloc_h "${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/utility/alignedalloc.h")
    if(EXISTS "${_aligned_alloc_h}")
        file(READ "${_aligned_alloc_h}" _aligned_src)
        string(REPLACE "#ifdef _MSC_VER\n#include <malloc.h>\n#endif"
                       "#if defined(_MSC_VER) || defined(_WIN32)\n#include <malloc.h>\n#endif"
                       _aligned_src "${_aligned_src}")
        string(REPLACE "#elif defined(_MSC_VER)\n\tdata = _aligned_malloc"
                       "#elif defined(_MSC_VER) || defined(_WIN32)\n\tdata = _aligned_malloc"
                       _aligned_src "${_aligned_src}")
        string(REPLACE "#if defined(_MSC_VER)\n\t\t_aligned_free"
                       "#if defined(_MSC_VER) || defined(_WIN32)\n\t\t_aligned_free"
                       _aligned_src "${_aligned_src}")
        file(WRITE "${_aligned_alloc_h}" "${_aligned_src}")
    endif()
endif()

# ---------------------------------------------------------------------------
# Dear ImGui (MIT)
# ---------------------------------------------------------------------------
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG 8dde375683cea5269785c31aa8f9e506f4ecce1d
    GIT_SHALLOW TRUE
    GIT_PROGRESS TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
    ${imgui_SOURCE_DIR}/misc/cpp
)
if(WIN32)
    target_sources(imgui PRIVATE
        ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    )
    target_compile_definitions(imgui PUBLIC IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
    target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi user32 gdi32)
endif()
if(APPLE)
    target_sources(imgui PRIVATE
        ${imgui_SOURCE_DIR}/backends/imgui_impl_osx.mm
        ${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm
    )
    target_link_libraries(imgui PUBLIC "-framework Cocoa" "-framework Metal" "-framework QuartzCore")
endif()

# ---------------------------------------------------------------------------
# dr_libs (Public Domain / MIT) + stb_vorbis
# ---------------------------------------------------------------------------
FetchContent_Declare(dr_libs
    GIT_REPOSITORY https://github.com/mackron/dr_libs.git
    GIT_TAG dfbebc36e7a17a0f9511798c1bd77d96f0e74413
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(dr_libs)

FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 21866938dc8288aec83f31bb02e655a0d3847cd7
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(stb)

add_library(stb_vorbis STATIC ${stb_SOURCE_DIR}/stb_vorbis.c)
target_include_directories(stb_vorbis PUBLIC ${stb_SOURCE_DIR})
if(MSVC)
    target_compile_options(stb_vorbis PRIVATE /w)
else()
    target_compile_options(stb_vorbis PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# Signalsmith Stretch + Linear (MIT, header-only)
# ---------------------------------------------------------------------------
FetchContent_Declare(signalsmith-linear
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
    GIT_TAG 0.6.6
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(signalsmith-linear)

FetchContent_Declare(signalsmith-stretch
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG 88061fd4eda56a2353c5d65c74aa3f4ccf76f9da
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(signalsmith-stretch)

# ---------------------------------------------------------------------------
# PFFFT (BSD-like / FFTPACK license) - modern maintained fork
# ---------------------------------------------------------------------------
set(PFFFT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PFFFT_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(PFFFT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(INSTALL_PFFFT OFF CACHE BOOL "" FORCE)
set(INSTALL_PFDSP OFF CACHE BOOL "" FORCE)
set(INSTALL_PFFASTCONV OFF CACHE BOOL "" FORCE)
set(PFFFT_USE_TYPE_DOUBLE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(pffft
    GIT_REPOSITORY https://github.com/marton78/pffft.git
    GIT_TAG 993f43fe6d7ed46e1d4055fee1725fccab3918f3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(pffft)

# ---------------------------------------------------------------------------
# xxHash (BSD-2-Clause)
# ---------------------------------------------------------------------------
FetchContent_Declare(xxhash
    GIT_REPOSITORY https://github.com/Cyan4973/xxHash.git
    GIT_TAG 2ec67caeb18ec15ae60c0853174331089acddfc0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(xxhash)

add_library(xxhash STATIC ${xxhash_SOURCE_DIR}/xxhash.c)
target_include_directories(xxhash PUBLIC ${xxhash_SOURCE_DIR})
target_compile_definitions(xxhash PRIVATE XXH_STATIC_LINKING_ONLY XXH_IMPLEMENTATION)

# ---------------------------------------------------------------------------
# moodycamel::ReaderWriterQueue (Simplified BSD, header-only)
# ---------------------------------------------------------------------------
FetchContent_Declare(readerwriterqueue
    GIT_REPOSITORY https://github.com/cameron314/readerwriterqueue.git
    GIT_TAG 07abad57d6dfb95926f29498318d566161603278
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(readerwriterqueue)

# ---------------------------------------------------------------------------
# SQLite3 amalgamation (Public Domain) - vendored for deterministic builds
# ---------------------------------------------------------------------------
add_library(sqlite3 STATIC ${CMAKE_SOURCE_DIR}/third_party/sqlite/sqlite3.c)
target_include_directories(sqlite3 PUBLIC ${CMAKE_SOURCE_DIR}/third_party/sqlite)
target_compile_definitions(sqlite3 PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_ENABLE_FTS5
    SQLITE_ENABLE_COLUMN_METADATA
    SQLITE_DQS=0
)
if(NOT MSVC)
    target_compile_options(sqlite3 PRIVATE -w)
endif()

# Convenience aggregate for header-only helpers used by core.
add_library(cratesift_thirdparty INTERFACE)
target_include_directories(cratesift_thirdparty INTERFACE
    ${dr_libs_SOURCE_DIR}
    ${stb_SOURCE_DIR}
    ${signalsmith-stretch_SOURCE_DIR}/include
    ${signalsmith-linear_SOURCE_DIR}/include
    ${xxhash_SOURCE_DIR}
    ${readerwriterqueue_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/third_party/onnxruntime/include
)
