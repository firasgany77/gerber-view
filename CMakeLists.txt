cmake_minimum_required(VERSION 3.16)
project(GerberView VERSION 1.5.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(GERBERVIEW_BUILD_TESTS "Build the test executable" ON)
option(GERBERVIEW_STATIC_RUNTIME "Link the MSVC runtime statically (single .exe, no VC++ redistributable)" ON)

if(MSVC AND GERBERVIEW_STATIC_RUNTIME)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  cmake_policy(SET CMP0091 NEW)
endif()

# ---- platform independent core: parsers, renderer, UI logic ----
add_library(gvcore STATIC
  src/util/strutil.h
  src/util/fileio.cpp src/util/fileio.h
  src/util/png.cpp src/util/png.h
  src/util/zip.cpp src/util/zip.h
  src/util/json.cpp src/util/json.h
  src/gerber/geom.cpp src/gerber/geom.h
  src/gerber/layer.cpp src/gerber/layer.h
  src/gerber/macro.cpp src/gerber/macro.h
  src/gerber/gerber.cpp
  src/gerber/excellon.cpp
  src/gerber/detect.cpp
  src/render/raster.cpp src/render/raster.h
  src/render/render.cpp src/render/render.h
  src/app/app.h
  src/app/app.cpp
  src/app/panels.cpp
  src/app/commands.cpp
  src/app/events.cpp
  src/app/hit.cpp
  src/app/load.cpp
  src/app/diff.cpp
  src/app/pairing.cpp
  src/app/layermap.cpp
  src/app/designlabel.cpp
  src/app/diffexport.cpp
  src/app/settings.cpp
  src/app/text.cpp src/app/text.h
  src/app/fonts_data.cpp src/app/fonts_data.h
)
target_include_directories(gvcore PUBLIC src third_party)
find_package(Threads REQUIRED)
target_link_libraries(gvcore PUBLIC Threads::Threads)

if(MSVC)
  target_compile_options(gvcore PUBLIC /W4 /utf-8 /permissive- /Zc:__cplusplus /MP)
  target_compile_definitions(gvcore PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
else()
  target_compile_options(gvcore PRIVATE -Wall -Wextra)
endif()
if(WIN32)
  target_compile_definitions(gvcore PUBLIC NOMINMAX UNICODE _UNICODE)
endif()

# ---- Windows application ----
if(WIN32)
  # icon, version info and manifest (DPI awareness, visual styles) come from the .rc file
  add_executable(GerberView WIN32
    src/win/main_win32.cpp
    res/gerberview.rc
  )
  set_source_files_properties(res/gerberview.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/icon.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/app.manifest")
  target_include_directories(GerberView PRIVATE res)  # lets rc.exe find icon.ico / app.manifest
  target_compile_definitions(GerberView PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(GerberView PRIVATE gvcore user32 gdi32 comdlg32 shell32 ole32 uuid)
  if(MSVC)
    target_link_options(GerberView PRIVATE /MANIFEST:NO)
  elseif(MINGW)
    target_link_options(GerberView PRIVATE -municode -static)
  endif()
  set_target_properties(GerberView PROPERTIES OUTPUT_NAME "GerberView")
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
    set_target_properties(GerberView PROPERTIES OUTPUT_NAME "GerberView-arm64")
  endif()
endif()

# ---- headless tools (any platform) ----
add_executable(gvrender tools/gvtest.cpp)
target_link_libraries(gvrender PRIVATE gvcore)

if(GERBERVIEW_BUILD_TESTS)
  enable_testing()
  add_executable(gerberview_tests tests/tests.cpp)
  target_link_libraries(gerberview_tests PRIVATE gvcore)
  add_test(NAME all COMMAND gerberview_tests)
endif()
