cmake_minimum_required(VERSION 3.24)
project(AuroraPlayer VERSION 0.2.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Aurora Player currently targets native Windows only.")
endif()

enable_testing()

set(AURORA_MPV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/libmpv")
set(AURORA_FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/ffmpeg")

add_library(AuroraCore STATIC
    src/utilities/string_utils.cpp
    src/utilities/string_utils.h
    src/utilities/error.cpp
    src/utilities/error.h
    src/utilities/logger.cpp
    src/utilities/logger.h
    src/utilities/media_tasks.cpp
    src/utilities/media_tasks.h
    src/plugins/profile_manager.cpp
    src/plugins/profile_manager.h
    src/plugins/plugin_manager.cpp
    src/plugins/plugin_manager.h
    src/settings/settings_store.cpp
    src/settings/settings_store.h
    src/media/media_source.cpp
    src/media/media_source.h
    src/media/media_info.h
    src/media/media_prober.cpp
    src/media/media_prober.h
    src/engine/playback_engine.h
    src/engine/playback_controller.cpp
    src/engine/playback_controller.h
    src/engine/mpv_playback_engine.cpp
    src/engine/mpv_playback_engine.h
    src/playlist/playlist_manager.cpp
    src/playlist/playlist_manager.h
    src/subtitles/subtitle_helper.cpp
    src/subtitles/subtitle_helper.h
    src/streaming/credential_store.cpp
    src/streaming/credential_store.h
    src/streaming/ytdlp_resolver.cpp
    src/streaming/ytdlp_resolver.h
    src/library/database.cpp
    src/library/database.h
    src/library/library_scanner.cpp
    src/library/library_scanner.h
    src/ui/theme.cpp
    src/ui/theme.h
    src/ui/liquid_glass.cpp
    src/ui/liquid_glass.h
    src/ui/studio_skeuo.cpp
    src/ui/studio_skeuo.h
    src/ui/dialogs.cpp
    src/ui/dialogs.h
    src/ui/audio_sub_dialogs.cpp
    src/ui/video_dialog.cpp
    src/ui/network_dialog.cpp
    src/ui/library_dialog.cpp
    src/ui/utilities_dialog.cpp
    src/ui/customization_dialog.cpp
    src/ui/preferences_dialog.cpp
    src/ui/brutal_menu.cpp
    src/ui/brutal_menu.h
    src/ui/speed_dialog.cpp
    src/ui/subtitle_popup.cpp
    src/windows/windows_integration.cpp
    src/windows/windows_integration.h
)

target_compile_features(AuroraCore PUBLIC cxx_std_20)
target_compile_definitions(AuroraCore PUBLIC
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    AURORA_VERSION_STRING=L"${PROJECT_VERSION}"
)
target_compile_options(AuroraCore PRIVATE /W4 /permissive- /utf-8)
target_include_directories(AuroraCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_include_directories(AuroraCore SYSTEM PUBLIC
    "${AURORA_MPV_ROOT}/include"
    "${AURORA_FFMPEG_ROOT}/include"
)
target_link_libraries(AuroraCore PUBLIC
    "${AURORA_MPV_ROOT}/lib/mpv.lib"
    "${AURORA_FFMPEG_ROOT}/lib/avcodec.lib"
    "${AURORA_FFMPEG_ROOT}/lib/avformat.lib"
    "${AURORA_FFMPEG_ROOT}/lib/avutil.lib"
    "${AURORA_FFMPEG_ROOT}/lib/swscale.lib"
    "${AURORA_FFMPEG_ROOT}/lib/swresample.lib"
    comctl32 comdlg32 shell32 shlwapi ole32 advapi32 winsqlite3 windowscodecs d3d11 dxgi dxguid winhttp msimg32 d2d1 dwrite dwmapi uxtheme
)

add_executable(AuroraPlayer WIN32
    src/app/main.cpp
    src/app/main_window.cpp
    src/app/main_window.h
    src/windows/aurora.rc
    src/windows/app.manifest
)
target_compile_options(AuroraPlayer PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(AuroraPlayer PRIVATE AuroraCore)
set_target_properties(AuroraPlayer PROPERTIES OUTPUT_NAME "AuroraPlayer")

add_executable(aurora_tests
    tests/unit/test_main.cpp
)
target_compile_options(aurora_tests PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(aurora_tests PRIVATE AURORA_SOURCE_DIR=L"${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(aurora_tests PRIVATE AuroraCore)

set(AURORA_MPV_RUNTIME_DLLS
    libmpv-2.dll
    avcodec-63.dll
    avdevice-63.dll
    avfilter-12.dll
    avformat-63.dll
    avutil-61.dll
    swresample-7.dll
    swscale-10.dll
)
foreach(runtime_dll IN LISTS AURORA_MPV_RUNTIME_DLLS)
    add_custom_command(TARGET AuroraPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AURORA_MPV_ROOT}/bin/${runtime_dll}"
            "$<TARGET_FILE_DIR:AuroraPlayer>/${runtime_dll}"
        VERBATIM
    )
endforeach()
foreach(ff_tool IN ITEMS ffmpeg.exe ffprobe.exe)
    add_custom_command(TARGET AuroraPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${AURORA_FFMPEG_ROOT}/bin/${ff_tool}"
            "$<TARGET_FILE_DIR:AuroraPlayer>/${ff_tool}"
        VERBATIM
    )
endforeach()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/external/yt-dlp/yt-dlp.exe")
    add_custom_command(TARGET AuroraPlayer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/external/yt-dlp/yt-dlp.exe"
            "$<TARGET_FILE_DIR:AuroraPlayer>/yt-dlp.exe"
        VERBATIM
    )
endif()

add_test(NAME aurora_core_tests COMMAND aurora_tests)
add_test(NAME aurora_streaming_tests
    COMMAND powershell -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/streaming/test_streaming.ps1"
        -Player "$<TARGET_FILE:AuroraPlayer>"
        -Ffmpeg "$<TARGET_FILE_DIR:AuroraPlayer>/ffmpeg.exe"
)
