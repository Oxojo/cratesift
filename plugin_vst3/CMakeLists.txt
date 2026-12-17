set(CRATESIFT_PLUGIN_SOURCES
    factory.cpp
    processor.cpp
    preview_service.cpp
    controller.cpp
    plug_view.cpp
)

# VST3 SDK provides the DLL entry point (InitDll/ExitDll/DllMain) on Windows.
if(WIN32)
    list(APPEND CRATESIFT_PLUGIN_SOURCES
        ${vst3sdk_SOURCE_DIR}/public.sdk/source/main/dllmain.cpp
    )
endif()

add_library(cratesift MODULE ${CRATESIFT_PLUGIN_SOURCES})
set_target_properties(cratesift PROPERTIES
    OUTPUT_NAME "cratesift"
    PREFIX ""
    SUFFIX ".vst3"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
if(WIN32)
    set_target_properties(cratesift PROPERTIES PREFIX "" SUFFIX ".vst3")
endif()
if(APPLE)
    set_target_properties(cratesift PROPERTIES BUNDLE TRUE MACOSX_BUNDLE TRUE)
endif()

target_include_directories(cratesift PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/plugin_vst3
)
target_link_libraries(cratesift PRIVATE
    sm_core
    sm_ui
    imgui
    sdk
    base
    pluginterfaces
    cratesift_thirdparty
)
cratesift_configure_target(cratesift)

if(MINGW)
    target_link_options(cratesift PRIVATE -static-libgcc -static-libstdc++ -static)
endif()

# Assemble a standards-compliant VST3 bundle under <build>/VST3/Cratesift.vst3.
if(WIN32)
    set(CRATESIFT_BUNDLE_DIR "${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3/Contents/x86_64-win")
elseif(APPLE)
    set(CRATESIFT_BUNDLE_DIR "${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3/Contents/MacOS")
else()
    set(CRATESIFT_BUNDLE_DIR "${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3/Contents/x86_64-linux")
endif()

add_custom_command(TARGET cratesift POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CRATESIFT_BUNDLE_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:cratesift>" "${CRATESIFT_BUNDLE_DIR}/cratesift.vst3"
    COMMENT "Assembling VST3 bundle at ${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3"
)

set(CRATESIFT_ONNX_RUNTIME "" CACHE FILEPATH "Optional path to onnxruntime.dll/dylib to bundle")
if(WIN32 AND NOT "${CRATESIFT_ONNX_RUNTIME}" STREQUAL "" AND EXISTS "${CRATESIFT_ONNX_RUNTIME}")
    add_custom_command(TARGET cratesift POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CRATESIFT_ONNX_RUNTIME}" "${CRATESIFT_BUNDLE_DIR}/onnxruntime.dll"
    )
endif()

if(APPLE)
    set(CRATESIFT_BUNDLE_PLIST "${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3/Contents/Info.plist")
    add_custom_command(TARGET cratesift POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/VST3/Cratesift.vst3/Contents/Resources"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_SOURCE_DIR}/plugin_vst3/Info.plist" "${CRATESIFT_BUNDLE_PLIST}"
    )
endif()
