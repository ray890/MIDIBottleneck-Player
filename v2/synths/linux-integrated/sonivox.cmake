# Integrated Sonivox in the PUBLIC Linux player (product (a), GPLv3; project decision of 2026-11-01). Included from
# v2/CMakeLists.txt in the Linux branch when the ALSA development files are found. The output "Built-in synth (Sonivox)" =
# synth_midi_output + an ALSA PCM sink + sonivox_linux_output + the vendored Sonivox (Apache 2.0) and the phone player's own synth
# code (v2/platform/android/synth, compiled unchanged). Nothing here names BASS, and nothing here links libbass*: the Linux BASSMIDI
# synth is a separate program (v2/synths/linux-bassmidi), product (b).
#
# On Linux "long" is as wide as a pointer (LP64, like a 64-bit phone), so the vendored Sonivox files are compiled as they are; only
# the Windows x64 build needs a patched copy.

set(LSYN_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(LSONIVOX_DIR "${CMAKE_CURRENT_LIST_DIR}/../../android/third_party/sonivox")
set(LANDROID_SYNTH_DIR "${CMAKE_CURRENT_LIST_DIR}/../../platform/android/synth")
# Most voices the build allows (MAX_SYNTH_VOICES, the compile-time size of Sonivox's voice tables). 65535 on every platform since an earlier change (2026-11-19; 16384 since an earlier change): the largest that fits the 16-bit voice numbers of the voice lists (eas_synth.h midibnKey*, voice number + 1).
set(MIDIBN_SONIVOX_MAX_VOICES 65535 CACHE STRING "Sonivox's compile-time voice maximum")

file(GLOB LSONIVOX_SOURCES "${LSONIVOX_DIR}/lib_src/*.c" "${LSONIVOX_DIR}/host_src/*.c")
add_library(midibn_sonivox_linux STATIC ${LSONIVOX_SOURCES} "${LANDROID_SYNTH_DIR}/sonivox_midi_stream.c")
target_include_directories(midibn_sonivox_linux PUBLIC "${LSONIVOX_DIR}/host_src")
target_include_directories(midibn_sonivox_linux PRIVATE "${LSONIVOX_DIR}/lib_src" "${LSONIVOX_DIR}/stubs")
target_compile_definitions(midibn_sonivox_linux PRIVATE
  UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=2 MIDIBN_SV_MULTI_RATE MAX_SYNTH_VOICES=${MIDIBN_SONIVOX_MAX_VOICES} _16_BIT_SAMPLES
  _FILTER_ENABLED DLS_SYNTHESIZER _REVERB_ENABLED MIDIBN_SV_MONO_PATH)
target_compile_options(midibn_sonivox_linux PRIVATE -O2 -w)
set_target_properties(midibn_sonivox_linux PROPERTIES POSITION_INDEPENDENT_CODE ON)
# the speed variants, as in synths/win-integrated/sonivox.cmake (names prefixed, the bank's data shared).
target_sources(midibn_sonivox_linux PRIVATE "${LANDROID_SYNTH_DIR}/sv_lib_table.c")
target_include_directories(midibn_sonivox_linux PRIVATE "${LANDROID_SYNTH_DIR}")
# standard and mono take the rate as a setting; each fills a 22,050 and a 16,000 Hz table (sv_lib_table.c)
# SVXRATE.md recommendation 3): mono is a second mixing path inside the standard build (eas_monopath.h), as in
# synths/win-integrated/sonivox.cmake; this replaces the separate mono build.
add_library(midibn_sonivox_linux_m1 STATIC "${LSONIVOX_DIR}/lib_src/eas_wtsynth.c" "${LSONIVOX_DIR}/lib_src/eas_wtengine.c"
  "${LSONIVOX_DIR}/lib_src/eas_dlssynth.c" "${LSONIVOX_DIR}/lib_src/eas_mixer.c")
target_include_directories(midibn_sonivox_linux_m1 PRIVATE "${LSONIVOX_DIR}/host_src" "${LSONIVOX_DIR}/lib_src" "${LSONIVOX_DIR}/stubs")
target_compile_options(midibn_sonivox_linux_m1 PRIVATE -include "${LSONIVOX_DIR}/lib_src/eas_monopath.h" -O2 -w)
target_compile_definitions(midibn_sonivox_linux_m1 PRIVATE
  UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=1 MIDIBN_SV_MULTI_RATE MAX_SYNTH_VOICES=${MIDIBN_SONIVOX_MAX_VOICES} _16_BIT_SAMPLES
  _FILTER_ENABLED DLS_SYNTHESIZER MIDIBN_SV_MONO_COPY)
set_target_properties(midibn_sonivox_linux_m1 PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(midibn_sonivox_linux PUBLIC midibn_sonivox_linux_m1)

add_library(midibn_synth_sonivox_linux STATIC
  "${LSYN_DIR}/synth_midi_output.cpp"
  "${LSYN_DIR}/alsa_pcm_sink.cpp"
  "${LSYN_DIR}/sonivox_linux_output.cpp"
  "${LANDROID_SYNTH_DIR}/sonivox_synth.cpp"
  "${LANDROID_SYNTH_DIR}/dls_bank.cpp"
  "${LANDROID_SYNTH_DIR}/sf2_to_dls.cpp"
  "${LANDROID_SYNTH_DIR}/sfz_to_sf2.cpp")   #
target_include_directories(midibn_synth_sonivox_linux PUBLIC "${LSYN_DIR}" "${LANDROID_SYNTH_DIR}")
target_include_directories(midibn_synth_sonivox_linux PRIVATE ${ALSA_INCLUDE_DIRS})
target_link_libraries(midibn_synth_sonivox_linux PUBLIC midibn_core midibn_sonivox_linux Threads::Threads ${ALSA_LIBRARIES})
# ---- automated tests (offline: nothing is played on a real card, no window) ----
add_executable(midibn-synths-tests "${LSYN_DIR}/tests/synths_tests.cpp")
target_link_libraries(midibn-synths-tests PRIVATE midibn_synth_sonivox_linux)
# a soundfont that fits only after the old one is let go; run with platform/android/synth/tests/bank_room_run.js (makes its files)
add_executable(midibn-bank-room-tests "${LANDROID_SYNTH_DIR}/tests/bank_room_tests.cpp")
target_link_libraries(midibn-bank-room-tests PRIVATE midibn_synth_sonivox_linux)
# FLAC samples in SFZ instruments against the same audio as WAV (the test file is shared with the Windows build)
add_executable(midibn-sfz-flac-tests "${LSYN_DIR}/../win-integrated/tests/sfz_flac_tests.cpp" "${LANDROID_SYNTH_DIR}/sfz_to_sf2.cpp" "${LANDROID_SYNTH_DIR}/sf2_to_dls.cpp")
target_include_directories(midibn-sfz-flac-tests PRIVATE "${LANDROID_SYNTH_DIR}")

# measurement programs, twins of the Windows midibn-sf2-loadtime and midibn-sv-bankload-ui (usage and result
# lines in the files' headers). Not part of any package.
add_executable(midibn-sf2-loadtime "${LSYN_DIR}/tests/sf2_load_time.cpp")
target_link_libraries(midibn-sf2-loadtime PRIVATE midibn_synth_sonivox_linux)
add_executable(midibn-sv-bankload-ui "${LSYN_DIR}/tests/bank_load_ui.cpp")
target_link_libraries(midibn-sv-bankload-ui PRIVATE midibn_synth_sonivox_linux)
