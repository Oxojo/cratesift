add_library(sm_core STATIC
    common/paths.cpp
    common/settings.cpp
    index/database.cpp
    index/soa_builder.cpp
    index/mmap_store.cpp
    index/search_engine.cpp
    audio/decoder.cpp
    audio/preview_cache.cpp
    audio/playback_engine.cpp
    audio/offline_renderer.cpp
    analysis/stage1_meta.cpp
    analysis/stage2_dsp.cpp
    analysis/stage3_onnx.cpp
    analysis/worker_pool.cpp
    platform/file_watcher.cpp
    platform/native_dnd.cpp
    platform/file_dialog.cpp
)

target_include_directories(sm_core PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(sm_core PUBLIC
    cratesift_thirdparty
    sqlite3
    xxhash
    stb_vorbis
    PFFFT::PFFFT
    signalsmith-stretch
    readerwriterqueue
    ${CMAKE_DL_LIBS}
)

if(WIN32)
    target_link_libraries(sm_core PUBLIC ole32 oleaut32 uuid shell32 shlwapi)
endif()

if(APPLE)
    target_sources(sm_core PRIVATE platform/native_dnd_mac.mm)
    set_source_files_properties(platform/native_dnd_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(sm_core PUBLIC "-framework CoreServices" "-framework AppKit" "-framework Foundation")
endif()

cratesift_configure_target(sm_core)
