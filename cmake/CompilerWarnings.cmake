# Shared compiler settings for Cratesift.

function(cratesift_configure_target target)
    target_compile_features(${target} PUBLIC cxx_std_20)

    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus /bigobj)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
            -Wno-deprecated-declarations
        )
        target_compile_definitions(${target} PRIVATE NOMINMAX)
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE)
        # The FFT and stretch code benefit significantly from optimisation even in Debug.
        target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:-O3>)
    endif()

    if(CRATESIFT_ENABLE_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT MINGW)
        include(CheckIPOSupported)
        check_ipo_supported(RESULT _ipo_ok OUTPUT _ipo_out LANGUAGES CXX)
        if(_ipo_ok)
            set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        endif()
    endif()
endfunction()
