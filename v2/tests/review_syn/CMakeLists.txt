# tests of faults in the Player's KDMAPI output. Standalone; the provider is made up, no DLL is loaded.
#   cmake -S v2/tests/review_syn -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32)
#   -DREVIEW_PLATFORM=<another platform/win32 folder> tests an earlier version of the code
# Run: <build folder>/Release/kdmapi_gives_back_test.exe       exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_syn LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(REVIEW_PLATFORM "${MB_ROOT}/platform/win32" CACHE PATH "the code under test")
if(NOT EXISTS "${REVIEW_PLATFORM}/kdmapi_midi_output.cpp")
  message(FATAL_ERROR "no kdmapi_midi_output.cpp in ${REVIEW_PLATFORM}")
endif()
add_executable(kdmapi_gives_back_test kdmapi_gives_back_test.cpp "${REVIEW_PLATFORM}/kdmapi_midi_output.cpp" "${REVIEW_PLATFORM}/winmm_midi_output.cpp"
  "${REVIEW_PLATFORM}/midi_driver_discovery.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp"
  "${MB_ROOT}/core/src/output/midi_output.cpp" "${MB_ROOT}/core/src/output/sysex_assembler.cpp")
target_include_directories(kdmapi_gives_back_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include" "${MB_ROOT}")
target_compile_definitions(kdmapi_gives_back_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(kdmapi_gives_back_test PRIVATE winmm advapi32 version psapi user32 shell32)
# The Synth app's About window and soundfont list, with the real program (how to run: at the top of the source).
add_executable(synth_app_about_test synth_app_about_test.cpp)
target_compile_definitions(synth_app_about_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(synth_app_about_test PRIVATE user32)
# The name of a file Windows deletes at the next restart (32-bit Synth on 64-bit Windows; nothing is written).
add_executable(restart_name_test restart_name_test.cpp "${MB_ROOT}/synths/win-synth/src/system_install.cpp" "${MB_ROOT}/synths/win-synth/src/bridge_copy.cpp")
target_include_directories(restart_name_test PRIVATE "${MB_ROOT}/synths/win-synth/src" "${MB_ROOT}/synths/kdmapi-bridge")
target_compile_definitions(restart_name_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(restart_name_test PRIVATE advapi32 shell32 ole32 setupapi uuid user32)
# The keyboard in the Synth app's About and "Advanced..." windows, with the real program (how to run: at the top of the source).
add_executable(synth_app_keys_test synth_app_keys_test.cpp)
target_compile_definitions(synth_app_keys_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(synth_app_keys_test PRIVATE user32)
