cmake_minimum_required(VERSION 3.20)
project(RGBoris LANGUAGES C CXX RC)  # C: two files of OpenRGB

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(RGBoris WIN32
  src/main.cpp
  src/elevation.cpp
  src/util.cpp
  src/runner.cpp
  src/screen_mirror.cpp
  src/devices/plugin_driver.cpp
  res/app.rc
  res/app.manifest
)

unset(CMAKE_NINJA_FORCE_RESPONSE_FILE CACHE)
add_subdirectory(cmake/openrgb)  # OpenRGB, as a library

target_include_directories(RGBoris PRIVATE src third_party/webview2)
target_compile_definitions(RGBoris PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00)
target_compile_options(RGBoris PRIVATE /utf-8 /W3 /permissive- /EHsc)
target_link_options(RGBoris PRIVATE /MANIFESTUAC:NO)
# OpenRGB's detectors register themselves from static objects nothing else refers to: keep every one of them.
target_link_options(RGBoris PRIVATE "/WHOLEARCHIVE:$<TARGET_FILE:openrgb_core>")
target_link_libraries(RGBoris PRIVATE
  ${CMAKE_SOURCE_DIR}/third_party/webview2/WebView2LoaderStatic.lib
  openrgb_core
  d3d11 dxgi hid setupapi windowscodecs crypt32 shlwapi dwmapi msimg32 winmm secur32 version advapi32 ole32 oleaut32 taskschd shell32 user32 gdi32)

# Runtime files next to the exe.
add_custom_command(TARGET RGBoris POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/ui $<TARGET_FILE_DIR:RGBoris>/ui
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/maps $<TARGET_FILE_DIR:RGBoris>/maps
  COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/presets $<TARGET_FILE_DIR:RGBoris>/presets
  COMMAND ${CMAKE_COMMAND} -E copy ${OPENRGB_RUNTIME} $<TARGET_FILE_DIR:RGBoris>
)

# The installer. build.ps1 packs the release folder (and PawnIO's setup) into rgboris_payload.lzms with
# rgboris_pack, then builds RGBorisSetup, which carries that payload as a resource.
add_executable(rgboris_pack setup/pack.cpp)
target_compile_definitions(rgboris_pack PRIVATE UNICODE _UNICODE)
target_compile_options(rgboris_pack PRIVATE /utf-8 /EHsc)
target_link_libraries(rgboris_pack PRIVATE cabinet)

set(RGBORIS_ICON ${CMAKE_SOURCE_DIR}/res/app.ico)
configure_file(setup/setup.rc.in ${CMAKE_BINARY_DIR}/setup.rc @ONLY)
add_executable(RGBorisSetup WIN32 EXCLUDE_FROM_ALL setup/setup.cpp ${CMAKE_BINARY_DIR}/setup.rc setup/setup.manifest)
set_source_files_properties(${CMAKE_BINARY_DIR}/setup.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/rgboris_payload.lzms)
target_compile_definitions(RGBorisSetup PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
target_compile_options(RGBorisSetup PRIVATE /utf-8 /W3 /permissive- /EHsc)
target_link_options(RGBorisSetup PRIVATE /MANIFESTUAC:NO)
target_link_libraries(RGBorisSetup PRIVATE cabinet comctl32 shell32 ole32 advapi32 version user32)
