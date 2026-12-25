# review_win_tests: tests of faults found in the review of the Windows parts. Standalone project: no sound, no MIDI device
# opened, nothing installed or registered; the MIDI driver DLL is only loaded by its path, from this project's own build folder.
#   cmake -S v2/tests/review_win -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32)
#   cmake --build <build folder> --config Release -- -m:3
# Run: <build folder>/Release/review_win_tests.exe       exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_win_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(MBSYNTH_BRIDGE_DIR "${MB_ROOT}/synths/kdmapi-bridge")
include("${MB_ROOT}/synths/winmm-driver/driver.cmake")
add_executable(review_win_tests review_win_tests.cpp "${MB_ROOT}/synths/win-synth/src/ring_host.cpp"
  "${MB_ROOT}/platform/win32/winmm_midi_input.cpp")
target_include_directories(review_win_tests PRIVATE "${MB_ROOT}/platform/win32" "${MB_ROOT}/core/include" "${MB_ROOT}/synths/win-synth/src" "${MBSYNTH_BRIDGE_DIR}")
target_link_libraries(review_win_tests PRIVATE winmm advapi32)
add_dependencies(review_win_tests mbsynth-winmm-driver)
