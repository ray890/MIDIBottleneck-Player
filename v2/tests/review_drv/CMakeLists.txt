# review_drv_tests: tests of faults found in the review of the MIDI device "MIDIBottleneck Synth" and the KDMAPI bridge.
# Standalone project: no sound, nothing installed or registered; the driver DLL is only loaded by its path, from this build folder.
#   cmake -S v2/tests/review_drv -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32)
#   cmake --build <build folder> --config Release -- -m:2
# Run: review_drv_tests.exe [part of a test's name] [--other <the same program built for the other bit size>]
#      exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_drv_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(MBSYNTH_BRIDGE_DIR "${MB_ROOT}/synths/kdmapi-bridge")
include("${MBSYNTH_BRIDGE_DIR}/bridge.cmake")   # the bridge and the driver
add_library(review_drv_loader SHARED loader_dll.cpp)
add_executable(review_drv_tests review_drv_tests.cpp "${MB_ROOT}/synths/win-synth/src/ring_host.cpp")
target_include_directories(review_drv_tests PRIVATE "${MB_ROOT}/synths/win-synth/src" "${MBSYNTH_BRIDGE_DIR}")
target_link_libraries(review_drv_tests PRIVATE winmm advapi32)
add_dependencies(review_drv_tests mbsynth-winmm-driver mbsynth-bridge review_drv_loader)
