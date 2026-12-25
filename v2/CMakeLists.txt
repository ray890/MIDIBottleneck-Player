# MIDIBottleneck Player v2 (private).
#
# Modern Windows:  cmake -S v2 -B v2/out/builds/build-x64 -G "Visual Studio 17 2022" -A x64 -T v143
#                  cmake -S v2 -B v2/out/builds/build-x86 -G "Visual Studio 17 2022" -A Win32 -T v143
# Windows XP:      cmake -S v2 -B v2/out/builds/build-xp -G "Visual Studio 17 2022" -A Win32 -T v141_xp -DMIDIBN_XP=ON
# XP, any x86 (plain x86 code, SSE2 copies of the Analysis projections chosen at run time; the XP package build):
#                  cmake -S v2 -B v2/out/builds/build-xp-ia32 -G "Visual Studio 17 2022" -A Win32 -T v141_xp -DMIDIBN_XP=ON -DMIDIBN_XP_IA32=ON
# See BUILDING.md.
cmake_minimum_required(VERSION 3.20)
if(WIN32)
  project(midibn_v2 LANGUAGES C CXX RC)   # C: the vendored Sonivox synthesizer (built into the Windows players)
else()
  project(midibn_v2 LANGUAGES C CXX)   # Linux: the portable core and its tests (see BUILDING.md); C: the vendored Sonivox synthesizer
endif()

option(MIDIBN_XP "Build the Windows XP SP3 x86 variant (requires the v141_xp toolset)" OFF)
option(MIDIBN_PORTABLE_LINUX "Linux: link libstdc++ and libgcc statically so the programs run on other distributions (the self-test package, v2/tools/package-linux-selftest.sh). No effect on Windows" OFF)
option(MIDIBN_XP_IA32 "XP variant for processors without SSE2: compile with /arch:IA32 (only with MIDIBN_XP=ON)" OFF)
option(MIDIBN_STORED_MICROS "Store each event's time (14 bytes per event, the stage-3 form of P21-REC14) instead of computing it from its tick and the tempo map (10 bytes, P21-REC10; the default). For timing comparisons only" OFF)
if(MIDIBN_STORED_MICROS)
  add_compile_definitions(MIDIBN_STORED_MICROS=1)
endif()
option(MIDIBN_PUBLIC_RELEASE "Public release build of the player: leaves out the names of private-only outputs in window text and refuses the private build options. Since MIDIBottleneck Synth is public (11-20, P19-PUBPROV) its KDMAPI bridge is found and offered exactly as in test builds. Default OFF. tools/build-player.ps1 sets it for release builds" OFF)
if(MIDIBN_PUBLIC_RELEASE)
  add_compile_definitions(MIDIBN_PUBLIC_RELEASE=1)
endif()


set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static runtime so executables are self-contained (required for XP).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(WIN32 AND NOT MSVC)
  message(FATAL_ERROR "On Windows only MSVC is supported.")
endif()

if(NOT WIN32)
  # Linux (GCC or Clang): the portable core, the virtual platform, the engine harness and the tests and tools that
  # need no Win32. The Windows-only targets are not defined.
  if(MIDIBN_XP OR MIDIBN_XP_IA32)
    message(FATAL_ERROR "The XP options are only valid on Windows.")
  endif()
  add_compile_options(-Wall -Wextra)
  if(MIDIBN_PORTABLE_LINUX)
    # glibc, GTK 3 and ALSA stay dynamic (the distribution supplies them); only the C++ runtime is carried along.
    add_link_options(-static-libstdc++ -static-libgcc)
  endif()
  find_package(Threads REQUIRED)
  set(MIDIBN_PLATFORM midibn_platform_linux)
else()
  set(MIDIBN_PLATFORM midibn_platform_win32)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc)
  add_compile_definitions(UNICODE _UNICODE NOMINMAX PSAPI_VERSION=1)
endif()

if(NOT WIN32)
  # (no Windows version macros)
elseif(MIDIBN_XP)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "The XP build is x86 only (-A Win32).")
  endif()
  add_compile_definitions(_WIN32_WINNT=0x0501 WINVER=0x0501 MIDIBN_XP_BUILD=1)
  # XP lacks the support MSVC's thread-safe static initialisation needs.
  add_compile_options(/Zc:threadSafeInit-)
  if(MIDIBN_XP_IA32)
    # Plain 32-bit x86 code generation: no SSE or SSE2 instructions in our code (x87 floating point), except the SSE2
    # copies chosen at run time (below).
    add_compile_options(/arch:IA32)
    add_compile_definitions(MIDIBN_XP_IA32_BUILD=1)
    # Whole-program optimisation (/GL + /LTCG) for the XP release build only: about 6 % faster loading and playback
    # processing in this build, none in x64 (prompt 010 measurement; DD register).
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    # a linker map beside every program, for the SSE guard (v2/tools/check-ia32-no-sse.ps1); no code change.
    add_link_options(/MAP)
  endif()
else()
  if(MIDIBN_XP_IA32)
    message(FATAL_ERROR "MIDIBN_XP_IA32 is only valid together with MIDIBN_XP=ON.")
  endif()
  add_compile_definitions(_WIN32_WINNT=0x0601 WINVER=0x0601)
endif()

# DD-059: code that is not on a hot path (the window code, the application layer behind it, text formatting) is compiled
# for size (/O1); the engine, the models, the loader, the indexes, the Analysis scan and track routing keep /O2. The later
# /O1 overrides the /O2 of the Release configuration (compiler note D9025, silenced).
set(MIDIBN_SIZE_OPTIMISED_SOURCES
  core/src/app/channel_catalog.cpp
  core/src/app/channel_editor.cpp
  core/src/app/channel_grid.cpp
  core/src/app/channel_presets.cpp
  core/src/app/channel_session.cpp
  core/src/app/effective_speed.cpp
  core/src/app/settings_store.cpp
  core/src/app/help_text.cpp
  core/src/app/player_controller.cpp
  core/src/app/rate_model.cpp
  core/src/app/routing_dialog_model.cpp
  core/src/app/routing_plain_view.cpp
  core/src/app/statistics.cpp
  core/src/app/ui_mappings.cpp
  core/src/format/display_format.cpp
  core/src/format/net_format.cpp
  core/src/overrides/override_snapshot.cpp
  core/src/routing/route_plan_view.cpp
  frontends/win32/analysis_window.cpp
  frontends/win32/channel_grid.cpp
  frontends/win32/channels_window.cpp
  frontends/win32/controls.cpp
  frontends/win32/controls_input.cpp
  frontends/win32/dialogs.cpp
  frontends/win32/display_pacer.cpp
  frontends/win32/glue.cpp
  frontends/win32/lane_grid.cpp
  frontends/win32/main.cpp
  frontends/win32/main_window.cpp
  frontends/win32/routing_dialog.cpp
  frontends/win32/selftest.cpp
  frontends/win32/ui_common.cpp
  frontends/win32/workload_graph.cpp
  frontends/win32/inspection_table.cpp)
if(MSVC)
  set_source_files_properties(${MIDIBN_SIZE_OPTIMISED_SOURCES} PROPERTIES COMPILE_OPTIONS "/O1;/wd9025")
