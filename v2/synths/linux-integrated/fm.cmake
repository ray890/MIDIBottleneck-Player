# "Built-in synth (FM)" in the PUBLIC Linux player. project decision of 12-05 and (11:14 PM): "The Android and Linux version should omit the private sound banks to remove complexity". Included from
# v2/CMakeLists.txt in the Linux branch after sonivox.cmake (when the ALSA development files are found). The engine itself
# (midibn_fm_engine, public sound sets only) comes from synths/fm-common/fm_engine_portable.cmake; nothing here reads v2/private-banks.
# Targets: midibn_fm_core (FmCore, shared with Windows and Android), midibn_synth_fm_linux (the Linux shell), midibn-fm-linux-tests
# (offline: a simulated sound card, no window) and midibn-fm-port-wav-test (the WAV-identity check, the same as on Windows).

set(FM_LIN_DIR "${CMAKE_CURRENT_LIST_DIR}")
get_filename_component(FM_COMMON_DIR "${CMAKE_CURRENT_LIST_DIR}/../fm-common" ABSOLUTE)
set(MIDIBN_FM_RATE_HZ 44100 CACHE STRING "FM: the offline tests' rate (44100 = the FM-1's own)")

add_library(midibn_fm_core STATIC "${FM_COMMON_DIR}/fm_core.cpp" "${FM_COMMON_DIR}/fm_bank_file.cpp")
target_include_directories(midibn_fm_core PUBLIC "${FM_COMMON_DIR}")
# MIDIBN_FM_PUBLIC_BANKS_ONLY=1: fm_rows() leaves out the private-only choices (The Fat Man), as the engine build does.
target_compile_definitions(midibn_fm_core PRIVATE MIDIBN_FM_DEFAULT_RATE_HZ=${MIDIBN_FM_RATE_HZ} MIDIBN_FM_PUBLIC_BANKS_ONLY=1)
target_link_libraries(midibn_fm_core PUBLIC midibn_core midibn_fm_engine Threads::Threads)

# synth_midi_output.cpp and alsa_pcm_sink.cpp are the ones in midibn_synth_sonivox_linux (one copy in the program).
add_library(midibn_synth_fm_linux STATIC "${FM_LIN_DIR}/fm_linux_output.cpp")
target_include_directories(midibn_synth_fm_linux PUBLIC "${FM_LIN_DIR}")
target_compile_definitions(midibn_synth_fm_linux PRIVATE MIDIBN_FM_DEFAULT_RATE_HZ=${MIDIBN_FM_RATE_HZ})
target_link_libraries(midibn_synth_fm_linux PUBLIC midibn_synth_sonivox_linux midibn_fm_core midibn_fm_engine)

add_executable(midibn-fm-linux-tests "${FM_LIN_DIR}/tests/fm_linux_tests.cpp")
target_link_libraries(midibn-fm-linux-tests PRIVATE midibn_synth_fm_linux)

# midibn-fm-linux-lost-device-tests: the sound device taken away and back, with a simulated sound card
add_executable(midibn-fm-linux-lost-device-tests "${FM_LIN_DIR}/tests/fm_linux_lost_device_test.cpp")
target_link_libraries(midibn-fm-linux-lost-device-tests PRIVATE midibn_synth_fm_linux)

# midibn-fm-group-tests: the Windows test of the send group (listed in one step against one message at a
# time, the same list, counters and sound in every "When full" choice), built unchanged against FmLinuxOutput: tests/group-shim gives
# it "fm_win_output.h" (the Linux class under the Windows name) and the three Windows calls it uses.
add_executable(midibn-fm-group-tests "${FM_LIN_DIR}/../win-integrated/tests/fm_group_test.cpp")
target_include_directories(midibn-fm-group-tests BEFORE PRIVATE "${FM_LIN_DIR}/tests/group-shim")
target_link_libraries(midibn-fm-group-tests PRIVATE midibn_synth_fm_linux midibn_core)

# midibn-fm-port-wav-test: FmCore::offline_render of the shared cases; its SHA-256 per case must equal Windows' ("WAV-identical").
add_executable(midibn-fm-port-wav-test "${FM_COMMON_DIR}/tests/fm_port_wav_test.cpp")
target_include_directories(midibn-fm-port-wav-test PRIVATE "${FM_COMMON_DIR}/tests")
target_link_libraries(midibn-fm-port-wav-test PRIVATE midibn_fm_core midibn_core)
target_compile_definitions(midibn-fm-port-wav-test PRIVATE "MIDIBN_FM_PORT_EXPECTED=\"${FM_COMMON_DIR}/../../android/fm-port-wav-expected.txt\"")

# midibn-fm-meter-test: the level meter's measuring; see the test
add_executable(midibn-fm-meter-test "${FM_COMMON_DIR}/tests/fm_meter_test.cpp")
target_link_libraries(midibn-fm-meter-test PRIVATE midibn_fm_core midibn_core)
# midibn-fm-limiter-test: the limiter on the sound handed out; see the test
add_executable(midibn-fm-limiter-test "${FM_COMMON_DIR}/tests/fm_limiter_test.cpp")
target_link_libraries(midibn-fm-limiter-test PRIVATE midibn_fm_core midibn_fm_engine midibn_core)
# midibn-fm-first-notes-test: what a song sends in the first blocks after open, a rate change or a mode change sounds
add_executable(midibn-fm-first-notes-test "${FM_COMMON_DIR}/tests/fm_first_notes_test.cpp")
target_link_libraries(midibn-fm-first-notes-test PRIVATE midibn_fm_core midibn_core)
# midibn-fm-simpler-notes-tests: simpler new notes under load only while the automatic voice limit is on; see the test
add_executable(midibn-fm-simpler-notes-tests "${FM_COMMON_DIR}/tests/fm_simpler_notes_tests.cpp")
target_link_libraries(midibn-fm-simpler-notes-tests PRIVATE midibn_fm_core midibn_core)
# midibn-fm-bank-file-test: the readers of FM sound files, and the engine playing one
add_executable(midibn-fm-bank-file-test "${FM_COMMON_DIR}/tests/fm_bank_file_test.cpp")
target_link_libraries(midibn-fm-bank-file-test PRIVATE midibn_fm_core midibn_core)
