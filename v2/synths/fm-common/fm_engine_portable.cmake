# The FM engine (v2/third_party/fm-engine, FM-1 firmware's synthesizer; integer C) for GCC and Clang: Linux and Android (S2).
# Windows builds use synths/win-integrated/fm.cmake instead (MSVC needs a patched copy for the weak stubs); this file never runs there.
# Included from v2/CMakeLists.txt (non-Windows block) and from android/native/CMakeLists.txt. Public sound sets only (project decision of 12-05:
# "The Android and Linux version should omit the private sound banks"): v2/private-banks is never read here. The wrapper
# win-integrated/fm_gm_hyb_private.c is compiled in place without any private define, so it only adds the Apogee lookup (it is the same
# file and the same sound sets as a Windows public build, so the engine fingerprint is the same).
# Defines (the same as fm.cmake): FMSYNTH_PC_PROFILE=1 FMX_RUNTIME_RATE=1 FMSYNTH_UNSETTLED_BANKS=0 VOICE_MAX=65535u FMX_VOICE_CAP_MAX=65535,
# public MIDIBN_FM_WIDE_POOL=1, plus MIDIBN_FM_PUBLIC_BANKS_ONLY=1. Weak symbols (ML_WEAK) are real weak symbols here.
# Targets: midibn_fm_engine (static, PIC), midibn_fm_engine_bp, and the offline tests when MIDIBN_FM_BUILD_TESTS is ON (default ON).
get_filename_component(FM_DIR "${CMAKE_CURRENT_LIST_DIR}/../../third_party/fm-engine" ABSOLUTE)
get_filename_component(FM_WIN_DIR "${CMAKE_CURRENT_LIST_DIR}/../win-integrated" ABSOLUTE)
set(MIDIBN_FM_RATE_HZ 44100 CACHE STRING "FM: the offline tests' rate (44100 = the FM-1's own)")
option(MIDIBN_FM_BUILD_TESTS "FM engine: build the offline test programs" ON)

# read at configure time, so a changed file must configure again (before, a plain build kept the old copy)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${FM_DIR}/sources.txt")
file(STRINGS "${FM_DIR}/sources.txt" _fm_lines)
set(FM_ENGINE_SOURCES "")
foreach(_l IN LISTS _fm_lines)
  string(STRIP "${_l}" _l)
  if(_l STREQUAL "" OR _l MATCHES "^#" OR _l MATCHES "^unsettled:")
    continue()
  endif()
  list(APPEND FM_ENGINE_SOURCES "${FM_DIR}/engine/${_l}")
endforeach()
list(FILTER FM_ENGINE_SOURCES EXCLUDE REGEX "/(gm/gm_hyb|presets/preset_factory)\.c$")
list(APPEND FM_ENGINE_SOURCES
  "${CMAKE_CURRENT_LIST_DIR}/fm_preset_factory_file.c"   # preset_factory.c with the DX7 voices of a file in front
  "${FM_WIN_DIR}/fm_gm_hyb_private.c"
  "${FM_DIR}/engine-gen/hyb_banks_public.c" "${FM_DIR}/engine-gen/dmxopl-public.c" "${FM_DIR}/engine-gen/hyb_banks_apogee.c"
  "${FM_DIR}/port/fmx_rate.c" "${FM_DIR}/port/port_stubs.c" "${FM_DIR}/port/fmsynth.c")
# The public DMXOPL-only set supplies the DMXOPL arrays; hyb_banks_public.c's empty ones are renamed (as in fm.cmake).
set_source_files_properties("${FM_DIR}/engine-gen/hyb_banks_public.c" PROPERTIES COMPILE_DEFINITIONS
    "g_hyb_dmx_data=g_hyb_dmx_unused_data;g_hyb_dmx_prog=g_hyb_dmx_unused_prog;g_hyb_dmx_drum=g_hyb_dmx_unused_drum")

function(midibn_fm_engine_target name)
  add_library(${name} STATIC ${ARGN})
  target_include_directories(${name} PUBLIC "${FM_DIR}/port")
  target_include_directories(${name} PRIVATE
    "${FM_DIR}/engine/src" "${FM_DIR}/engine/src/core" "${FM_DIR}/engine/src/gm/bank" "${FM_DIR}/engine/src/gm/hyb")
  # fmx_port.h is force-included, as fm.cmake does with /FI (it defines FMX_PORTABLE, which selects the public GM SOUNDS row).
  target_compile_options(${name} PRIVATE -include "${FM_DIR}/port/fmx_port.h" -O2 -w)
  set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 11)
  target_compile_definitions(${name} PUBLIC FMSYNTH_PC_PROFILE=1 MIDIBN_FM_WIDE_POOL=1)
  # GM_HOOK_WEAK empty (plain declarations), as the engine does for MinGW and fmx_port.h does for MSVC: a weak REFERENCE to a hook in a
  # static library does not pull the defining object file in, so the GM hooks would silently bind to null (different sound, other fingerprint).
  target_compile_definitions(${name} PRIVATE GM_HOOK_WEAK=)
  target_compile_definitions(${name} PRIVATE FMX_RUNTIME_RATE=1 FMSYNTH_UNSETTLED_BANKS=0 VOICE_MAX=65535u FMX_VOICE_CAP_MAX=65535
    MIDIBN_FM_PUBLIC_BANKS_ONLY=1)