endif()

# Portable core: standard C++ only, no OS calls.
add_library(midibn_core STATIC
  core/src/app/player_controller.cpp
  core/src/app/live_input.cpp
  core/src/app/rate_model.cpp
  core/src/channel_index.cpp
  core/src/engine/channel_state.cpp
  core/src/engine/engine_ordered.cpp
  core/src/engine/engine_types.cpp
  core/src/engine/engine_worker.cpp
  core/src/engine/ordered_adapters.cpp
  core/src/engine/playback_engine.cpp
  core/src/event_store.cpp
  core/src/midi_loader.cpp
  core/src/zip_archive.cpp
  core/src/model_trace.cpp
  core/src/app/channel_catalog.cpp
  core/src/app/channel_editor.cpp
  core/src/app/channel_grid.cpp
  core/src/app/channel_presets.cpp
  core/src/app/channel_session.cpp
  core/src/models/delayed_note_off_gate.cpp
  core/src/models/model_base.cpp
  core/src/models/ordered_admission.cpp
  core/src/models/per_note_gate.cpp
  core/src/models/priority.cpp
  core/src/models/queue.cpp
  core/src/models/rate.cpp
  core/src/models/rate_gates.cpp
  core/src/models/replay_gates.cpp
  core/src/models/replay_analysis.cpp
  core/src/analysis/workload_analysis.cpp
  core/src/app/effective_speed.cpp
  core/src/app/settings_store.cpp
  core/src/app/help_text.cpp
  core/src/app/statistics.cpp
  core/src/app/statistics_tips.cpp
  core/src/app/ui_mappings.cpp
  core/src/format/display_format.cpp
  core/src/format/net_format.cpp
  core/src/overrides/override_snapshot.cpp
  core/src/app/analysis_cache.cpp
  core/src/app/analysis_format.cpp
  core/src/app/analysis_graph.cpp
  core/src/app/analysis_resolution.cpp
  core/src/app/analysis_summary.cpp
  core/src/app/analysis_view.cpp
  core/src/app/analysis_window_model.cpp
  core/src/routing/route_plan_view.cpp
  core/src/routing/track_routing.cpp
  core/src/app/routing_dialog_model.cpp
  core/src/app/routing_plain_view.cpp
  core/src/tempo_clock.cpp
  core/src/output/midi_output.cpp
  core/src/output/sysex_assembler.cpp
  core/src/output/usb_midi_packets.cpp
  core/src/output/synth_event_buffer.cpp
  core/src/sha256.cpp
  core/src/trace.cpp
  core/src/virtual_platform.cpp)
