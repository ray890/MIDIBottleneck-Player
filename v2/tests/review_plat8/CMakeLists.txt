# small faults of the Windows timing, driver search and MIDI In code. Standalone; every device and driver is made up.
#   cmake -S v2/tests/review_plat8 -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32)
#   -DREVIEW_PLATFORM=<another platform/win32 folder> tests an earlier version of the code
# Run: <build folder>/Release/small_faults_test.exe <group>      exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_plat8 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(REVIEW_PLATFORM "${MB_ROOT}/platform/win32" CACHE PATH "the code under test")
if(NOT EXISTS "${REVIEW_PLATFORM}/win32_timing.cpp")
  message(FATAL_ERROR "no win32_timing.cpp in ${REVIEW_PLATFORM}")
endif()
add_library(plain_driver MODULE plain_driver.cpp)
add_executable(small_faults_test small_faults_test.cpp "${REVIEW_PLATFORM}/win32_timing.cpp" "${REVIEW_PLATFORM}/midi_driver_discovery.cpp"
  "${REVIEW_PLATFORM}/winmm_midi_input.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp")
set_source_files_properties("${REVIEW_PLATFORM}/midi_driver_discovery.cpp" PROPERTIES COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/fake_registry.h")
target_include_directories(small_faults_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include")
target_compile_definitions(small_faults_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(small_faults_test PRIVATE /utf-8)
target_link_libraries(small_faults_test PRIVATE winmm advapi32 version psapi user32 shell32)
