# a KDMAPI provider stays loaded once its stream has started, also in a very long folder. The provider is made up.
#   cmake -S v2/tests/review_plat4 -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32)
#   -DREVIEW_PLATFORM=<another platform/win32 folder> tests an earlier version of the code
# Run: <build folder>/Release/provider_stays_test.exe       exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_plat4 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(REVIEW_PLATFORM "${MB_ROOT}/platform/win32" CACHE PATH "the code under test")
if(NOT EXISTS "${REVIEW_PLATFORM}/kdmapi_midi_output.cpp")
  message(FATAL_ERROR "no kdmapi_midi_output.cpp in ${REVIEW_PLATFORM}")
endif()
add_library(made_up_provider SHARED made_up_provider.cpp made_up_provider.def)
add_executable(provider_stays_test provider_stays_test.cpp "${REVIEW_PLATFORM}/kdmapi_midi_output.cpp" "${REVIEW_PLATFORM}/winmm_midi_output.cpp"
  "${REVIEW_PLATFORM}/midi_driver_discovery.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp" "${REVIEW_PLATFORM}/win32_timing.cpp"
  "${MB_ROOT}/core/src/output/midi_output.cpp" "${MB_ROOT}/core/src/output/sysex_assembler.cpp")
target_include_directories(provider_stays_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include" "${MB_ROOT}")
target_compile_definitions(provider_stays_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(provider_stays_test PRIVATE winmm advapi32 version psapi user32 shell32)
add_dependencies(provider_stays_test made_up_provider)