target_include_directories(midibn_core PUBLIC core/include)
# (project decision of 12-05): the vector note-run paths,
# only in the 64-bit x86 builds; their own file is the only one compiled for AVX2, and it runs only when CPUID says
# so (core/src/simd/note_run.h). Kept out of the source list above, which the Android build reads.
# The target, not the host: a Visual Studio generator reports the host's CMAKE_SYSTEM_PROCESSOR even for
# "-A ARM64", so the generator's platform is checked too.
set(_mb_target_x64 FALSE)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64)$")
  set(_mb_target_x64 TRUE)
  if(CMAKE_VS_PLATFORM_NAME AND NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
    set(_mb_target_x64 FALSE)
  elseif(CMAKE_GENERATOR_PLATFORM AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "^(x64|X64|x86_64|AMD64)$")
    set(_mb_target_x64 FALSE)
  endif()
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT MIDIBN_XP AND _mb_target_x64)
  target_sources(midibn_core PRIVATE core/src/simd/note_run_dispatch.cpp core/src/simd/note_run_avx2.cpp)
  target_compile_definitions(midibn_core PUBLIC MIDIBN_VECTOR_PATHS=1)
  target_include_directories(midibn_core PUBLIC core/src)
  if(MSVC)
    set_source_files_properties(core/src/simd/note_run_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
  else()
    set_source_files_properties(core/src/simd/note_run_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2")
  endif()
endif()

# (project decision of 12-10: one XP build, "for processors with SSE2 use those instructions"): the XP build stays
# /arch:IA32 and gains SSE2 copies of the Analysis queue and gate projections (the code measured slower without SSE2), chosen
# once at run time (core/src/sse2/sse2_bridge.h). The copies are compiled with /arch:SSE2 and without /GL, under their own
# namespace; the ia32-sse-guard target checks the linked programs for SSE instructions outside them.
if(MSVC AND MIDIBN_XP_IA32)
  set(MIDIBN_SSE2_COPY_SOURCES
    core/src/sse2/workload_analysis_sse2.cpp
    core/src/sse2/model_base_sse2.cpp
    core/src/sse2/queue_sse2.cpp
    core/src/sse2/per_note_gate_sse2.cpp
    core/src/sse2/delayed_note_off_gate_sse2.cpp
    core/src/sse2/rate_gates_sse2.cpp
    core/src/sse2/rate_sse2.cpp
    core/src/sse2/priority_sse2.cpp
    core/src/sse2/ordered_admission_sse2.cpp
    core/src/sse2/event_store_sse2.cpp
    core/src/sse2/tempo_clock_sse2.cpp)
  target_sources(midibn_core PRIVATE core/src/sse2/sse2_bridge.cpp ${MIDIBN_SSE2_COPY_SOURCES})
  set_source_files_properties(${MIDIBN_SSE2_COPY_SOURCES} PROPERTIES COMPILE_OPTIONS "/arch:SSE2;/GL-;/wd9025")
  set_source_files_properties(core/src/analysis/workload_analysis.cpp PROPERTIES COMPILE_DEFINITIONS MIDIBN_IA32_SSE2_COPIES=1)
  target_compile_definitions(midibn_core PUBLIC MIDIBN_IA32_SSE2_COPIES_BUILT=1)
  # Not part of ALL: after a build, `cmake --build <dir> --config Release --target ia32-sse-guard` fails when a program in the
  # output folder has SSE instructions outside the SSE2 copies.
  add_custom_target(ia32-sse-guard
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/check-ia32-no-sse.ps1"
            -Dir "$<TARGET_FILE_DIR:midibn-perf>"
    COMMENT "Checking the IA32 programs for SSE instructions outside the SSE2 copies"
    VERBATIM)
endif()

# v1's .NET decimal arithmetic, emulated bit for bit. Not part of the product: event times use exact integer
# arithmetic (DD-020). Kept only as the test oracle that measures the new clock against the .NET decimal vectors.
add_library(midibn_decimal_oracle STATIC core/src/net_decimal.cpp)
target_include_directories(midibn_decimal_oracle PUBLIC core/include)

if(NOT WIN32)
# Linux platform layer (Milestone 8, stages 3 and 4): file system, clock, events, waiter and threads over POSIX; the
# ALSA sequencer output and the capability report when the ALSA development files are installed (libasound2-dev).
find_package(ALSA)
add_library(midibn_platform_linux STATIC platform/linux/linux_platform.cpp)
target_include_directories(midibn_platform_linux PUBLIC platform/linux)
target_link_libraries(midibn_platform_linux PUBLIC midibn_core Threads::Threads)
target_link_libraries(midibn_core PUBLIC Threads::Threads)
if(ALSA_FOUND)
  target_sources(midibn_platform_linux PRIVATE
    platform/linux/alsa_midi_output.cpp
    platform/linux/alsa_midi_input.cpp
    platform/linux/alsa_seq.cpp
    platform/linux/linux_capability.cpp)
  target_include_directories(midibn_platform_linux PUBLIC ${ALSA_INCLUDE_DIRS})
  target_link_libraries(midibn_platform_linux PUBLIC ${ALSA_LIBRARIES})
  target_compile_definitions(midibn_platform_linux PUBLIC MIDIBN_HAVE_ALSA=1)
endif()
else()
# Win32 platform layer.
add_library(midibn_platform_win32 STATIC
  platform/win32/kdmapi_midi_output.cpp
  platform/win32/midi_driver_discovery.cpp
  platform/win32/win32_platform.cpp
  platform/win32/thread_report.cpp
  platform/win32/win32_timing.cpp
  platform/win32/winmm_direct_output.cpp
  platform/win32/winmm_midi_input.cpp
  platform/win32/winmm_midi_output.cpp)
target_include_directories(midibn_platform_win32 PUBLIC platform/win32)
target_link_libraries(midibn_platform_win32 PUBLIC midibn_core psapi winmm version advapi32)
endif()

# Deterministic lock-step engine services for tests (standard C++ threads;
# no OS calls of its own).
add_library(midibn_platform_virtual STATIC
  platform/virtual/lockstep_services.cpp)
target_include_directories(midibn_platform_virtual PUBLIC platform/virtual)
target_link_libraries(midibn_platform_virtual PUBLIC midibn_core)

# Engine comparison harness (Milestone 5, Group E): the C++ twin of the v1 reference
# harness's rendezvous spike (lock-step services, scenario parser/binder/runner). It measures every difference
# from v1's recordings; differences must be explained by the improvement register's rules.
add_library(midibn_engine_harness STATIC
  harness/engine/lockstep_scheduler.cpp
  harness/engine/scenario_binder.cpp
  harness/engine/scenario_file.cpp
  harness/engine/scenario_runner.cpp)
target_include_directories(midibn_engine_harness PUBLIC harness/engine)
target_link_libraries(midibn_engine_harness PUBLIC midibn_core)

function(midibn_tool name source)
  add_executable(${name} ${source})
  target_include_directories(${name} PRIVATE tools)
  target_link_libraries(${name} PRIVATE ${MIDIBN_PLATFORM})
  if(MIDIBN_XP)
    # Mark the executable as runnable on Windows XP (subsystem version 5.01).
    target_link_options(${name} PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endfunction()

midibn_tool(midibn-dump tools/dump_main.cpp)
if(WIN32)
# test-only idle sender for the synth app's connected-idle CPU measurement.
if(NOT MIDIBN_XP)
  midibn_tool(midibn-bridge-idle tools/bridge_idle_main.cpp)
endif()
# Direct WinMM driver access check (DD-085): the Windows 11 check package and the XP self-test run this.
midibn_tool(midibn-direct-check tools/direct_check_main.cpp)
target_link_libraries(midibn-direct-check PRIVATE winmm advapi32)
if(MIDIBN_XP)
  # The XP self-test package carries this program next to the self-test programs.
  if(MIDIBN_XP_IA32)
    set_target_properties(midibn-direct-check PROPERTIES OUTPUT_NAME v2-xp-direct-check-ia32)
  else()
    set_target_properties(midibn-direct-check PROPERTIES OUTPUT_NAME v2-xp-direct-check)
  endif()
endif()
# Large-address check (DD-114): fills the low 2 GB of address space, then opens a chosen output and sends silent messages
# from memory above 2 GB. Default path "none" and "fake-direct" open no device. Marked large-address-aware below.
midibn_tool(midibn-large-address-probe tools/large_address_probe_main.cpp)
target_link_libraries(midibn-large-address-probe PRIVATE winmm advapi32)
# Thread report (read-only; opens an output with only silent messages): which threads an output path creates in our
# process and at which priority. The XP self-test package carries it.
midibn_tool(midibn-thread-report tools/thread_report_main.cpp)
# Help text dump (one platform's markup to a file; for before/after hashes of the Help wording).
midibn_tool(midibn-help-dump tools/help_dump_main.cpp)
midibn_tool(midibn-ui-words-java tools/ui_words_java_main.cpp)   # writes android/words/.../UiWords.java from core/include/midibn/app/ui_words.def
target_link_libraries(midibn-thread-report PRIVATE winmm advapi32)
if(MIDIBN_XP)
  if(MIDIBN_XP_IA32)
    set_target_properties(midibn-thread-report PROPERTIES OUTPUT_NAME v2-xp-thread-report-ia32)
  else()
    set_target_properties(midibn-thread-report PROPERTIES OUTPUT_NAME v2-xp-thread-report)
  endif()
endif()
# KDMAPI provider search check (DD-119): read-only; says WHERE OmniMIDI.dll would be found (nothing is loaded).
midibn_tool(midibn-kdmapi-check tools/kdmapi_check_main.cpp)
target_link_libraries(midibn-kdmapi-check PRIVATE winmm advapi32)
if(MIDIBN_XP)
  if(MIDIBN_XP_IA32)
    set_target_properties(midibn-kdmapi-check PROPERTIES OUTPUT_NAME v2-xp-kdmapi-check-ia32)
  else()
    set_target_properties(midibn-kdmapi-check PROPERTIES OUTPUT_NAME v2-xp-kdmapi-check)
  endif()
endif()
endif()
midibn_tool(midibn-parity tools/parity_main.cpp)
# Capability probe (measurements only): needs the multimedia and version libraries.
if(WIN32)
target_sources(midibn-parity PRIVATE tools/capability_probe.cpp)
target_link_libraries(midibn-parity PRIVATE winmm version)
endif()
target_link_libraries(midibn-parity PRIVATE midibn_decimal_oracle)
# The bit-exact engine comparison (also part of the XP self-test).
target_sources(midibn-parity PRIVATE tools/engine_compare.cpp tools/difference_rules.cpp)
target_link_libraries(midibn-parity PRIVATE midibn_engine_harness)
midibn_tool(midibn-engine-harness tools/engine_harness_main.cpp)
target_sources(midibn-engine-harness PRIVATE tools/engine_compare.cpp tools/difference_rules.cpp)
target_link_libraries(midibn-engine-harness PRIVATE midibn_engine_harness)
if(WIN32)   # uses the Windows sampling profiler
midibn_tool(midibn-perf tools/perf_main.cpp)
target_link_libraries(midibn-perf PRIVATE midibn_platform_virtual)
endif()
# The load as the player runs it (inspection pass, then parse), with the time of each (DD-055).
if(WIN32)   # times with QueryPerformanceFrequency
midibn_tool(midibn-load-flow tools/load_flow_main.cpp)
midibn_tool(midibn-load-scan tools/load_scan_main.cpp)
endif()
# How playback behaves on a PC with one or two logical processors, with and without the few-processor options.
if(WIN32)
  midibn_tool(midibn-few-cpu-measure tools/few_cpu_measure_main.cpp)
  if(MIDIBN_XP)   # also built for the XP self-test package (--auto: the silent few-processor measurement)
    if(MIDIBN_XP_IA32)
      set_target_properties(midibn-few-cpu-measure PROPERTIES OUTPUT_NAME v2-xp-few-cpu-ia32)
    else()
      set_target_properties(midibn-few-cpu-measure PROPERTIES OUTPUT_NAME v2-xp-few-cpu)
    endif()
  endif()
endif()
if(MIDIBN_XP)
  if(MIDIBN_XP_IA32)
    set_target_properties(midibn-parity PROPERTIES OUTPUT_NAME v2-xp-selftest-ia32)
  else()
    set_target_properties(midibn-parity PROPERTIES OUTPUT_NAME v2-xp-selftest)
  endif()
endif()

if(WIN32)
# The Windows player (Milestone 6): plain Win32, common controls v6 through the manifest.
add_executable(midibn-win32 WIN32
  frontends/win32/main.cpp
  frontends/win32/main_window.cpp
  frontends/win32/settings_file.cpp
  frontends/win32/synth_page.cpp
  frontends/win32/synth_form.cpp
  frontends/win32/sonivox_panel.cpp
  frontends/win32/synth_status_widget.cpp
  frontends/win32/midi_in_window.cpp
  frontends/win32/live_pages.cpp
  frontends/win32/output_paced_window.cpp
  frontends/win32/timer_mode_window.cpp
  frontends/win32/controls.cpp
  frontends/win32/controls_input.cpp
  frontends/win32/dialogs.cpp
  frontends/win32/glue.cpp
  frontends/win32/selftest.cpp
  frontends/win32/analysis_window.cpp
  frontends/win32/workload_graph.cpp
  frontends/win32/inspection_table.cpp
  frontends/win32/channels_window.cpp
  frontends/win32/channel_grid.cpp
  frontends/win32/routing_dialog.cpp
  frontends/win32/lane_grid.cpp
  frontends/win32/display_pacer.cpp
  frontends/win32/ui_common.cpp
  frontends/win32/midibn-win32.rc
  frontends/win32/midibn-win32.manifest)
target_include_directories(midibn-win32 PRIVATE frontends/win32)
# (on the XP toolset every program gets /Zc:twoPhase- from the block at the end of this file)
set(MIDIBN_WINDOW_SMOKE_TARGETS midibn-analysis-window-smoke midibn-channels-window-smoke midibn-routing-dialog-smoke)
target_link_libraries(midibn-win32 PRIVATE midibn_platform_win32 comdlg32 comctl32 shell32 ole32 oleaut32 user32 gdi32)
if(MIDIBN_XP)
  target_link_options(midibn-win32 PRIVATE /SUBSYSTEM:WINDOWS,5.01)
endif()

# DD-060: the 32-bit player and the two tools that load big files are large-address-aware: on a 64-bit Windows they get
# a 4 GiB address space instead of 2 GiB (on 32-bit Windows, 3 GiB with the /3GB boot option, else unchanged), so a
# bigger MIDI file fits. The self-test (midibn-parity) is left as it is: its capability report measures the plain case.
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  foreach(large_file_target midibn-win32 midibn-perf midibn-dump midibn-load-flow midibn-large-address-probe)
    target_link_options(${large_file_target} PRIVATE /LARGEADDRESSAWARE)
  endforeach()
endif()
include(synths/win-integrated/sonivox.cmake)   # Integrated Sonivox: "Built-in synth (Sonivox)" in every Windows player (project decision of 2026-10-31)
# The FM engine (FM-1 firmware synthesizer), its offline tests and the player output "Built-in synth (FM)", in every Windows build (user
# 11-30: "I decide now that it should be public"). Public builds carry only the public sound sets (fm.cmake, "Sound sets").
include(synths/win-integrated/fm.cmake)
# The "Choose the KDMAPI provider" window (every Windows player, XP too). Added here, before the private build copies the player's
# source list (private-synths.cmake reads midibn-win32's SOURCES when it is included); it was below that point and the private build
# failed to link (found at the end of prompt 016).
if(TARGET midibn-win32)
  target_sources(midibn-win32 PRIVATE frontends/win32/kdmapi_provider_dialog.cpp)
endif()
endif()


if(NOT WIN32)
# S2: the FM engine (public sound sets only) with GCC/Clang, plus its offline tests (midibn-fm-*-test, midibn-fm-render-wav).
include(synths/fm-common/fm_engine_portable.cmake)
endif()

if(NOT WIN32)
# Integrated Sonivox: "Built-in synth (Sonivox)" in the public Linux player (project decision of 2026-11-01), plus its offline tests
# (midibn-synths-tests). Needs the ALSA development files (the sound output is an ALSA PCM stream). Never links BASS.
if(ALSA_FOUND)
  include(synths/linux-integrated/sonivox.cmake)
  include(synths/linux-integrated/fm.cmake)   # "Built-in synth (FM)" (public sound sets only)
endif()
# The Linux player (Milestone 8, stage 5): GTK 3, linked dynamically (not shipped). Built only when GTK 3 is found.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(GTK3 QUIET IMPORTED_TARGET gtk+-3.0)
  pkg_check_modules(FONTCONFIG QUIET IMPORTED_TARGET fontconfig pangoft2)   # the pixel font at 50 %
endif()
if(GTK3_FOUND)
  add_executable(midibn-gtk
    frontends/gtk/main.cpp
    frontends/gtk/main_window.cpp
    frontends/gtk/settings_file.cpp
    frontends/gtk/gtk_util.cpp
    frontends/gtk/help_window.cpp
    frontends/gtk/analysis_window.cpp
    frontends/gtk/workload_graph.cpp
    frontends/gtk/channels_window.cpp
    frontends/gtk/routing_dialog.cpp
    frontends/gtk/companion_windows.cpp)
  target_include_directories(midibn-gtk PRIVATE frontends/gtk platform/linux)
  target_link_libraries(midibn-gtk PRIVATE midibn_platform_linux PkgConfig::GTK3)
  if(ALSA_FOUND)
    target_sources(midibn-gtk PRIVATE frontends/gtk/synth_page.cpp)
    if(TARGET midibn_synth_fm_linux)   # "Built-in synth (FM)" and its window (fm.cmake, included above)
      target_sources(midibn-gtk PRIVATE frontends/gtk/fm_page.cpp)
      target_link_libraries(midibn-gtk PRIVATE midibn_synth_fm_linux)
      target_compile_definitions(midibn-gtk PRIVATE MIDIBN_HAVE_FM=1)
    endif()
    target_link_libraries(midibn-gtk PRIVATE midibn_synth_sonivox_linux)
    target_compile_definitions(midibn-gtk PRIVATE MIDIBN_HAVE_SONIVOX=1)
  endif()
  # the GTK number box's list of common values (needs a display: run under Xvfb)
  add_executable(midibn-gtk-common-tests tests/gtk_common_values_check.cpp frontends/gtk/gtk_util.cpp)
  target_include_directories(midibn-gtk-common-tests PRIVATE frontends/gtk)
  target_link_libraries(midibn-gtk-common-tests PRIVATE midibn_core PkgConfig::GTK3)
  # the main window's scrub-or-type number box is not left ready to drag after a double-click (run under Xvfb)
  add_executable(midibn-gtk-scrub-tests tests/gtk_scrub_entry_check.cpp frontends/gtk/gtk_util.cpp)
  target_include_directories(midibn-gtk-scrub-tests PRIVATE frontends/gtk)
  target_link_libraries(midibn-gtk-scrub-tests PRIVATE midibn_core PkgConfig::GTK3)
  # closing the Analysis window right after a resize leaves no idle behind (run under Xvfb)
  add_executable(midibn-gtk-workload-tests tests/gtk_workload_graph_check.cpp frontends/gtk/workload_graph.cpp frontends/gtk/gtk_util.cpp)
  target_include_directories(midibn-gtk-workload-tests PRIVATE frontends/gtk platform/linux)
  target_link_libraries(midibn-gtk-workload-tests PRIVATE midibn_platform_linux PkgConfig::GTK3)
  # the pixel font at 50 %: fontconfig (the app-font call) and the source tree's font folder for builds run in place
  foreach(gtk_target midibn-gtk midibn-gtk-common-tests midibn-gtk-scrub-tests midibn-gtk-workload-tests)
    if(FONTCONFIG_FOUND)
      target_link_libraries(${gtk_target} PRIVATE PkgConfig::FONTCONFIG)
    endif()
    if(NOT MIDIBN_PORTABLE_LINUX)   # the package finds its fonts next to the program; no build path is baked into it
      target_compile_definitions(${gtk_target} PRIVATE MIDIBN_PIXEL_FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/pixel-font")
    endif()
  endforeach()
  message(STATUS "GTK 3 ${GTK3_VERSION} found: building midibn-gtk")
else()
  message(STATUS "GTK 3 not found: midibn-gtk is not built")
endif()
endif()

add_executable(midibn-tests tests/unit_tests.cpp)
target_link_libraries(midibn-tests PRIVATE midibn_core midibn_decimal_oracle)
if(MIDIBN_XP)
  target_link_options(midibn-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# the ZIP decoder (stored and deflate, ZIP64, CRC-32) and its unit tests
add_executable(midibn-zip-tests tests/zip_tests.cpp)
target_link_libraries(midibn-zip-tests PRIVATE midibn_core ${MIDIBN_PLATFORM})
if(MIDIBN_XP)
  target_link_options(midibn-zip-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# MIDI files that hold several separate songs (format 2): the loader, and on Windows the player's song list
add_executable(midibn-format2-tests tests/format2_tests.cpp)
target_link_libraries(midibn-format2-tests PRIVATE midibn_core ${MIDIBN_PLATFORM})
if(MIDIBN_XP)
  target_link_options(midibn-format2-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# the independent review of the song list (drives the controller, so Windows only)
if(WIN32)
  add_executable(midibn-format2-review-tests tests/format2_review_tests.cpp)
  target_link_libraries(midibn-format2-review-tests PRIVATE midibn_core ${MIDIBN_PLATFORM})
  if(MIDIBN_XP)
    target_link_options(midibn-format2-review-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endif()

# the per-control remembered Windows 95/98 label text (header only) against the old conversion
if(WIN32)
  add_executable(midibn-w98-text-cache-tests tests/w98_text_cache_tests.cpp)
  if(MIDIBN_XP)
    target_link_options(midibn-w98-text-cache-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
  # plain characters for what an old font lacks (header only), with fonts of this PC
  add_executable(midibn-w98-shown-text-tests tests/w98_shown_text_tests.cpp)
  if(MIDIBN_XP)
    target_link_options(midibn-w98-shown-text-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
  # the Windows 95/98 players' own _wtoi/_wtol (header only) against the C runtime's, and the page-end case
  add_executable(midibn-w98-wtoi-tests tests/w98_wtoi_tests.cpp)
  if(MIDIBN_XP)
    target_link_options(midibn-w98-wtoi-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endif()

# the automatic voice limit's rule (header only) against the table shared with the companion's Java twin
add_executable(midibn-auto-voice-tests tests/auto_voice_cap_tests.cpp)
target_include_directories(midibn-auto-voice-tests PRIVATE core/include)
if(MIDIBN_XP)
  target_link_options(midibn-auto-voice-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# the automatic sound buffer's rule (header only) on made-up readings
add_executable(midibn-auto-buffer-tests tests/auto_sound_buffer_tests.cpp)
target_include_directories(midibn-auto-buffer-tests PRIVATE core/include)
if(MIDIBN_XP)
  target_link_options(midibn-auto-buffer-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# the synth event buffer (size, Drop or Wait when full, separate or same-thread draining) and its simulated
# synth (--matrix: the slowdown table). The buffer's .cpp is part of midibn_core (the desktop synths use it).
add_executable(midibn-evbuf-tests tests/synth_event_buffer_tests.cpp)
target_link_libraries(midibn-evbuf-tests PRIVATE midibn_core)
if(WIN32)
  target_link_libraries(midibn-evbuf-tests PRIVATE winmm)
else()
  target_link_libraries(midibn-evbuf-tests PRIVATE Threads::Threads)
endif()
if(MIDIBN_XP)
  target_link_options(midibn-evbuf-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# Playback engine tests (Milestone 5, Group D): lock-step virtual time with
# the Null and recording outputs only; no device is opened.
add_executable(midibn-engine-tests tests/engine_tests.cpp)
target_link_libraries(midibn-engine-tests PRIVATE midibn_platform_virtual midibn_engine_harness ${MIDIBN_PLATFORM})
if(MIDIBN_XP)
  target_link_options(midibn-engine-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# Engine faults found by reading: real threads and clock, recording outputs. Windows only (win32_timing.h).
if(WIN32)
  add_executable(midibn-review-core-tests tests/review_core_tests.cpp)
  target_link_libraries(midibn-review-core-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core2-tests tests/review_core2_tests.cpp)
  target_link_libraries(midibn-review-core2-tests PRIVATE midibn_core)
  add_executable(midibn-review-core2-engine-tests tests/review_core2_engine_tests.cpp)
  target_link_libraries(midibn-review-core2-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core3-engine-tests tests/review_core3_engine_tests.cpp)
  target_link_libraries(midibn-review-core3-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core3-controller-tests tests/review_core3_controller_tests.cpp)
  target_link_libraries(midibn-review-core3-controller-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core4-analysis-tests tests/review_core4_analysis_tests.cpp)
  target_link_libraries(midibn-review-core4-analysis-tests PRIVATE midibn_engine_harness ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core5-engine-tests tests/review_core5_engine_tests.cpp)
  target_link_libraries(midibn-review-core5-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core5-analysis-tests tests/review_core5_analysis_tests.cpp)
  target_link_libraries(midibn-review-core5-analysis-tests PRIVATE midibn_engine_harness ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core6-engine-tests tests/review_core6_engine_tests.cpp)
  target_link_libraries(midibn-review-core6-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core20-engine-tests tests/review_core20_engine_tests.cpp)
  target_link_libraries(midibn-review-core20-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core22-engine-tests tests/review_core22_engine_tests.cpp)
  target_link_libraries(midibn-review-core22-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core27-engine-tests tests/review_core27_engine_tests.cpp)
  target_link_libraries(midibn-review-core27-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-engfaults-engine-tests tests/engfaults_engine_tests.cpp)
  target_link_libraries(midibn-engfaults-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core25-override-tests tests/review_core25_override_tests.cpp)
  target_link_libraries(midibn-review-core25-override-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core11-engine-tests tests/review_core11_engine_tests.cpp)
  target_link_libraries(midibn-review-core11-engine-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core14-controller-tests tests/review_core14_controller_tests.cpp)
  target_link_libraries(midibn-review-core14-controller-tests PRIVATE ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core14-choice-tests tests/review_core14_choice_tests.cpp)
  target_link_libraries(midibn-review-core14-choice-tests PRIVATE midibn_core)
  add_executable(midibn-review-core15-delayed-choice-tests tests/review_core15_delayed_choice_tests.cpp)
  target_link_libraries(midibn-review-core15-delayed-choice-tests PRIVATE midibn_core)
  add_executable(midibn-review-core16-loader-tests tests/review_core16_loader_tests.cpp)
  target_link_libraries(midibn-review-core16-loader-tests PRIVATE midibn_core)
  add_executable(midibn-review-core19-loader-tests tests/review_core19_loader_tests.cpp)
  target_link_libraries(midibn-review-core19-loader-tests PRIVATE midibn_core)
  add_executable(midibn-review-core23-routing-tests tests/review_core23_routing_tests.cpp)
  target_link_libraries(midibn-review-core23-routing-tests PRIVATE midibn_core)
  add_executable(midibn-review-core23-memory-tests tests/review_core23_memory_tests.cpp)
  target_link_libraries(midibn-review-core23-memory-tests PRIVATE midibn_core)
  add_executable(midibn-review-core8-late-wake-tests tests/review_core8_late_wake_tests.cpp)
  target_link_libraries(midibn-review-core8-late-wake-tests PRIVATE midibn_engine_harness ${MIDIBN_PLATFORM})
  add_executable(midibn-review-core7-analysis-tests tests/review_core7_analysis_tests.cpp)
  target_link_libraries(midibn-review-core7-analysis-tests PRIVATE midibn_engine_harness ${MIDIBN_PLATFORM})
  add_executable(midibn-review-controller-tests tests/review_controller_tests.cpp)
  target_link_libraries(midibn-review-controller-tests PRIVATE ${MIDIBN_PLATFORM})
  if(MIDIBN_XP)
    target_link_options(midibn-review-core-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
    target_link_options(midibn-review-controller-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endif()

if(WIN32)
  add_executable(midibn-review-core26-live-tests tests/review_core26_live_tests.cpp)   #
  target_link_libraries(midibn-review-core26-live-tests PRIVATE midibn_platform_virtual ${MIDIBN_PLATFORM})
  target_include_directories(midibn-review-core26-live-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  if(MIDIBN_XP)
    target_link_options(midibn-review-core26-live-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  endif()
endif()
# MIDI In (DD-231): the live session on lock-step time, the shared output, the WinMM input on a fake native table.
add_executable(midibn-live-input-tests tests/live_input_tests.cpp)
target_link_libraries(midibn-live-input-tests PRIVATE midibn_platform_virtual ${MIDIBN_PLATFORM})
target_include_directories(midibn-live-input-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(MIDIBN_XP)
  target_link_options(midibn-live-input-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# Main-window behaviour (Milestone 6): Rate model state machine, load, transport on None.
add_executable(midibn-app-tests tests/app_tests.cpp)
target_link_libraries(midibn-app-tests PRIVATE ${MIDIBN_PLATFORM})
if(MIDIBN_XP)
  target_link_options(midibn-app-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

if(WIN32 AND NOT MIDIBN_XP)   # Stop, Pause, a jump, a change of output and a second song, given to the real FM and Sonivox outputs
  add_executable(midibn-song-change-tests synths/win-integrated/tests/song_change_test.cpp)
  target_link_libraries(midibn-song-change-tests PRIVATE ${MIDIBN_PLATFORM} midibn_synth_fm_win midibn_synth_sonivox_win)
endif()

# Analysis window behaviour (Milestone 6): the app-layer tests against v1's own output
# (harness/expected/analysis-ui, written by harness/analysis-ui-reference).
add_executable(midibn-analysis-app-tests tests/analysis_app_tests.cpp)
target_link_libraries(midibn-analysis-app-tests PRIVATE ${MIDIBN_PLATFORM})
if(MIDIBN_XP)
  target_link_options(midibn-analysis-app-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# faults found by reading the Analysis window's logic and the settings file's reader. The first writes two small songs
# into the folder given and removes them.
if(WIN32)
foreach(t review_core17_analysis_tests review_core17_settings_tests)
  string(REPLACE "_" "-" n ${t})
  add_executable(midibn-${n} tests/${t}.cpp)
  target_link_libraries(midibn-${n} PRIVATE ${MIDIBN_PLATFORM})
endforeach()
endif()

# a settings file that cannot be read is kept; a running Analysis calculation is not started again without need. Each
# writes its own small files into the folder given and removes them.
if(WIN32)
foreach(t review_core18_analysis_tests review_core18_settings_tests)
  string(REPLACE "_" "-" n ${t})
  add_executable(midibn-${n} tests/${t}.cpp)
  target_link_libraries(midibn-${n} PRIVATE ${MIDIBN_PLATFORM})
endforeach()
target_sources(midibn-review-core18-settings-tests PRIVATE frontends/win32/settings_file.cpp)
target_include_directories(midibn-review-core18-settings-tests PRIVATE frontends/win32)
target_link_libraries(midibn-review-core18-settings-tests PRIVATE shell32 advapi32)
# a refused save tried again at closing, a file held for a moment, the "dropped" flash, two outputs with one name
add_executable(midibn-review-appcore-tests tests/review_appcore_tests.cpp frontends/win32/settings_file.cpp)
target_include_directories(midibn-review-appcore-tests PRIVATE frontends/win32)
target_link_libraries(midibn-review-appcore-tests PRIVATE ${MIDIBN_PLATFORM} shell32 advapi32)
# a song that cannot be opened, drops, damaged settings copied aside, unknown settings lines, a minimised player on Windows 11
add_executable(midibn-review-playerideas-tests tests/review_playerideas_tests.cpp frontends/win32/settings_file.cpp)
target_include_directories(midibn-review-playerideas-tests PRIVATE frontends/win32)
target_link_libraries(midibn-review-playerideas-tests PRIVATE ${MIDIBN_PLATFORM} shell32 advapi32)
# synth.ini, the synths' own settings file: the same fault
add_executable(midibn-review-core18-ini-tests tests/review_core18_ini_tests.cpp synths/win-integrated/synth_midi_output.cpp)
target_include_directories(midibn-review-core18-ini-tests PRIVATE synths/win-integrated)
target_link_libraries(midibn-review-core18-ini-tests PRIVATE ${MIDIBN_PLATFORM})
# both settings files with two Players open (starts itself as the second program)
add_executable(midibn-review-core24-two-players-tests tests/review_core24_two_players_tests.cpp synths/win-integrated/synth_midi_output.cpp frontends/win32/settings_file.cpp)
target_include_directories(midibn-review-core24-two-players-tests PRIVATE synths/win-integrated frontends/win32)
target_link_libraries(midibn-review-core24-two-players-tests PRIVATE ${MIDIBN_PLATFORM} shell32 advapi32 user32)
endif()

if(WIN32)
# The Analysis window itself (Milestone 6): a PlayerController on a recording output, a real window, a click,
# a screenshot (WM_PRINT; the screen is never captured). No device is opened.
add_executable(midibn-analysis-window-smoke
  tests/analysis_window_smoke.cpp
  frontends/win32/analysis_window.cpp
  frontends/win32/workload_graph.cpp
  frontends/win32/inspection_table.cpp
  frontends/win32/display_pacer.cpp
  frontends/win32/ui_common.cpp
  frontends/win32/controls.cpp
  frontends/win32/controls_input.cpp
  frontends/win32/midibn-win32.rc
  frontends/win32/midibn-win32.manifest)
target_include_directories(midibn-analysis-window-smoke PRIVATE frontends/win32)
target_link_libraries(midibn-analysis-window-smoke PRIVATE midibn_platform_win32 comdlg32 comctl32 shell32 ole32 oleaut32 user32 gdi32)
if(MIDIBN_XP)
  target_link_options(midibn-analysis-window-smoke PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
endif()

# Channels window, portable layer (Milestone 6): grid cells, editor and request flow against
# the tables v1's own form wrote (harness/expected/channels-ui, argv[1]).
add_executable(midibn-channels-app-tests tests/channels_app_tests.cpp)
target_link_libraries(midibn-channels-app-tests PRIVATE midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-channels-app-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

if(WIN32)
# the touch helpers of the Windows frontend (finger signature, the finger scrub) against the real Channels editor;
# no window, no device, no touch hardware.
add_executable(midibn-touch-tests tests/touch_input_tests.cpp)
target_include_directories(midibn-touch-tests PRIVATE frontends/win32)
target_link_libraries(midibn-touch-tests PRIVATE midibn_core user32)
if(MIDIBN_XP)
  target_link_options(midibn-touch-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
endif()

if(WIN32)
# Channels window, Win32 layer (Milestone 6): the real window on a PlayerController with a recording output
# (hidden unless --show; screenshots come from the window's own paint code). No device is opened.
add_executable(midibn-channels-window-smoke tests/channels_window_smoke.cpp
  frontends/win32/channels_window.cpp
  frontends/win32/channel_grid.cpp
  frontends/win32/controls.cpp
  frontends/win32/controls_input.cpp
  frontends/win32/ui_common.cpp
  frontends/win32/midibn-win32.rc
  frontends/win32/midibn-win32.manifest)
target_include_directories(midibn-channels-window-smoke PRIVATE frontends/win32)
target_link_libraries(midibn-channels-window-smoke PRIVATE midibn_platform_win32 comctl32 user32 gdi32)
if(MIDIBN_XP)
  target_link_options(midibn-channels-window-smoke PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
endif()

# ---- Track routing editor (Milestone 6): dialog model vs v1's TrackRoutingForm -
# midibn-routing-app-tests: replays harness/expected/routing-ui (argv[1] fixtures dir, argv[2] tables dir).
add_executable(midibn-routing-app-tests tests/routing_app_tests.cpp)
target_link_libraries(midibn-routing-app-tests PRIVATE ${MIDIBN_PLATFORM})
if(MIDIBN_XP)
  target_link_options(midibn-routing-app-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
if(WIN32)
# midibn-routing-dialog-smoke: opens the real dialog, drives it with messages from a second thread,
# checks the controller afterwards (recording outputs only; no device, no provider).
add_executable(midibn-routing-dialog-smoke
  tests/routing_dialog_smoke.cpp
  frontends/win32/routing_dialog.cpp
  frontends/win32/lane_grid.cpp
  frontends/win32/controls.cpp
  frontends/win32/controls_input.cpp
  frontends/win32/ui_common.cpp
  frontends/win32/midibn-win32.rc
  frontends/win32/midibn-win32.manifest)
target_include_directories(midibn-routing-dialog-smoke PRIVATE frontends/win32)
target_link_libraries(midibn-routing-dialog-smoke PRIVATE midibn_platform_win32 comdlg32 comctl32 shell32 ole32 oleaut32 user32 gdi32)
if(MIDIBN_XP)
  target_link_options(midibn-routing-dialog-smoke PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
endif()
# ---- end Track routing editor tests ------------------------------------------

if(WIN32)   # tests the Win32 timing classes themselves
add_executable(midibn-platform-tests tests/platform_tests.cpp)
target_link_libraries(midibn-platform-tests PRIVATE midibn_platform_win32)
if(MIDIBN_XP)
  target_link_options(midibn-platform-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
endif()

# to 7: made-up drivers that hang, run out of memory or do not let go. No device is opened (the stop trial with a
# real synth takes the synth it is given). small_faults_test loads the made-up plain_driver.dll beside it.
if(WIN32 AND NOT MIDIBN_XP)
add_executable(stop_never_returns_test tests/review_plat5/stop_never_returns_test.cpp)
target_link_libraries(stop_never_returns_test PRIVATE midibn_platform_win32)
add_executable(real_synth_stop_trial tests/review_plat6/real_synth_stop_trial.cpp)
target_link_libraries(real_synth_stop_trial PRIVATE midibn_platform_win32 winmm ole32)
add_executable(short_of_memory_test tests/review_plat7/short_of_memory_test.cpp)
target_link_libraries(short_of_memory_test PRIVATE midibn_platform_win32)
add_library(plain_driver MODULE tests/review_plat8/plain_driver.cpp)
add_executable(small_faults_test tests/review_plat8/small_faults_test.cpp platform/win32/midi_driver_discovery.cpp)
target_compile_options(small_faults_test PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/FI${CMAKE_CURRENT_SOURCE_DIR}/tests/review_plat8/fake_registry.h>")
target_link_libraries(small_faults_test PRIVATE midibn_platform_win32)
add_dependencies(small_faults_test plain_driver)
endif()

# MIDI output backends (Milestone 6). Neither program opens a device or loads
# a provider: the first runs the device-free unit checks, the second only
# enumerates WinMM devices and tests for the existence of OmniMIDI.dll.
if(WIN32)
add_executable(midibn-midi-output-tests tests/midi_output_tests.cpp)
target_link_libraries(midibn-midi-output-tests PRIVATE midibn_platform_win32)
add_executable(midibn-midi-enum tests/midi_enum_tests.cpp)
target_link_libraries(midibn-midi-enum PRIVATE midibn_platform_win32)
# Direct WinMM driver access (DD-085): path policy, matching, start-up sequence and the output on a fake modMessage.
add_executable(midibn-direct-output-tests tests/direct_output_tests.cpp)
target_link_libraries(midibn-direct-output-tests PRIVATE midibn_platform_win32)
if(MIDIBN_XP)
  target_link_options(midibn-direct-output-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  target_link_options(midibn-midi-output-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
  target_link_options(midibn-midi-enum PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
endif()

# Linux platform layer tests and the ALSA output (Milestone 8, stages 3 and 4). None opens a MIDI port: the output tests
# use a fake sequencer (plus a client-to-client loopback when /dev/snd/seq exists); the send-check tool is for the
# main session's own Linux machine and sends only silent controller messages.
if(NOT WIN32)
add_executable(midibn-linux-platform-tests tests/linux_platform_tests.cpp)
target_link_libraries(midibn-linux-platform-tests PRIVATE midibn_platform_linux)
if(ALSA_FOUND)
add_executable(midibn-alsa-output-tests tests/alsa_output_tests.cpp)
target_link_libraries(midibn-alsa-output-tests PRIVATE midibn_platform_linux)
midibn_tool(midibn-alsa-ports tools/alsa_ports_main.cpp)
midibn_tool(midibn-alsa-send-check tools/alsa_send_check_main.cpp)
midibn_tool(midibn-linux-capability tools/linux_capability_main.cpp)
endif()
endif()

# ---- real-time engine property checks (Milestone 5 exit test) --------------
# midibn-engine-realtime: the v2 side of tools/engine-properties.ps1 (real clock,
# real threads, a recording output that sends nowhere; no device is opened).
if(WIN32)
midibn_tool(midibn-engine-realtime tools/engine_realtime_main.cpp)
endif()
# ---- end real-time engine property checks -----------------------------------

# ---- UI layer tests (portable format/app layers vs v1 reference tables) -----
# midibn-ui-tests: reads the tables in harness/expected/ui (argv[1], default v2/harness/expected/ui).
add_executable(midibn-ui-tests tests/ui_tests.cpp)
target_link_libraries(midibn-ui-tests PRIVATE midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-ui-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()
# ---- end UI layer tests ------------------------------------------------------

# the lists of common values of the synth panels' number boxes (portable; argv[1] = the Android CommonValues.java in android/words (shared by the player and the companion since an earlier change), to check the same base values).
add_executable(midibn-common-values-tests tests/common_values_tests.cpp)
target_link_libraries(midibn-common-values-tests PRIVATE midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-common-values-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# the four "extreme value" rules (portable; argv[1] = the Android ExtremeValues.java, to check the same numbers and colours).
add_executable(midibn-extreme-values-tests tests/extreme_values_tests.cpp)
target_link_libraries(midibn-extreme-values-tests PRIVATE midibn_core)
if(MIDIBN_XP)
  target_link_options(midibn-extreme-values-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# Remembered settings (prompt 013, Step 4): file format, load / save rules, the few-processor default (portable).
add_executable(midibn-settings-tests tests/settings_tests.cpp)
target_link_libraries(midibn-settings-tests PRIVATE midibn_core)
if(WIN32)
  target_sources(midibn-settings-tests PRIVATE frontends/win32/settings_file.cpp)
  target_include_directories(midibn-settings-tests PRIVATE frontends/win32)
  target_link_libraries(midibn-settings-tests PRIVATE shell32)
else()
  target_sources(midibn-settings-tests PRIVATE frontends/gtk/settings_file.cpp)   # the Linux settings-file choice (portable file or XDG)
  target_include_directories(midibn-settings-tests PRIVATE frontends/gtk)
endif()
if(MIDIBN_XP)
  target_link_options(midibn-settings-tests PRIVATE /SUBSYSTEM:CONSOLE,5.01)
endif()

# ---- real-device measurements (prompt 007 Step 2) ---------------------------
# midibn-device-measure OPENS REAL MIDI OUTPUTS (WinMM, KDMAPI). Never run it directly: use
# v2/tools/device/run-device-measurements.ps1, which mutes the playback endpoints first.
# Built for the normal x64 and x86 builds and for the XP release build (xp-ia32, the 32-bit player people get), not for the SSE2 XP comparison build.
if(WIN32 AND (NOT MIDIBN_XP OR MIDIBN_XP_IA32))
  midibn_tool(midibn-device-measure tools/device_measure_main.cpp)
  target_sources(midibn-device-measure PRIVATE tools/device_analysis.cpp)
endif()
# ---- end real-device measurements -------------------------------------------


# two Players and other programs changing the settings file; the drawing rate cap after the screen changed its rate. Writes
# its own small file into the folder given and removes it.
if(WIN32)
  add_executable(midibn-review-core21-tests tests/review_core21_tests.cpp frontends/win32/settings_file.cpp)
  target_include_directories(midibn-review-core21-tests PRIVATE frontends/win32)
  target_link_libraries(midibn-review-core21-tests PRIVATE ${MIDIBN_PLATFORM} shell32 advapi32)
endif()

# XP toolset: every program (executable or DLL) gets /Zc:twoPhase- here, once, after all targets exist (and
# user B1221-C2-01). The Windows 7.1A SDK's objbase.h (IID_PPV_ARGS_Helper, C2760; shlobj.h includes it) does
# not compile under strict two-phase lookup, and before this every new XP program failed until someone added the option to
# it by hand (two test programs did). A new XP program needs no line of its own.
# Static libraries are left out on purpose: giving them the option too changed the compiled code of 22 programs (CHK237,
# 12-21). A program that includes the header is an executable or DLL; a static library that includes it still needs
# its own line (see dsynth_common, midibn_fm_core, midibn_synth_*_win, mbsynth_host, mbsynth_bass in synths/*).
# Exclusion list: these four were built WITHOUT the option before this block existed, and with it their compiled code
# changes (a few hundred to about 5,800 bytes each; CHK237 "Item 2"). They stay as they were so that this block changes no
# byte of any XP program. Take a name off the list only on purpose, after checking that program's tests still pass.
#   midibn-fm-port-wav-probe, midibn-fm-oplimit-identity-probe  (synths/win-integrated/fm.cmake)
#   midibn-device-measure                                       (above)
#   midibn-parity                                               (builds as v2-xp-selftest-ia32.exe)
if(MIDIBN_XP)
  set(MIDIBN_XP_NO_TWOPHASE_OPT midibn-fm-port-wav-probe midibn-fm-oplimit-identity-probe midibn-device-measure midibn-parity)
  get_property(_mb_all_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  foreach(_mb_t IN LISTS _mb_all_targets)
    get_target_property(_mb_type ${_mb_t} TYPE)
    if((_mb_type STREQUAL "EXECUTABLE" OR _mb_type STREQUAL "SHARED_LIBRARY" OR _mb_type STREQUAL "MODULE_LIBRARY")
       AND NOT _mb_t IN_LIST MIDIBN_XP_NO_TWOPHASE_OPT)
      target_compile_options(${_mb_t} PRIVATE /Zc:twoPhase-)
    endif()
  endforeach()
endif()
