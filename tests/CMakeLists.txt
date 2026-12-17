add_executable(cratesift_tests test_core.cpp)
target_link_libraries(cratesift_tests PRIVATE sm_core)
cratesift_configure_target(cratesift_tests)
add_test(NAME cratesift_tests COMMAND cratesift_tests)

add_executable(cratesift_bench bench_search.cpp)
target_link_libraries(cratesift_bench PRIVATE sm_core)
cratesift_configure_target(cratesift_bench)
add_test(NAME cratesift_bench COMMAND cratesift_bench)

if(WIN32 AND CRATESIFT_BUILD_PLUGIN)
    add_executable(cratesift_gui_test
        test_host_gui.cpp
        ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_win32.cpp
    )
    target_link_libraries(cratesift_gui_test PRIVATE sdk_hosting base pluginterfaces sm_core)
    target_include_directories(cratesift_gui_test PRIVATE ${vst3sdk_SOURCE_DIR})
    target_compile_definitions(cratesift_gui_test PRIVATE
        CRATESIFT_TEST_BUNDLE_DIR="${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3")
    if(MINGW)
        target_link_options(cratesift_gui_test PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
endif()
