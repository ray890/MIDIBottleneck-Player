# window_drawing: the timeline and the statistics of two versions of controls.cpp, drawn step by step and compared pixel for pixel.
#   cmake -S v2/tests/window_drawing -B <folder> -G "Visual Studio 17 2022" -A x64 -DPLAYER_BUILD=<build folder of v2, same kind> -DOLD_CONTROLS=<older controls.cpp>
#   cmake --build <folder> --config Release -- -m:2
# Hidden desktop (v2/tools/visual/run-hidden.ps1), in <folder>/Release:
#   drawing_new record <song.mid> <figures file>              plays the song into a recording output and keeps every update's figures
#   drawing_new compare <figures file> <drawing_old.exe> [fault]   0 = every picture the same, 1 = a difference, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(window_drawing LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(W "${MB_ROOT}/frontends/win32")
if(NOT EXISTS "${OLD_CONTROLS}" OR NOT EXISTS "${PLAYER_BUILD}/Release/midibn_core.lib")
  message(FATAL_ERROR "give -DOLD_CONTROLS and -DPLAYER_BUILD")
endif()
foreach(kind old new)
  set(controls "${W}/controls.cpp")
  if(kind STREQUAL old)
    set(controls "${OLD_CONTROLS}")
  endif()
  add_executable(drawing_${kind} drawing_test.cpp "${controls}" "${W}/controls_input.cpp" "${W}/ui_common.cpp")
  target_include_directories(drawing_${kind} PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${W}" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(drawing_${kind} PRIVATE UNICODE _UNICODE NOMINMAX)
  target_compile_options(drawing_${kind} PRIVATE /utf-8 /EHsc /permissive- /W4)
  set_source_files_properties("${controls}" "${W}/ui_common.cpp" PROPERTIES COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/probe.h")
  target_link_libraries(drawing_${kind} PRIVATE "${PLAYER_BUILD}/Release/midibn_platform_win32.lib" "${PLAYER_BUILD}/Release/midibn_core.lib"
    winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 oleacc setupapi psapi version)
endforeach()
