# tests of faults in the code that talks to Windows MIDI devices. Standalone; every device is made up.
#   cmake -S v2/tests/review_plat -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32, or -T v141_xp)
#   -DREVIEW_PLATFORM=<another platform/win32 folder> tests an earlier version of the code
# Run: <build folder>/Release/driver_gives_back_test.exe       exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_plat LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(REVIEW_PLATFORM "${MB_ROOT}/platform/win32" CACHE PATH "the code under test")
if(NOT EXISTS "${REVIEW_PLATFORM}/winmm_midi_output.cpp")
  message(FATAL_ERROR "no winmm_midi_output.cpp in ${REVIEW_PLATFORM}")
endif()
add_executable(driver_gives_back_test driver_gives_back_test.cpp "${REVIEW_PLATFORM}/winmm_midi_output.cpp" "${REVIEW_PLATFORM}/winmm_direct_output.cpp"
  "${REVIEW_PLATFORM}/winmm_midi_input.cpp" "${REVIEW_PLATFORM}/midi_driver_discovery.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp"
  "${MB_ROOT}/core/src/output/midi_output.cpp" "${MB_ROOT}/core/src/output/sysex_assembler.cpp")
set_source_files_properties("${REVIEW_PLATFORM}/winmm_midi_output.cpp" PROPERTIES COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/fake_winmm.h")
target_include_directories(driver_gives_back_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include")
target_compile_definitions(driver_gives_back_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(driver_gives_back_test PRIVATE winmm advapi32 version psapi user32 shell32)

# The private Direct USB output (not in the XP build, whose toolset has no winusb library)
if(NOT CMAKE_VS_PLATFORM_TOOLSET MATCHES "_xp$")
  add_executable(usb_comes_back_test usb_comes_back_test.cpp "${REVIEW_PLATFORM}/winusb_midi_output.cpp" "${MB_ROOT}/core/src/output/usb_midi_packets.cpp"
    "${MB_ROOT}/core/src/output/midi_output.cpp" "${MB_ROOT}/core/src/output/sysex_assembler.cpp")
  set_source_files_properties("${REVIEW_PLATFORM}/winusb_midi_output.cpp" PROPERTIES COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/fake_winusb.h")
  target_include_directories(usb_comes_back_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include" "${CMAKE_CURRENT_LIST_DIR}")
  target_compile_definitions(usb_comes_back_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(usb_comes_back_test PRIVATE setupapi winusb ole32)
endif()

# one thread stops a driver while another asks for it (slow_driver.dll is a made-up driver)
add_library(slow_driver MODULE slow_driver.cpp slow_driver.def)
target_compile_definitions(slow_driver PRIVATE UNICODE _UNICODE)
add_executable(driver_stop_start_test driver_stop_start_test.cpp "${REVIEW_PLATFORM}/midi_driver_discovery.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp"
  "${MB_ROOT}/core/src/output/midi_output.cpp" "${MB_ROOT}/core/src/output/sysex_assembler.cpp")
target_include_directories(driver_stop_start_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include")
target_compile_definitions(driver_stop_start_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(driver_stop_start_test PRIVATE winmm advapi32 version psapi user32 shell32)

# a song goes on where it was when the PC fell asleep, on made-up Windows calls; -DREVIEW_SLEEP=ON
option(REVIEW_SLEEP "build sleep_during_song (compiles the whole core)" OFF)
if(REVIEW_SLEEP)
  file(GLOB_RECURSE CORE_SOURCES "${MB_ROOT}/core/src/*.cpp")
  add_executable(sleep_during_song sleep_during_song.cpp ${CORE_SOURCES} "${REVIEW_PLATFORM}/win32_timing.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp")
  target_include_directories(sleep_during_song PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include" "${MB_ROOT}/core/src")
  target_compile_definitions(sleep_during_song PRIVATE UNICODE _UNICODE NOMINMAX)
  target_compile_options(sleep_during_song PRIVATE /utf-8)
  set_source_files_properties("${REVIEW_PLATFORM}/win32_timing.cpp" PROPERTIES COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/fake_sleep.h")
  file(STRINGS "${REVIEW_PLATFORM}/win32_timing.h" AWAKE_LINES REGEX "awake_counter_now")
  if(AWAKE_LINES)
    target_compile_definitions(sleep_during_song PRIVATE HAS_AWAKE_COUNTER)
  endif()
  target_link_libraries(sleep_during_song PRIVATE winmm advapi32 version psapi user32 shell32)
  if(AWAKE_LINES)   # needs patches-1222/SLEEPSONG-kdmapi.patch to pass
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/plain_winmm.cpp" "#include \"winmm_midi_output.cpp\"\n")   # without fake_winmm.h
    add_executable(timed_after_sleep_test timed_after_sleep_test.cpp "${REVIEW_PLATFORM}/kdmapi_midi_output.cpp" "${REVIEW_PLATFORM}/win32_timing.cpp" "${REVIEW_PLATFORM}/win32_platform.cpp"
      "${CMAKE_CURRENT_BINARY_DIR}/plain_winmm.cpp" "${REVIEW_PLATFORM}/winmm_direct_output.cpp" "${REVIEW_PLATFORM}/midi_driver_discovery.cpp" ${CORE_SOURCES})
    target_include_directories(timed_after_sleep_test PRIVATE "${REVIEW_PLATFORM}" "${MB_ROOT}/core/include" "${MB_ROOT}/core/src")
    target_compile_definitions(timed_after_sleep_test PRIVATE UNICODE _UNICODE NOMINMAX)
    target_compile_options(timed_after_sleep_test PRIVATE /utf-8)
    target_link_libraries(timed_after_sleep_test PRIVATE winmm advapi32 version psapi user32 shell32)
  endif()
endif()
