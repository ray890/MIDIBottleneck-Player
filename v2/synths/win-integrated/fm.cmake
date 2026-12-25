# The FM engine (FM-1 firmware's synthesizer, portable package; v2/third_party/fm-engine) as a static C library, plus its offline test.
# Included from v2/CMakeLists.txt for every Windows build (x64, x86, XP; the Windows 98 port builds on the XP IA32 build) and usable
# on its own (the engine test). The output "Built-in synth (FM)" (fm_win_output.cpp) is synth_midi_output + an audio sink + this
# engine, the same pattern as "Built-in synth (Sonivox)" (sonivox.cmake).
#
# Licences (v2/third_party/fm-engine/README.md): the FM1 project's own code is GPL-3.0-only; M-VAVE's ported DX7 engine parts are
# Apache-2.0 or GPL-3.0-only with M-VAVE's linking exception; the General MIDI banks built in are converted from Sonivox's FM bank
# (Apache-2.0); FM1's DMXOPL-only set is MIT; the Apogee Sound System bank is GPL-2.0-or-later. The whole is distributed under GPL
# version 3 (FM is public since the user's 11-30). Which sound sets are built in: see "Sound sets" below.
#
# The engine is integer work (no floating point in the sound path), so it suits a PC without SSE: the XP IA32 build compiles it with
# /arch:IA32 like everything else. (project decision): the engine is built in
# its "any rate" mode (FMX_RUNTIME_RATE, port/fmx_rate.c: fmsynth_init takes any rate from 8,000 to 96,000 Hz); MIDIBN_FM_RATE_HZ below
# is the player's start value and the rate the offline tests render at.

set(FM_DIR "${CMAKE_CURRENT_LIST_DIR}/../../third_party/fm-engine")
set(MIDIBN_FM_RATE_HZ 44100 CACHE STRING "FM: the player's start sample rate and the offline tests' rate (44100 = the FM-1's own)")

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

# Weak stubs. control/main_loop.c and settings/settings.c define default ("weak", GCC) versions of hooks that other files may define
# for real (for example bridge_task in port/fmsynth.c). MSVC has no weak definitions; its equivalent is the linker's /alternatename
# (use the stub only when no real definition exists). So, as sonivox.cmake does for x64, these two files are compiled from a PATCHED
# COPY made in the build folder at configure time (the vendored files are not touched): each "ML_WEAK <type> name(" becomes
# "ML_WEAK <type> fm_weak_name(" plus a /alternatename:name=fm_weak_name line. The copy keeps the original folder on its include path,
# so its relative #includes still resolve.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  set(_fm_us "_")   # 32-bit C names carry a leading underscore
else()
  set(_fm_us "")
endif()
set(FM_WEAK_COPY "${CMAKE_BINARY_DIR}/fm-engine-weak")
foreach(_rel "control/main_loop.c" "settings/settings.c")
  set(_src "${FM_DIR}/engine/src/${_rel}")
  get_filename_component(_name "${_rel}" NAME)
  get_filename_component(_reldir "${_rel}" DIRECTORY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_src}")   #
  file(READ "${_src}" _text)
  string(REGEX MATCHALL "ML_WEAK [a-z0-9_]+ [a-z0-9_]+\\(" _defs "${_text}")
  set(_pragmas "\n/* fm.cmake: MSVC weak-symbol emulation */\n")
  foreach(_d IN LISTS _defs)
    string(REGEX REPLACE "ML_WEAK ([a-z0-9_]+) ([a-z0-9_]+)\\(" "\\2" _fn "${_d}")
    string(REGEX REPLACE "ML_WEAK ([a-z0-9_]+) ([a-z0-9_]+)\\(" "ML_WEAK \\1 fm_weak_\\2(" _nd "${_d}")
    string(REPLACE "${_d}" "${_nd}" _text "${_text}")
    string(APPEND _pragmas "#pragma comment(linker, \"/alternatename:${_fm_us}${_fn}=${_fm_us}fm_weak_${_fn}\")\n")
  endforeach()
  set(_out "${FM_WEAK_COPY}/${_reldir}/${_name}")
  set(_new "${_text}${_pragmas}")
  if(EXISTS "${_out}")
    file(READ "${_out}" _old)
  else()
    set(_old "")
  endif()
  if(NOT _old STREQUAL _new)
    file(WRITE "${_out}" "${_new}")
  endif()
  list(REMOVE_ITEM FM_ENGINE_SOURCES "${_src}")
  list(APPEND FM_ENGINE_SOURCES "${_out}")
  set_source_files_properties("${_out}" PROPERTIES INCLUDE_DIRECTORIES "${FM_DIR}/engine/src/${_reldir}")
