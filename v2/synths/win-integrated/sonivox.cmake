# Integrated Sonivox in the PUBLIC Windows players (x64, x86, XP; project decision of 2026-10-31). Included from v2/CMakeLists.txt for every
# Windows build. The output "Built-in synth (Sonivox)" = synth_midi_output + an audio sink + sonivox_win_output + the vendored Sonivox
# (Apache 2.0) and the phone player's own synth code (v2/platform/android/synth, compiled unchanged on Windows).
# The audio sink is WASAPI (wasapi_sink); the XP builds also have waveOut (waveout_sink) and use it on XP and Vista (chosen_sink.h).
# Nothing here names BASS; the private BASSMIDI half is in private-synths.cmake.
#
# Sonivox is integer work (no floating point in the mixer), so it suits a PC without SSE: the XP IA32 build compiles it with /arch:IA32 like
# everything else.

set(SYN_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(SONIVOX_DIR "${CMAKE_CURRENT_LIST_DIR}/../../android/third_party/sonivox")
set(ANDROID_SYNTH_DIR "${CMAKE_CURRENT_LIST_DIR}/../../platform/android/synth")
# Most voices the Windows build allows (MAX_SYNTH_VOICES, the compile-time size of Sonivox's voice tables). 65535 on every platform since an earlier change (2026-11-19; 16384 since an earlier change): the largest that fits the 16-bit voice numbers of the voice lists (eas_synth.h midibnKey*, voice number + 1).
set(MIDIBN_SONIVOX_MAX_VOICES 65535 CACHE STRING "Windows: Sonivox's compile-time voice maximum")

# ---- shared pieces (neutral: no Sonivox, no BASS) ----
set(SYN_SINK_SOURCES "${SYN_DIR}/wasapi_sink.cpp")
if(MIDIBN_XP)
  # WASAPI on Windows 7 and later, waveOut on XP and Vista, picked while running (chosen_sink.h)
  set(SYN_SINK_SOURCES "${SYN_DIR}/wasapi_sink.cpp" "${SYN_DIR}/waveout_sink.cpp" "${SYN_DIR}/chosen_sink.cpp")
endif()
add_library(midibn_synth_common STATIC "${SYN_DIR}/synth_midi_output.cpp" ${SYN_SINK_SOURCES})
target_include_directories(midibn_synth_common PUBLIC "${SYN_DIR}")
target_link_libraries(midibn_synth_common PUBLIC midibn_core ole32 user32 winmm)

# ---- Sonivox: the vendored library, built the way the phone build builds it (stereo, 22050 Hz, filter and reverb on) ----
# Sonivox was written for platforms where C's "long" is as wide as a pointer (ILP32 and LP64: Android's 32- and 64-bit ARM/x86). It
# stores pointers in EAS_U32 and sizes its mix buffer with sizeof(long). 32-bit Windows (x86, XP) is ILP32 like a 32-bit phone: the vendored
# files are compiled as they are. 64-bit Windows is LLP64 (long = 32 bits), where that truncates pointers and crashes. So the x64 build
# compiles a PATCHED COPY made in the build folder at configure time (the vendored files are not touched): EAS_RESULT / EAS_STATE /
# EAS_U32 / EAS_I32 / EAS_LONG become 64-bit, and the places in eas_mixer.c/.h that say "long" for a mix-buffer element say EAS_I32.
# Same arithmetic as the 64-bit phone build.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(SV_COPY "${CMAKE_BINARY_DIR}/sonivox-win64")
  foreach(d lib_src host_src stubs)
    file(GLOB _f "${SONIVOX_DIR}/${d}/*")
    file(COPY ${_f} DESTINATION "${SV_COPY}/${d}")
    # a vendored file that was removed or renamed leaves the copy too (its old text was compiled on)
    file(GLOB _old RELATIVE "${SV_COPY}/${d}" "${SV_COPY}/${d}/*")
    foreach(_o IN LISTS _old)
      if(NOT EXISTS "${SONIVOX_DIR}/${d}/${_o}")
        file(REMOVE "${SV_COPY}/${d}/${_o}")
      endif()
    endforeach()
    # the copy is made only when CMake configures, so an edit to a vendored file was not built on x64 until the next
    # configure (the earlier change's eas_mdls.c change 16 never reached the x64 binaries: the loop-guard test failed and the checksums
    # stayed the same). Re-run configure, which re-copies and re-patches, whenever a vendored file changes.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_f})
  endforeach()
  function(midibn_patch_file path)   # then pairs: from to ... (literal, no ";" in them: a list cuts there); written only when the text changes
    file(READ "${path}" _text)
    set(_new "${_text}")
    set(_args ${ARGN})
    list(LENGTH _args _n)
    math(EXPR _last "${_n} - 1")
    foreach(_i RANGE 0 ${_last} 2)
      math(EXPR _j "${_i} + 1")
      list(GET _args ${_i} _from)
      list(GET _args ${_j} _to)
      # a text that is no longer there stops the build: without its replacement 64-bit pointers are cut to 32 bits
      string(FIND "${_new}" "${_from}" _at)
      string(FIND "${_new}" "${_to}" _done)
      if(_at EQUAL -1 AND _done EQUAL -1)
        message(FATAL_ERROR "sonivox.cmake: \"${_from}\" was not found in ${path}; the 64-bit changes must be looked at again")
      endif()
      string(REPLACE "${_from}" "${_to}" _new "${_new}")
    endforeach()
    if(NOT _new STREQUAL _text)
      file(WRITE "${path}" "${_new}")
    endif()
  endfunction()
  midibn_patch_file("${SV_COPY}/host_src/eas_types.h"
    "typedef long EAS_RESULT" "typedef __int64 EAS_RESULT"
    "typedef long EAS_STATE" "typedef __int64 EAS_STATE"
    "typedef unsigned long EAS_U32" "typedef unsigned __int64 EAS_U32"
    "typedef long EAS_I32" "typedef __int64 EAS_I32"
    "typedef long EAS_LONG" "typedef __int64 EAS_LONG")
  midibn_patch_file("${SV_COPY}/lib_src/eas_mixer.c"
    "sizeof(long)" "sizeof(EAS_I32)"
    "long *pInputBuffer" "EAS_I32 *pInputBuffer"
    "long s" "EAS_I32 s"
    "(long) nGain" "(EAS_I32) nGain")
  midibn_patch_file("${SV_COPY}/lib_src/eas_mixer.h" "long *pInputBuffer" "EAS_I32 *pInputBuffer")
else()
  set(SV_COPY "${SONIVOX_DIR}")
endif()
file(GLOB SONIVOX_WIN_SOURCES "${SV_COPY}/lib_src/*.c" "${SV_COPY}/host_src/*.c")
add_library(midibn_sonivox_win STATIC ${SONIVOX_WIN_SOURCES} "${ANDROID_SYNTH_DIR}/sonivox_midi_stream.c")
target_include_directories(midibn_sonivox_win PUBLIC "${SV_COPY}/host_src")
target_include_directories(midibn_sonivox_win PRIVATE "${SV_COPY}/lib_src" "${SV_COPY}/stubs" "${SYN_DIR}/shim")
target_compile_options(midibn_sonivox_win PRIVATE "/FI${SYN_DIR}/shim/c_compat.h")
target_compile_definitions(midibn_sonivox_win PRIVATE
  UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=2 MIDIBN_SV_MULTI_RATE MAX_SYNTH_VOICES=${MIDIBN_SONIVOX_MAX_VOICES} _16_BIT_SAMPLES
  _FILTER_ENABLED DLS_SYNTHESIZER _REVERB_ENABLED _CRT_SECURE_NO_WARNINGS MIDIBN_SV_MONO_PATH)
target_compile_options(midibn_sonivox_win PRIVATE /w /O2)
# the speed variants (mono, 16,000 Hz, both) are the same sources built again with every name prefixed
# (sv_variant_names.h); the built-in bank's data (wt_22khz.c) only in the standard build. sv_lib_table.c gives each build's table.
target_sources(midibn_sonivox_win PRIVATE "${ANDROID_SYNTH_DIR}/sv_lib_table.c")
target_include_directories(midibn_sonivox_win PRIVATE "${ANDROID_SYNTH_DIR}")
set(SONIVOX_WIN_VARIANT_SOURCES ${SONIVOX_WIN_SOURCES})
list(FILTER SONIVOX_WIN_VARIANT_SOURCES EXCLUDE REGEX "wt_22khz\\.c$")
# the standard build takes the rate as a setting (MIDIBN_SV_MULTI_RATE): it fills a 22,050 Hz and a
# 16,000 Hz table (sv_lib_table.c), so the separate 16,000 Hz copies are gone.
# SVXRATE.md recommendation 3): mono is a second mixing path inside the standard build (eas_monopath.h): the
# four channel-dependent files compiled again with the mono defines (one channel, no reverb), names prefixed sv_m1_; this replaces the
# separate mono build, so the player carries one Sonivox.
set(SONIVOX_WIN_MONO_SOURCES)
foreach(f eas_wtsynth eas_wtengine eas_dlssynth eas_mixer)
  list(APPEND SONIVOX_WIN_MONO_SOURCES "${SV_COPY}/lib_src/${f}.c")
endforeach()
add_library(midibn_sonivox_win_m1 STATIC ${SONIVOX_WIN_MONO_SOURCES})
target_include_directories(midibn_sonivox_win_m1 PRIVATE "${SV_COPY}/host_src" "${SV_COPY}/lib_src" "${SV_COPY}/stubs" "${SYN_DIR}/shim")
target_compile_options(midibn_sonivox_win_m1 PRIVATE "/FI${SYN_DIR}/shim/c_compat.h" "/FI${SV_COPY}/lib_src/eas_monopath.h" /w /O2)
target_compile_definitions(midibn_sonivox_win_m1 PRIVATE
  UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=1 MIDIBN_SV_MULTI_RATE MAX_SYNTH_VOICES=${MIDIBN_SONIVOX_MAX_VOICES} _16_BIT_SAMPLES
  _FILTER_ENABLED DLS_SYNTHESIZER _CRT_SECURE_NO_WARNINGS MIDIBN_SV_MONO_COPY)
target_link_libraries(midibn_sonivox_win PUBLIC midibn_sonivox_win_m1)

add_library(midibn_synth_sonivox_win STATIC
  "${SYN_DIR}/sonivox_win_output.cpp"
  "${ANDROID_SYNTH_DIR}/sonivox_synth.cpp"
  "${ANDROID_SYNTH_DIR}/dls_bank.cpp"
  "${ANDROID_SYNTH_DIR}/sf2_to_dls.cpp"
  "${ANDROID_SYNTH_DIR}/sfz_to_sf2.cpp")   #
target_include_directories(midibn_synth_sonivox_win PUBLIC "${SYN_DIR}" "${ANDROID_SYNTH_DIR}")
target_include_directories(midibn_synth_sonivox_win PRIVATE "${SYN_DIR}/shim")
target_link_libraries(midibn_synth_sonivox_win PUBLIC midibn_synth_common midibn_sonivox_win)
# The compile-time voice maximum is also what the synth reports as its limit: sonivox_synth.cpp reads MAX_SYNTH_VOICES through the library.

# ---- automated tests (offline: nothing is played, no window). The BASSMIDI half is added by private-synths.cmake. ----
add_executable(midibn-synths-tests "${SYN_DIR}/tests/synths_tests.cpp")
target_compile_definitions(midibn-synths-tests PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_options(midibn-synths-tests PRIVATE /MAP)   # a crash prints offsets; the map file names the function
target_link_libraries(midibn-synths-tests PRIVATE midibn_synth_sonivox_win psapi)
if(NOT MIDIBN_XP)   # the sound outputs against simulated devices (compiles their sources itself)
  add_executable(midibn-sink-faults-tests "${SYN_DIR}/tests/sink_faults_test.cpp")
  target_compile_definitions(midibn-sink-faults-tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(midibn-sink-faults-tests PRIVATE midibn_synth_sonivox_win ole32 user32)
endif()
if(MIDIBN_XP)
  target_link_options(midibn-synths-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  if(MIDIBN_XP_IA32)
    set_target_properties(midibn-synths-tests PROPERTIES OUTPUT_NAME v2-xp-synths-tests-ia32)
  else()
    set_target_properties(midibn-synths-tests PROPERTIES OUTPUT_NAME v2-xp-synths-tests)
  endif()
endif()

# midibn-bank-room-tests: a soundfont that fits only after the old one is let go. Run it with tests/bank_room_run.js (makes its files).
add_executable(midibn-bank-room-tests "${ANDROID_SYNTH_DIR}/tests/bank_room_tests.cpp")
target_compile_definitions(midibn-bank-room-tests PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
target_link_libraries(midibn-bank-room-tests PRIVATE midibn_synth_sonivox_win psapi)
if(MIDIBN_XP)
  target_link_options(midibn-bank-room-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# midibn-sf2-loadtime: measurement only; times one SF2 load as the player makes it (conversion and Sonivox's parse apart).
add_executable(midibn-sf2-loadtime "${SYN_DIR}/tests/sf2_load_time.cpp")
target_compile_definitions(midibn-sf2-loadtime PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(midibn-sf2-loadtime PRIVATE midibn_synth_sonivox_win)
if(MIDIBN_XP)
  target_link_options(midibn-sf2-loadtime PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# midibn-sv-bankload-ui: measurement only; how long the window's thread stands still while a bank loads.
add_executable(midibn-sv-bankload-ui "${SYN_DIR}/tests/bank_load_ui.cpp")
target_compile_definitions(midibn-sv-bankload-ui PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(midibn-sv-bankload-ui PRIVATE midibn_synth_sonivox_win)
if(MIDIBN_XP)
  target_link_options(midibn-sv-bankload-ui PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# midibn-sv-bench: measurement only; renders a window of a MIDI file offline and prints the time and an audio checksum.
# the phone and Linux synth tests (v2/platform/android/synth/tests/synth_tests.cpp) as a Windows program, because the AVX2 voice scan
# (eas_voicemgt.c) is compiled only by MSVC. Tests only, not part of the default build: cmake --build <folder> --target midibn-synth-tests.
if(NOT MIDIBN_XP)
  add_executable(midibn-synth-tests EXCLUDE_FROM_ALL "${ANDROID_SYNTH_DIR}/tests/synth_tests.cpp" "${ANDROID_SYNTH_DIR}/sonivox_route_target.cpp"
    "${ANDROID_SYNTH_DIR}/audio_sink_factory.cpp" "${ANDROID_SYNTH_DIR}/dls_bank.cpp" "${ANDROID_SYNTH_DIR}/../route/route_output.cpp")
  target_include_directories(midibn-synth-tests PRIVATE "${ANDROID_SYNTH_DIR}" "${ANDROID_SYNTH_DIR}/.." "${ANDROID_SYNTH_DIR}/../route"
    "${CMAKE_CURRENT_LIST_DIR}/../../tools" "${SYN_DIR}/shim")
  target_compile_options(midibn-synth-tests PRIVATE "/FI${SYN_DIR}/shim/synth_tests_win.h")
  target_compile_definitions(midibn-synth-tests PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS _USE_MATH_DEFINES)
  target_link_libraries(midibn-synth-tests PRIVATE midibn_synth_sonivox_win)
endif()

add_executable(midibn-sv-bench "${SYN_DIR}/tests/sv_bench.cpp" "${ANDROID_SYNTH_DIR}/sf2_to_dls.cpp" "${ANDROID_SYNTH_DIR}/sfz_to_sf2.cpp")
target_compile_definitions(midibn-sv-bench PRIVATE _CRT_SECURE_NO_WARNINGS)
target_include_directories(midibn-sv-bench PRIVATE "${ANDROID_SYNTH_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../../tools")
target_link_libraries(midibn-sv-bench PRIVATE midibn_sonivox_win)
# (measurement only, never in the player): the engine at 44,100 Hz, `midibn-sv-bench --variant r44k`. The built-in
# 22,050 Hz bank is played 1200 cents lower (its region tunings assume 22,050 Hz); at 44,100 Hz the synth updates every 256
# samples, the same 172.3 times a second as at 22,050 Hz, so the articulation rescale factor is 1 (eas_voicemgt.c).
add_library(midibn_sonivox_win_r44k STATIC ${SONIVOX_WIN_VARIANT_SOURCES} "${ANDROID_SYNTH_DIR}/sonivox_midi_stream.c" "${ANDROID_SYNTH_DIR}/sv_lib_table.c")
target_include_directories(midibn_sonivox_win_r44k PRIVATE "${SV_COPY}/host_src" "${SV_COPY}/lib_src" "${SV_COPY}/stubs" "${SYN_DIR}/shim" "${ANDROID_SYNTH_DIR}")
target_compile_options(midibn_sonivox_win_r44k PRIVATE "/FI${SYN_DIR}/shim/c_compat.h" "/FI${ANDROID_SYNTH_DIR}/sv_variant_names.h" /w /O2)
target_compile_definitions(midibn_sonivox_win_r44k PRIVATE
  UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH MAX_SYNTH_VOICES=${MIDIBN_SONIVOX_MAX_VOICES} _16_BIT_SAMPLES _FILTER_ENABLED DLS_SYNTHESIZER
  _CRT_SECURE_NO_WARNINGS NUM_OUTPUT_CHANNELS=2 _SAMPLE_RATE_44100 _REVERB_ENABLED MIDIBN_SONIVOX_FOREIGN_RATE_BANK=-1200
  MIDIBN_SV_PREFIX=sv_r44k MIDIBN_SV_TABLE=midibn_sv_lib_r44k)
target_link_libraries(midibn-sv-bench PRIVATE midibn_sonivox_win_r44k)
if(MIDIBN_XP)
  target_link_options(midibn-sv-bench PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()


# midibn-sf2-tests: SF2 -> DLS conversion, damaged files, random changes; Sonivox's DLS reader is the final check.
add_executable(midibn-sf2-tests "${SYN_DIR}/tests/sf2_tests.cpp" "${ANDROID_SYNTH_DIR}/sf2_to_dls.cpp")
target_compile_definitions(midibn-sf2-tests PRIVATE _CRT_SECURE_NO_WARNINGS
  EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=2 _SAMPLE_RATE_22050 MAX_SYNTH_VOICES=${MIDIBN_SONIVOX_MAX_VOICES} _16_BIT_SAMPLES
  _FILTER_ENABLED DLS_SYNTHESIZER _REVERB_ENABLED)   # as midibn_sonivox_win, so eas_sndlib.h's structs match
target_include_directories(midibn-sf2-tests PRIVATE "${ANDROID_SYNTH_DIR}" "${SV_COPY}/lib_src")   # lib_src: eas_sndlib.h
target_link_libraries(midibn-sf2-tests PRIVATE midibn_sonivox_win)
if(MIDIBN_XP)
  target_link_options(midibn-sf2-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# midibn-sfz-flac-tests: FLAC samples in SFZ instruments against the same audio as WAV (needs no Sonivox, no input files).
add_executable(midibn-sfz-flac-tests "${SYN_DIR}/tests/sfz_flac_tests.cpp" "${ANDROID_SYNTH_DIR}/sfz_to_sf2.cpp" "${ANDROID_SYNTH_DIR}/sf2_to_dls.cpp")
target_compile_definitions(midibn-sfz-flac-tests PRIVATE _CRT_SECURE_NO_WARNINGS)
target_include_directories(midibn-sfz-flac-tests PRIVATE "${ANDROID_SYNTH_DIR}")
if(MIDIBN_XP)
  target_link_options(midibn-sfz-flac-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

if(MIDIBN_XP)
  # The Windows 7.1A SDK's objbase.h (IID_PPV_ARGS_Helper) does not compile under strict two-phase lookup (as for the player itself).
  target_compile_options(midibn_synth_common PRIVATE /Zc:twoPhase-)
  target_compile_options(midibn_synth_sonivox_win PRIVATE /Zc:twoPhase-)
  # (the programs of this file get the option from the block at the end of v2/CMakeLists.txt; only these two static libraries need their own line)
endif()

# ---- the window part, linked into the player ----
target_link_libraries(midibn-win32 PRIVATE midibn_synth_sonivox_win)
