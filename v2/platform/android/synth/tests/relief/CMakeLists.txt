# the test of the overload relief ("Keep up under heavy load"), Windows x64, x86 and Linux. A project of its own that takes the
# whole v2 project in, so the synth is built exactly as in the player:
#   cmake -S v2/platform/android/synth/tests/relief -B <folder> [-A x64 | -A Win32]; cmake --build <folder> --target midibn-relief-tests
cmake_minimum_required(VERSION 3.20)
project(midibn_relief_tests LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
get_filename_component(RV2 "${CMAKE_CURRENT_LIST_DIR}/../../../../.." ABSOLUTE)
add_subdirectory("${RV2}" v2 EXCLUDE_FROM_ALL)
add_executable(midibn-relief-tests relief_tests.cpp relief_voices.c)
set(RDEFS UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=2 MIDIBN_SV_MULTI_RATE MAX_SYNTH_VOICES=65535 _16_BIT_SAMPLES _FILTER_ENABLED
  DLS_SYNTHESIZER _REVERB_ENABLED MIDIBN_SV_MONO_PATH)   # as the library itself, so the voice structures match
set_source_files_properties(relief_voices.c PROPERTIES COMPILE_DEFINITIONS "${RDEFS}")
if(WIN32)
  target_link_libraries(midibn-relief-tests PRIVATE midibn_synth_sonivox_win)
  target_compile_definitions(midibn-relief-tests PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
  target_compile_options(midibn-relief-tests PRIVATE /utf-8)
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(RSV "${CMAKE_BINARY_DIR}/sonivox-win64")   # the 64-bit copy made by win-integrated/sonivox.cmake
  else()
    set(RSV "${RV2}/android/third_party/sonivox")
  endif()
  set_source_files_properties(relief_voices.c PROPERTIES COMPILE_OPTIONS "/FI${RV2}/synths/win-integrated/shim/c_compat.h;/w"
    INCLUDE_DIRECTORIES "${RSV}/host_src;${RSV}/lib_src;${RSV}/stubs;${RV2}/synths/win-integrated/shim")
else()
  set(RSV "${RV2}/android/third_party/sonivox")
  target_link_libraries(midibn-relief-tests PRIVATE midibn_synth_sonivox_linux)
  set_source_files_properties(relief_voices.c PROPERTIES COMPILE_OPTIONS "-w" INCLUDE_DIRECTORIES "${RSV}/host_src;${RSV}/lib_src;${RSV}/stubs")
endif()

# the synth closed and opened again, and the counts of a long play: the same build, another program
add_executable(midibn-restart-tests restart_tests.cpp relief_voices.c)
foreach(p LINK_LIBRARIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
  get_target_property(v midibn-relief-tests ${p})
  if(v)
    set_target_properties(midibn-restart-tests PROPERTIES ${p} "${v}")
  endif()
endforeach()

# what the synth plays, as checksums, to compare two versions of its code (compare_sound.js)
add_executable(midibn-sound-compare sound_compare.cpp relief_voices.c)
foreach(p LINK_LIBRARIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
  get_target_property(v midibn-relief-tests ${p})
  if(v)
    set_target_properties(midibn-sound-compare PROPERTIES ${p} "${v}")
  endif()
endforeach()

# loops and recordings at the edges of a soundfont, compared with the same tone away from the edge
add_executable(midibn-loop-edge-tests loop_edge_tests.cpp)
foreach(p LINK_LIBRARIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
  get_target_property(v midibn-relief-tests ${p})
  if(v)
    set_target_properties(midibn-loop-edge-tests PROPERTIES ${p} "${v}")
  endif()
endforeach()

# the automatic voice limit while messages are held back ("Keep each audio block on time"), on a made-up clock
add_executable(midibn-held-back-tests held_back_tests.cpp relief_voices.c)
foreach(p LINK_LIBRARIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
  get_target_property(v midibn-relief-tests ${p})
  if(v)
    set_target_properties(midibn-held-back-tests PROPERTIES ${p} "${v}")
  endif()
endforeach()

# the overload relief while the sound is in time, and in a real overload, on a made-up clock
add_executable(midibn-relief-calm-tests relief_calm_tests.cpp relief_voices.c)
foreach(p LINK_LIBRARIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
  get_target_property(v midibn-relief-tests ${p})
  if(v)
    set_target_properties(midibn-relief-calm-tests PROPERTIES ${p} "${v}")
  endif()
endforeach()