endforeach()

# Sound sets (project decision of 11-30: FM is public). Public builds, and any build without the private bank files: FM1's
# DMXOPL-only General MIDI set (engine-gen/dmxopl-public.c, copied unchanged from FM1's soundsets/dmxopl-public; MIT, credits in
# engine-gen/CREDITS-DMXOPL.md) plus the Sonivox bank of engine-gen/hyb_banks_public.c, whose empty DMXOPL arrays are renamed at compile
# time so that the DMXOPL-only file supplies them (both files unchanged from FM1). Apogee (engine-gen/hyb_banks_apogee.c) is always built in.
set(FM_HYB_BANKS "")
set(_fm_priv_defs "")
set(_fm_unsettled 0)   # outside the private block, else the public tree passes FMSYNTH_UNSETTLED_BANKS= (empty) and does not compile
if(FM_HYB_BANKS STREQUAL "")
  set(FM_HYB_BANKS "${FM_DIR}/engine-gen/hyb_banks_public.c" "${FM_DIR}/engine-gen/dmxopl-public.c")
  set_source_files_properties("${FM_DIR}/engine-gen/hyb_banks_public.c" PROPERTIES COMPILE_DEFINITIONS
      "g_hyb_dmx_data=g_hyb_dmx_unused_data;g_hyb_dmx_prog=g_hyb_dmx_unused_prog;g_hyb_dmx_drum=g_hyb_dmx_unused_drum")
endif()
message(STATUS "FM bank files: ${FM_HYB_BANKS}")
list(APPEND FM_ENGINE_SOURCES "${FM_DIR}/engine-gen/hyb_banks_apogee.c")
if(TRUE)
  list(FILTER FM_ENGINE_SOURCES EXCLUDE REGEX "/(gm/gm_hyb|presets/preset_factory)\\.c$")
  list(APPEND FM_ENGINE_SOURCES "${CMAKE_CURRENT_LIST_DIR}/fm_gm_hyb_private.c")
  list(APPEND FM_ENGINE_SOURCES "${CMAKE_CURRENT_LIST_DIR}/../fm-common/fm_preset_factory_file.c")   # preset_factory.c with the DX7 voices of a file in front
  set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/fm_gm_hyb_private.c" PROPERTIES COMPILE_DEFINITIONS "${_fm_priv_defs}")
endif()
list(APPEND FM_ENGINE_SOURCES
  "${FM_HYB_BANKS}"
  "${FM_DIR}/port/fmx_rate.c"
  "${FM_DIR}/port/port_stubs.c"
  "${FM_DIR}/port/fmsynth.c")

add_library(midibn_fm_engine STATIC ${FM_ENGINE_SOURCES})
target_include_directories(midibn_fm_engine PUBLIC "${FM_DIR}/port")
target_include_directories(midibn_fm_engine PRIVATE
  "${FM_DIR}/engine/src" "${FM_DIR}/engine/src/core" "${FM_DIR}/engine/src/gm/bank" "${FM_DIR}/engine/src/gm/hyb")