endfunction()

midibn_fm_engine_target(midibn_fm_engine ${FM_ENGINE_SOURCES})

if(MIDIBN_FM_BUILD_TESTS)
  # midibn-fm-bigpool-test needs its own engine copy whose fmsynth.c calls a test allocator.
  set(_fm_bp_sources ${FM_ENGINE_SOURCES})
  list(FILTER _fm_bp_sources EXCLUDE REGEX "/port/fmsynth\.c$")
  midibn_fm_engine_target(midibn_fm_engine_bp ${_fm_bp_sources} "${FM_WIN_DIR}/tests/fm_bigpool_engine.c")
  add_executable(midibn-fm-bigpool-test "${FM_WIN_DIR}/tests/fm_bigpool_test.c")
  target_include_directories(midibn-fm-bigpool-test PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${FM_WIN_DIR}" "${FM_DIR}/test")  # fm_voice_keep.h moved to fm-common (S1)
  target_compile_definitions(midibn-fm-bigpool-test PRIVATE FMX_RATE_HZ=${MIDIBN_FM_RATE_HZ}u)
  target_link_libraries(midibn-fm-bigpool-test PRIVATE midibn_fm_engine_bp)

  add_executable(midibn-fm-engine-test "${FM_DIR}/test/test_fmsynth.c")
  add_executable(midibn-fm-loadclk-test "${FM_DIR}/test/test_loadclk.c")   # the package's load-clock test (see fm.cmake)
  target_include_directories(midibn-fm-loadclk-test PRIVATE "${FM_DIR}/engine/src")   # it reads the engine's g_gov
  target_compile_definitions(midibn-fm-loadclk-test PRIVATE VOICE_MAX=65535u FMX_VOICE_CAP_MAX=65535)   # the engine's pool size: g_gov's width (vp_cnt_t) and the VOICE_MAX it compares with
  # midibn-fm-reset-test: the package's restart test (test_reset.c), as in fm.cmake; public banks = FMSYNTH_UNSETTLED_BANKS=0 (the engine's value above)
  add_executable(midibn-fm-reset-test "${FM_DIR}/test/test_reset.c")
  add_executable(midibn-fm-prograce-test "${FM_DIR}/test/test_prograce.c")   # two quick program changes (see fm.cmake)
  target_include_directories(midibn-fm-prograce-test PRIVATE "${FM_DIR}/engine/src" "${FM_DIR}/engine/src/core")
  target_compile_definitions(midibn-fm-prograce-test PRIVATE VOICE_MAX=65535u FMX_VOICE_CAP_MAX=65535)
  add_executable(midibn-fm-pcq-test "${FM_DIR}/test/test_pcq.c")   # barriers switch + fmsynth_auto_limit test (see fm.cmake)
  target_include_directories(midibn-fm-pcq-test PRIVATE "${FM_DIR}/engine/src")
  target_compile_definitions(midibn-fm-pcq-test PRIVATE VOICE_MAX=65535u FMX_VOICE_CAP_MAX=65535)
  target_compile_definitions(midibn-fm-reset-test PRIVATE FMSYNTH_UNSETTLED_BANKS=0)
  add_executable(midibn-fm-render-wav "${FM_WIN_DIR}/tests/fm_render_wav.c")
  add_executable(midibn-fm-opl-test "${FM_WIN_DIR}/tests/fm_opl_fingerprint_test.c")
  # midibn-fm-oplimit-test (as in fm.cmake): run-native-tests.ps1 lists it, but it was never built here (12-17 G6 run: "cannot stat").
  add_executable(midibn-fm-oplimit-test "${FM_WIN_DIR}/tests/fm_oplimit_test.c")
  add_executable(midibn-fm-voices-test "${FM_WIN_DIR}/tests/fm_voices_test.c")
  target_include_directories(midibn-fm-voices-test PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${FM_WIN_DIR}")
  add_executable(midibn-fm-shadow-test "${FM_WIN_DIR}/tests/fm_shadow_test.cpp")
  target_include_directories(midibn-fm-shadow-test PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${FM_WIN_DIR}")
  add_executable(midibn-fm-voice-bench "${CMAKE_CURRENT_LIST_DIR}/tests/fm_voice_bench.c")   # load at 16/32/64/128 voices
  target_include_directories(midibn-fm-voice-bench PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${FM_WIN_DIR}")
  target_link_libraries(midibn-fm-voice-bench PRIVATE midibn_fm_engine)
  foreach(_t midibn-fm-engine-test midibn-fm-loadclk-test midibn-fm-reset-test midibn-fm-prograce-test midibn-fm-pcq-test midibn-fm-render-wav midibn-fm-oplimit-test midibn-fm-voices-test midibn-fm-opl-test)
    target_include_directories(${_t} PRIVATE "${FM_DIR}/test")
    target_compile_definitions(${_t} PRIVATE FMX_RATE_HZ=${MIDIBN_FM_RATE_HZ}u)
    target_link_libraries(${_t} PRIVATE midibn_fm_engine)
  endforeach()
endif()
