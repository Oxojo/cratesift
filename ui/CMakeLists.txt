add_library(sm_ui STATIC
    theme.cpp
    waveform_widget.cpp
    app_view.cpp
)

if(WIN32)
    target_sources(sm_ui PRIVATE renderer_dx11.cpp)
elseif(APPLE)
    target_sources(sm_ui PRIVATE renderer_metal.mm)
    set_source_files_properties(renderer_metal.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(sm_ui PUBLIC "-framework Cocoa" "-framework Metal" "-framework MetalKit" "-framework QuartzCore")
else()
    target_sources(sm_ui PRIVATE renderer_null.cpp)
endif()

target_include_directories(sm_ui PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(sm_ui PUBLIC
    sm_core
    imgui
    cratesift_thirdparty
)
cratesift_configure_target(sm_ui)
