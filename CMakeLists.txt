cmake_minimum_required(VERSION 3.24)
# The version is set only in src/Win32/version.h.
file(STRINGS src/Win32/version.h WPLAYER_VERSION_LINES REGEX "^#define WPLAYER_VERSION_(MAJOR|MINOR|PATCH) +[0-9]+")
string(REGEX REPLACE ".*MAJOR +([0-9]+).*MINOR +([0-9]+).*PATCH +([0-9]+).*" "\\1.\\2.\\3" WPLAYER_VERSION "${WPLAYER_VERSION_LINES}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/Win32/version.h)
project(WPlayer VERSION ${WPLAYER_VERSION} LANGUAGES CXX RC)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "WPlayer requires 64-bit Windows (x64 or ARM64).")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# tag.dll is built once with the release static CRT, and TagLib's headers
# instantiate STL containers on both sides of the DLL boundary, so Debug
# builds keep the same CRT and iterator layout and only drop optimization.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

set(WPLAYER_NATIVE "${CMAKE_CURRENT_SOURCE_DIR}/native" CACHE PATH "TagLib from get-dependencies.ps1")
set(WPLAYER_TAGLIB "${WPLAYER_NATIVE}/taglib")
if(NOT EXISTS "${WPLAYER_TAGLIB}/include/taglib/fileref.h" OR NOT EXISTS "${WPLAYER_TAGLIB}/bin/tag.dll")
  message(FATAL_ERROR "Native dependencies are missing. Run get-dependencies.ps1 first.")
endif()

# The data model, file formats, tag editing, online lookups and the audio
# engine; shared by the application and the tests.
add_library(wplayer_core STATIC
  src/Win32/util.cpp
  src/Win32/json.cpp
  src/Win32/formatprobe.cpp
  src/Win32/models.cpp
  src/Win32/playbackorder.cpp
  src/Win32/lyrics.cpp
  src/Win32/importer.cpp
  src/Win32/tags.cpp
  src/Win32/artwork.cpp
  src/Win32/editor.cpp
  src/Win32/online.cpp
  src/Win32/winsap.cpp
  src/WPlayer.Native/Player.cpp
)
target_include_directories(wplayer_core PUBLIC src/Win32)
target_include_directories(wplayer_core SYSTEM PUBLIC "${WPLAYER_TAGLIB}/include")
target_compile_definitions(wplayer_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_link_libraries(wplayer_core PUBLIC "${WPLAYER_TAGLIB}/lib/tag.lib"
  mfplat mfreadwrite mfuuid ole32 oleaut32 propsys avrt winhttp windowscodecs shlwapi shell32 bcrypt icu)

# The user interface.
add_library(wplayer_ui STATIC
  src/Win32/async.cpp
  src/Win32/playback.cpp
  src/Win32/theme.cpp
  src/Win32/graphics.cpp
  src/Win32/panel.cpp
  src/Win32/menubar.cpp
  src/Win32/filetable.cpp
  src/Win32/mainpanels.cpp
  src/Win32/dialogs.cpp
  src/Win32/mainwindow.cpp
  src/Win32/mainediting.cpp
  src/Win32/about.cpp
  src/Win32/helpwindow.cpp
)
target_link_libraries(wplayer_ui PUBLIC wplayer_core comctl32 comdlg32 shell32 dwmapi uxtheme d2d1 dwrite wtsapi32 advapi32)

configure_file(src/Win32/app.manifest.in "${CMAKE_CURRENT_BINARY_DIR}/resources/app.manifest" @ONLY)
add_executable(wplayer WIN32 src/Win32/main.cpp src/Win32/app.rc)
target_include_directories(wplayer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/resources")
target_link_libraries(wplayer PRIVATE wplayer_ui)
# The manifest is embedded by app.rc; keep the linker from adding a second one.
target_link_options(wplayer PRIVATE /MANIFEST:NO)
add_custom_command(TARGET wplayer POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${WPLAYER_TAGLIB}/bin/tag.dll" "$<TARGET_FILE_DIR:wplayer>")

include(CTest)
if(BUILD_TESTING)
  add_executable(wplayer_tests tests/Native/tests.cpp)
  target_link_libraries(wplayer_tests PRIVATE wplayer_core)
  target_compile_definitions(wplayer_tests PRIVATE "WPLAYER_SOURCE_DIR=L\"${CMAKE_CURRENT_SOURCE_DIR}\"")
  add_custom_command(TARGET wplayer_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${WPLAYER_TAGLIB}/bin/tag.dll" "$<TARGET_FILE_DIR:wplayer_tests>")
  add_test(NAME native_unit_tests COMMAND wplayer_tests)

  # The engine's own decode-ahead tests include Player.cpp directly.
  add_executable(wplayer_engine_tests src/WPlayer.Native/PlayerTests.cpp)
  target_compile_definitions(wplayer_engine_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
  target_link_libraries(wplayer_engine_tests PRIVATE mfplat mfreadwrite mfuuid ole32 propsys avrt)
  add_test(NAME engine_tests COMMAND wplayer_engine_tests)
endif()

if(MSVC)
  set(WPLAYER_TARGETS wplayer_core wplayer_ui wplayer)
  if(BUILD_TESTING)
    list(APPEND WPLAYER_TARGETS wplayer_tests wplayer_engine_tests)
  endif()
  foreach(target ${WPLAYER_TARGETS})
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc /MP)
    target_link_options(${target} PRIVATE /WX)
  endforeach()
endif()