# drop 2's fmx_port.h maps the GCC forms for Microsoft's compiler itself (__attribute__, the __asm__ barrier, __atomic),
# so this project's fm_msvc_compat.h is no longer force-included (kept in the tree for older engine copies). The weak-copy patch above
# is still needed: with __attribute__ gone, main_loop.c's stub bridge_task() would clash with port/fmsynth.c's real one.
target_compile_options(midibn_fm_engine PRIVATE "/FI${FM_DIR}/port/fmx_port.h" "/FI${CMAKE_CURRENT_LIST_DIR}/fm_msvc_compat.h" /O2 /W0)
# (project decision, FM optimisation item 2): whole-program optimisation for the FM engine only. /GL on the engine's objects lets
# the ~30 small per-message functions inline across files; /LTCG goes to everything that links the library (the programs and the FM
# tests), so only objects built with /GL are code-generated at link time. Same sound (fm-engine h32 unchanged). The XP IA32 build already has /GL everywhere (v2/CMakeLists.txt).
option(MIDIBN_FM_LTCG "FM engine: whole-program optimisation (/GL, /LTCG); OFF only to compare" ON)
if(MIDIBN_FM_LTCG)
target_compile_options(midibn_fm_engine PRIVATE $<$<NOT:$<CONFIG:Debug>>:/GL>)
target_link_options(midibn_fm_engine INTERFACE $<$<NOT:$<CONFIG:Debug>>:/LTCG>)
set_target_properties(midibn_fm_engine PROPERTIES STATIC_LIBRARY_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:/LTCG>")
endif()
# The PC profile (FM1 drop 1/2, blueprint 4.2): one-thread calls, no message limit, fmsynth_set/_event/_block_frames, restart. PUBLIC:
# fmsynth.h shows the PC calls only with it, so the player's output and the tests see the same API as the library.
target_compile_definitions(midibn_fm_engine PUBLIC FMSYNTH_PC_PROFILE=1)
# (project decision of 12-11): FMSYNTH_QUEUE_ONE_THREAD=1 leaves the engine queue's memory barriers out (sound
# bit-identical). Safe only while no two engine calls overlap and cross-thread hand-overs go through a lock (fmsynth.h, README). OFF = the
# default (barriers kept) until the 386/486/Pentium side-by-side measurement decides.
option(MIDIBN_FM_QUEUE_ONE_THREAD "FM engine: leave the event queue's memory barriers out (FMSYNTH_QUEUE_ONE_THREAD=1); needs one engine call at a time" OFF)
if(MIDIBN_FM_QUEUE_ONE_THREAD)
  target_compile_definitions(midibn_fm_engine PUBLIC FMSYNTH_QUEUE_ONE_THREAD=1)
endif()
# the voice pool (project decision of 11-28). VOICE_MAX is
# the engine's pool (its build option for the PC package, at most 254); FMX_VOICE_CAP_MAX is the voice-limit setting's maximum. The
# engine's own default limit stays its table value (32), so the offline test's fingerprint is unchanged; the player sets its own
# default (64, fm_win_output.cpp) right after each start.
# (project decision of 11-30, "FM voice maximum raised to 65,535 once FM1 reports the engine commit ...; default stays 64"):
# the FM1 project's wide pool. Above 254 the engine reserves memory for the limit at run time (vp_idx.h, fmsynth_voice_pool(); about 479
# bytes per voice on x64) and fmsynth_set_voice_limit() returns -3 when it is refused (fm_win_output.cpp keeps the old limit).
set(MIDIBN_FM_VOICE_MAX 65535 CACHE STRING "FM engine: the voice pool (1..65535; above 254 reserved at run time; the voice-limit setting goes up to it)")
target_compile_definitions(midibn_fm_engine PRIVATE FMX_RUNTIME_RATE=1 FMSYNTH_UNSETTLED_BANKS=${_fm_unsettled} _CRT_SECURE_NO_WARNINGS
  VOICE_MAX=${MIDIBN_FM_VOICE_MAX}u FMX_VOICE_CAP_MAX=${MIDIBN_FM_VOICE_MAX})
if(_fm_unsettled)
  target_include_directories(midibn_fm_engine PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../private-banks")
endif()
if(MIDIBN_FM_VOICE_MAX GREATER 254)
  target_compile_definitions(midibn_fm_engine PUBLIC MIDIBN_FM_WIDE_POOL=1)   # fm_voice_keep.h: the engine's vp_cnt_t is two bytes
endif()
# midibn-fm-bigpool-test: the voice limit at 1,024 and 65,535 and back, and a refused reservation (-3). It needs its own
# copy of the engine whose port/fmsynth.c calls a test allocator (tests/fm_bigpool_engine.c), so it can refuse memory on request.
set(FM_COMMON_DIR "${CMAKE_CURRENT_LIST_DIR}/../fm-common")   # FmCore and the shared FM headers
set(_fm_bp_sources ${FM_ENGINE_SOURCES})
list(FILTER _fm_bp_sources EXCLUDE REGEX "/port/fmsynth\\.c$")
add_library(midibn_fm_engine_bp STATIC ${_fm_bp_sources} "${CMAKE_CURRENT_LIST_DIR}/tests/fm_bigpool_engine.c")
foreach(_p INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS INTERFACE_INCLUDE_DIRECTORIES INTERFACE_COMPILE_DEFINITIONS INTERFACE_LINK_OPTIONS STATIC_LIBRARY_OPTIONS)
  get_target_property(_v midibn_fm_engine ${_p})
  if(_v)
    set_target_properties(midibn_fm_engine_bp PROPERTIES ${_p} "${_v}")
  endif()
endforeach()
add_executable(midibn-fm-bigpool-test "${CMAKE_CURRENT_LIST_DIR}/tests/fm_bigpool_test.c")
target_include_directories(midibn-fm-bigpool-test PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${FM_COMMON_DIR}" "${FM_DIR}/test")
target_compile_definitions(midibn-fm-bigpool-test PRIVATE FMX_RATE_HZ=${MIDIBN_FM_RATE_HZ}u _CRT_SECURE_NO_WARNINGS)
target_link_libraries(midibn-fm-bigpool-test PRIVATE midibn_fm_engine_bp)
if(MIDIBN_XP)
  target_link_options(midibn-fm-bigpool-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# ---- offline tests (nothing is played, no window) ----
# midibn-fm-engine-test: the package's own test; at 44,100 Hz its fingerprint must equal the FM-1 firmware's host build
#   (h32=094a54c96c308de2 since FM1 9490c65; FM1, 10 Dec 2026: "GM System On" now acts when any channel is on a General MIDI set,
#   firmware/src/gm/gm.c:470; before that 0795322d497ab2cc, FM1 handover/port-anyrate.md; since 25 Dec 2026 debc8bdfee02ada4: reverb and delay start off). midibn-fm-render-wav <out.wav>: a short generated song as a WAV file to listen to.
add_executable(midibn-fm-engine-test "${FM_DIR}/test/test_fmsynth.c")
# midibn-fm-loadclk-test: the package's own load-clock test (test_loadclk.c): no clock = the governor never acts and the
#   song is bit-identical; a slow fake clock makes it shed voices; setting 0x0401 = 0 keeps the output bit-identical even with that clock.
add_executable(midibn-fm-loadclk-test "${FM_DIR}/test/test_loadclk.c")
target_include_directories(midibn-fm-loadclk-test PRIVATE "${FM_DIR}/engine/src")   # it reads the engine's g_gov (governor/governor.h)
target_compile_definitions(midibn-fm-loadclk-test PRIVATE VOICE_MAX=${MIDIBN_FM_VOICE_MAX}u FMX_VOICE_CAP_MAX=${MIDIBN_FM_VOICE_MAX})   # the engine's pool size: g_gov's width (vp_cnt_t) and the VOICE_MAX it compares with
# midibn-fm-reset-test: the package's own restart test (test_reset.c, FM1 334c580): the default song after fmsynth_reset or
#   shutdown + init, following other cases (GM SOUNDS, part banks, drum stereo ...), equals a fresh start, at 44,100 and 48,000 Hz.
add_executable(midibn-fm-reset-test "${FM_DIR}/test/test_reset.c")
target_compile_definitions(midibn-fm-reset-test PRIVATE FMSYNTH_UNSETTLED_BANKS=${_fm_unsettled})   # the engine's own value (private banks: 1)
# midibn-fm-prograce-test: the package's test_prograce.c: of two program changes shortly after each other the second stays.
add_executable(midibn-fm-prograce-test "${FM_DIR}/test/test_prograce.c")
target_include_directories(midibn-fm-prograce-test PRIVATE "${FM_DIR}/engine/src" "${FM_DIR}/engine/src/core")
target_compile_definitions(midibn-fm-prograce-test PRIVATE VOICE_MAX=${MIDIBN_FM_VOICE_MAX}u FMX_VOICE_CAP_MAX=${MIDIBN_FM_VOICE_MAX})
# midibn-fm-pcq-test: the package's test_pcq.c: the three render fingerprints (printed; equal with and without
#   MIDIBN_FM_QUEUE_ONE_THREAD) and fmsynth_auto_limit() (idle, a slow fake clock sheds, setting 0x0401 = 0 gives the full cap again).
add_executable(midibn-fm-pcq-test "${FM_DIR}/test/test_pcq.c")
target_include_directories(midibn-fm-pcq-test PRIVATE "${FM_DIR}/engine/src")   # governor/governor.h
target_compile_definitions(midibn-fm-pcq-test PRIVATE VOICE_MAX=${MIDIBN_FM_VOICE_MAX}u FMX_VOICE_CAP_MAX=${MIDIBN_FM_VOICE_MAX})
add_executable(midibn-fm-render-wav "${CMAKE_CURRENT_LIST_DIR}/tests/fm_render_wav.c")
# midibn-fm-oplimit-test: the Operator limit (0x0809) on every General MIDI program and drum in the three sound sets: no limit may silence a note.
add_executable(midibn-fm-oplimit-test "${CMAKE_CURRENT_LIST_DIR}/tests/fm_oplimit_test.c")
# midibn-fm-opl-test: fingerprints of the DMXOPL set (public set or private bank, by build kind) and the Apogee set (OPL sounds).
add_executable(midibn-fm-opl-test "${CMAKE_CURRENT_LIST_DIR}/tests/fm_opl_fingerprint_test.c")
# midibn-fm-voices-test: the 254-voice pool and the player's limit (64) after GM/GS/XG resets and an engine settings reset.
add_executable(midibn-fm-voices-test "${CMAKE_CURRENT_LIST_DIR}/tests/fm_voices_test.c")
target_include_directories(midibn-fm-voices-test PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${FM_COMMON_DIR}")
# midibn-fm-shadow-test: the channel state a sample-rate change replays (fm_channel_shadow.h); nothing dropped.
add_executable(midibn-fm-shadow-test "${CMAKE_CURRENT_LIST_DIR}/tests/fm_shadow_test.cpp")
target_include_directories(midibn-fm-shadow-test PRIVATE "${FM_COMMON_DIR}")   # the header FmCore uses (an old copy here was tested before)
if(MIDIBN_XP)
  target_link_options(midibn-fm-shadow-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
foreach(_t midibn-fm-engine-test midibn-fm-loadclk-test midibn-fm-reset-test midibn-fm-prograce-test midibn-fm-pcq-test midibn-fm-render-wav midibn-fm-oplimit-test midibn-fm-voices-test midibn-fm-opl-test)
  target_include_directories(${_t} PRIVATE "${FM_DIR}/test")
  target_compile_definitions(${_t} PRIVATE FMX_RATE_HZ=${MIDIBN_FM_RATE_HZ}u _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(${_t} PRIVATE midibn_fm_engine)
  if(MIDIBN_XP)
    target_link_options(${_t} PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endforeach()
# the sound sets this build is made with (bit = selector), so a set that is missing from the program fails the two tests
set(_fm_expected_sets 9)   # DMXOPL and Apogee: every build
if(MIDIBN_FM_DMX_ORIG)
  math(EXPR _fm_expected_sets "${_fm_expected_sets} + 2")
endif()
if(MIDIBN_FM_DMX_NEW)
  math(EXPR _fm_expected_sets "${_fm_expected_sets} + 4")
endif()
if(MIDIBN_FM_FRD)
  math(EXPR _fm_expected_sets "${_fm_expected_sets} + 16")
endif()
target_compile_definitions(midibn-fm-opl-test PRIVATE MIDIBN_FM_EXPECTED_SETS=${_fm_expected_sets})

# ---- the player output "Built-in synth (FM)" (fm_win_output.cpp): linked into the player ----
# the platform-neutral part (FmCore, v2/synths/fm-common) is its own library, shared with Linux and Android; the
# Windows shell (fm_win_output.cpp) adds the sound output, the clocks and the settings file.
add_library(midibn_fm_core STATIC "${FM_COMMON_DIR}/fm_core.cpp" "${FM_COMMON_DIR}/fm_bank_file.cpp")
target_include_directories(midibn_fm_core PUBLIC "${FM_COMMON_DIR}")
target_compile_definitions(midibn_fm_core PRIVATE MIDIBN_FM_DEFAULT_RATE_HZ=${MIDIBN_FM_RATE_HZ} _CRT_SECURE_NO_WARNINGS)
if(NOT MIDIBN_PUBLIC_RELEASE)   # the private entries of fm_core.cpp exist only in non-release Windows builds
  target_compile_definitions(midibn_fm_core PRIVATE MIDIBN_FM_PRIVATE_BANKS=1)
endif()
target_link_libraries(midibn_fm_core PUBLIC midibn_core midibn_fm_engine)
add_library(midibn_synth_fm_win STATIC "${CMAKE_CURRENT_LIST_DIR}/fm_win_output.cpp")
target_include_directories(midibn_synth_fm_win PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(midibn_synth_fm_win PRIVATE MIDIBN_FM_DEFAULT_RATE_HZ=${MIDIBN_FM_RATE_HZ} _CRT_SECURE_NO_WARNINGS)
target_link_libraries(midibn_synth_fm_win PUBLIC midibn_synth_common midibn_fm_core midibn_fm_engine)
if(MIDIBN_XP)
  target_compile_options(midibn_fm_core PRIVATE /Zc:twoPhase-)
  target_compile_options(midibn_synth_fm_win PRIVATE /Zc:twoPhase-)
endif()
# midibn-fm-port-wav-test: FmCore::offline_render of the same cases as the probe below, with a headless shell; built
# on every platform, its SHA-256 per case must equal Windows' ("WAV-identical").
add_executable(midibn-fm-port-wav-test "${FM_COMMON_DIR}/tests/fm_port_wav_test.cpp")
target_include_directories(midibn-fm-port-wav-test PRIVATE "${FM_COMMON_DIR}/tests")
target_link_libraries(midibn-fm-port-wav-test PRIVATE midibn_fm_core midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-port-wav-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
else()   # the XP build runs on another machine: its lines are only printed
target_compile_definitions(midibn-fm-port-wav-test PRIVATE "MIDIBN_FM_PORT_EXPECTED=\"${FM_COMMON_DIR}/../../android/fm-port-wav-expected.txt\"")
endif()
target_link_libraries(midibn-win32 PRIVATE midibn_synth_fm_win)
# MIDIBN_FM_OUTPUT: synth_page.cpp offers "Built-in synth (FM)" only with it (every Windows build, public ones too since an earlier change)
target_compile_definitions(midibn-win32 PRIVATE MIDIBN_FM_OUTPUT=1)
# midibn-fm-meter-test: the level meter's measuring; see the test
add_executable(midibn-fm-meter-test "${FM_COMMON_DIR}/tests/fm_meter_test.cpp")
target_link_libraries(midibn-fm-meter-test PRIVATE midibn_fm_core midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-meter-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-limiter-test: the limiter on the sound handed out; see the test
add_executable(midibn-fm-limiter-test "${FM_COMMON_DIR}/tests/fm_limiter_test.cpp")
target_link_libraries(midibn-fm-limiter-test PRIVATE midibn_fm_core midibn_fm_engine midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-limiter-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-bank-file-test: the readers of FM banks from files, and the engine playing one
add_executable(midibn-fm-bank-file-test "${FM_COMMON_DIR}/tests/fm_bank_file_test.cpp")
target_link_libraries(midibn-fm-bank-file-test PRIVATE midibn_fm_core midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-bank-file-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-first-notes-test: see the test
add_executable(midibn-fm-first-notes-test "${FM_COMMON_DIR}/tests/fm_first_notes_test.cpp")
target_link_libraries(midibn-fm-first-notes-test PRIVATE midibn_fm_core midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-first-notes-test PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# midibn-fm-simpler-notes-tests: simpler new notes under load only while the automatic voice limit is on; see the test
add_executable(midibn-fm-simpler-notes-tests "${FM_COMMON_DIR}/tests/fm_simpler_notes_tests.cpp")
target_link_libraries(midibn-fm-simpler-notes-tests PRIVATE midibn_fm_core midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-simpler-notes-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# midibn-fm-held-back-tests: lateness and lost notes in dense passages with the automatic voice limit, on a made-up clock;
# the "before" one has the rule from before 24 Dec 2026. Each compiles its own fm_core.cpp (the engine calls are counted).
foreach(_t midibn-fm-held-back-tests midibn-fm-held-back-before-tests)
  add_executable(${_t} "${FM_COMMON_DIR}/tests/fm_held_back_tests.cpp")
  target_link_libraries(${_t} PRIVATE midibn_fm_core midibn_core)
  if(MIDIBN_XP)
    target_link_options(${_t} PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endforeach()
target_compile_definitions(midibn-fm-held-back-before-tests PRIVATE FM_RULE_BEFORE=1)

# midibn-fm-port-wav-probe: the output's own offline render, hashed per case (tests/fm_port_cases.h); equal before and
# after the move to fm-common.
add_executable(midibn-fm-port-wav-probe "${CMAKE_CURRENT_LIST_DIR}/tests/fm_port_wav_probe.cpp")
# midibn-fm-group-tests: the send group listed in one step against one message at a time: the same list, counters and
# sound in every "When full" choice; with "bench" a silent measurement of the sender's speed and the backlog.
add_executable(midibn-fm-group-tests "${CMAKE_CURRENT_LIST_DIR}/tests/fm_group_test.cpp")
target_link_libraries(midibn-fm-group-tests PRIVATE midibn_synth_fm_win midibn_core psapi)
target_compile_definitions(midibn-fm-group-tests PRIVATE PSAPI_VERSION=1)   # the bench's memory reading (test only), from psapi.dll as on XP
if(MIDIBN_XP)
  target_link_options(midibn-fm-group-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-review-tests: a Sound buffer or Sample rate change while playing, the state a rate change gives back, the late rule.
add_executable(midibn-fm-review-tests "${FM_COMMON_DIR}/tests/fm_review_test.cpp")
target_link_libraries(midibn-fm-review-tests PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-review-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# the playback device is taken away and comes back (a fake device: no sound card, no sound)
add_executable(midibn-fm-lost-device-tests "${CMAKE_CURRENT_LIST_DIR}/tests/fm_lost_device_test.cpp")
target_link_libraries(midibn-fm-lost-device-tests PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-lost-device-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-door-tests: the sender's late-message door (fm_door.h, FmCore::door_once) against the list without it.
add_executable(midibn-fm-door-tests "${CMAKE_CURRENT_LIST_DIR}/tests/fm_door_test.cpp")
target_link_libraries(midibn-fm-door-tests PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-door-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
target_include_directories(midibn-fm-port-wav-probe PRIVATE "${FM_COMMON_DIR}/tests")
target_link_libraries(midibn-fm-port-wav-probe PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-port-wav-probe PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-oplimit-identity-probe: MIDI files (harness fixtures) rendered offline with a stored Operator limit, one SHA-256 each; two builds compared line by line.
add_executable(midibn-fm-oplimit-identity-probe "${CMAKE_CURRENT_LIST_DIR}/tests/fm_oplimit_identity_probe.cpp")
target_include_directories(midibn-fm-oplimit-identity-probe PRIVATE "${FM_COMMON_DIR}/tests")
target_link_libraries(midibn-fm-oplimit-identity-probe PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-oplimit-identity-probe PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
if(TRUE)   # fm_altbank_select() always exists (Apogee's lookup)
  if(MIDIBN_FM_DMX_ORIG)
    target_compile_definitions(midibn-win32 PRIVATE MIDIBN_FM_DMX_ORIG=1)
    target_compile_definitions(midibn_fm_core PRIVATE MIDIBN_FM_DMX_ORIG=1)
  endif()
  if(MIDIBN_FM_DMX_NEW)
    target_compile_definitions(midibn-win32 PRIVATE MIDIBN_FM_DMX_NEW=1)
    target_compile_definitions(midibn_fm_core PRIVATE MIDIBN_FM_DMX_NEW=1)
  endif()
  if(MIDIBN_FM_FRD)
    target_compile_definitions(midibn-win32 PRIVATE MIDIBN_FM_FRD=1)
    target_compile_definitions(midibn_fm_core PRIVATE MIDIBN_FM_FRD=1)
  endif()
endif()
# midibn-fm-flood-tests: FmCore::test_flood, full and lighter 16 (the 386's), on the Windows build.
add_executable(midibn-fm-flood-tests "${CMAKE_CURRENT_LIST_DIR}/tests/fm_flood_test.cpp")
target_link_libraries(midibn-fm-flood-tests PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-flood-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# midibn-fm-selftest-cost (P21-386HANG3): the FM engine self-tests' frames and messages, with a 386 estimate.
add_executable(midibn-fm-selftest-cost "${CMAKE_CURRENT_LIST_DIR}/tests/fm_selftest_cost_test.cpp")
target_link_libraries(midibn-fm-selftest-cost PRIVATE midibn_synth_fm_win midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-fm-selftest-cost PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
