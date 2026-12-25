# review_win2: tests of faults found in the second review of the Windows parts. Standalone project: no sound, no MIDI
# device opened, nothing installed or registered.
#   cmake -S v2/tests/review_win2 -B <build folder> -G "Visual Studio 17 2022" -A x64      (or -A Win32)
#   cmake --build <build folder> --config Release -- -m:2
# Run each program in <build folder>/Release: exit 0 = pass, 1 = fail, 2 = could not run
cmake_minimum_required(VERSION 3.20)
project(review_win2 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
# the bridge's own source is compiled into this one
add_executable(bridge_running_status_test bridge_running_status_test.cpp "${MB_ROOT}/synths/win-synth/src/ring_host.cpp")
target_include_directories(bridge_running_status_test PRIVATE "${MB_ROOT}/synths/win-synth/src" "${MB_ROOT}/synths/kdmapi-bridge")
target_link_libraries(bridge_running_status_test PRIVATE winmm advapi32)
add_executable(window_ms_entry_test window_ms_entry_test.cpp)
target_include_directories(window_ms_entry_test PRIVATE "${MB_ROOT}/frontends/win32")
# loading BASS (a stand-in without any BASS code takes the place of both DLLs)
add_library(bass_stand_in SHARED bass_stand_in.cpp)
add_executable(bass_load_box_test bass_load_box_test.cpp "${MB_ROOT}/synths/win-integrated/bass_api.cpp" "${MB_ROOT}/synths/win-synth/src/bass_loader.cpp")
target_include_directories(bass_load_box_test PRIVATE "${MB_ROOT}/synths/desktop-common/src" "${MB_ROOT}/core/include")
target_link_libraries(bass_load_box_test PRIVATE version)
add_dependencies(bass_load_box_test bass_stand_in)
add_custom_command(TARGET bass_load_box_test POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:bass_stand_in>" "$<TARGET_FILE_DIR:bass_load_box_test>/bass-stand-in/bass.dll"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:bass_stand_in>" "$<TARGET_FILE_DIR:bass_load_box_test>/bass-stand-in/bassmidi.dll")
# Names for screen readers in the running player (hidden desktop): main_window_names_test <player.exe>
add_executable(main_window_names_test main_window_names_test.cpp)
target_link_libraries(main_window_names_test PRIVATE oleacc ole32 oleaut32 user32)
# The small windows (hidden desktop). Needs the built libraries of the same kind: -DREVIEW_PLAYER_BUILD=<build folder of v2>
if(REVIEW_PLAYER_BUILD)
  add_executable(dialog_window_test dialog_window_test.cpp "${MB_ROOT}/frontends/win32/dialogs.cpp" "${MB_ROOT}/frontends/win32/ui_common.cpp"
    "${MB_ROOT}/frontends/win32/glue.cpp")
  target_include_directories(dialog_window_test PRIVATE "${MB_ROOT}/frontends/win32" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(dialog_window_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(dialog_window_test PRIVATE "${REVIEW_PLAYER_BUILD}/Release/midibn_platform_win32.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_core.lib"
    winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 oleacc setupapi psapi version)
  # the MIDI In window with stand-ins for its form and the controller (no MIDI device is asked for).
  # -DREVIEW_MIDI_IN=<another midi_in_window.cpp> builds it with an earlier version of the window.
  set(REVIEW_MIDI_IN "${MB_ROOT}/frontends/win32/midi_in_window.cpp" CACHE FILEPATH "the window's source")
  add_executable(midi_in_list_test midi_in_list_test.cpp "${REVIEW_MIDI_IN}" "${MB_ROOT}/frontends/win32/live_pages.cpp"
    "${MB_ROOT}/frontends/win32/display_pacer.cpp" "${MB_ROOT}/frontends/win32/ui_common.cpp" "${MB_ROOT}/frontends/win32/glue.cpp"
    "${MB_ROOT}/frontends/win32/controls.cpp" "${MB_ROOT}/frontends/win32/controls_input.cpp")
  target_include_directories(midi_in_list_test PRIVATE "${MB_ROOT}/synths/win-integrated" "${MB_ROOT}/frontends/win32" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(midi_in_list_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(midi_in_list_test PRIVATE "${REVIEW_PLAYER_BUILD}/Release/midibn_platform_win32.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_core.lib"
    winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 setupapi psapi version)
  # the Analysis window's chart when Windows has no memory for its pictures: graph_without_picture_test <a song>
  # (tests/fixtures/... or any MIDI file). -DREVIEW_GRAPH=<another workload_graph.cpp> builds it with an earlier version of the chart.
  set(REVIEW_GRAPH "${MB_ROOT}/frontends/win32/workload_graph.cpp" CACHE FILEPATH "the chart's source")
  add_executable(graph_without_picture_test graph_without_picture_test.cpp "${MB_ROOT}/frontends/win32/display_pacer.cpp"
    "${MB_ROOT}/frontends/win32/ui_common.cpp" "${MB_ROOT}/frontends/win32/glue.cpp")
  target_include_directories(graph_without_picture_test PRIVATE "${MB_ROOT}/frontends/win32" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(graph_without_picture_test PRIVATE UNICODE _UNICODE NOMINMAX REVIEW_GRAPH="${REVIEW_GRAPH}")
  target_link_libraries(graph_without_picture_test PRIVATE "${REVIEW_PLAYER_BUILD}/Release/midibn_platform_win32.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_core.lib"
    winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 setupapi psapi version)
  # a setting that restarts the sound while the synth closes (a made-up sound device): setting_during_close_test [BASS folder]
  add_executable(setting_during_close_test setting_during_close_test.cpp "${MB_ROOT}/synths/win-integrated/bassmidi_win_output.cpp" "${MB_ROOT}/synths/win-integrated/bass_api.cpp"
    "${MB_ROOT}/synths/ownsynth/ownsynth_sfz.cpp" "${MB_ROOT}/synths/ownsynth/ownsynth_vorbis.cpp")
  target_include_directories(setting_during_close_test PRIVATE "${MB_ROOT}/synths/win-integrated" "${MB_ROOT}/synths/desktop-common/src" "${MB_ROOT}/platform/android/synth" "${REVIEW_PLAYER_BUILD}/sonivox-win64/host_src" "${MB_ROOT}/android/third_party/sonivox/host_src"
    "${MB_ROOT}/frontends/win32" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(setting_during_close_test PRIVATE UNICODE _UNICODE NOMINMAX MIDIBN_OWNSFZ_NO_DRFLAC_IMPL)   # (dr_flac is in the Sonivox library)
  file(GLOB REVIEW_SONIVOX_LIBS "${REVIEW_PLAYER_BUILD}/Release/midibn_sonivox_win*.lib")
  target_link_libraries(setting_during_close_test PRIVATE "${REVIEW_PLAYER_BUILD}/Release/midibn_synth_sonivox_win.lib"
    ${REVIEW_SONIVOX_LIBS} "${REVIEW_PLAYER_BUILD}/Release/midibn_synth_common.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_platform_win32.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_core.lib"
    winmm advapi32 shell32 user32 ole32 version psapi)
  # the Sonivox window's last-message line and its "Custom..." boxes: synth_window_messages_test <a file that is no sound bank>
  # -DREVIEW_PANEL=<another sonivox_panel.cpp> and -DREVIEW_FORM=<another synth_form.cpp> build it with earlier versions.
  set(REVIEW_PANEL "${MB_ROOT}/frontends/win32/sonivox_panel.cpp" CACHE FILEPATH "the window's source")
  set(REVIEW_FORM "${MB_ROOT}/frontends/win32/synth_form.cpp" CACHE FILEPATH "the form helpers' source")
  file(GLOB REVIEW_SONIVOX_WIN "${REVIEW_PLAYER_BUILD}/Release/midibn_sonivox_win*.lib")
  add_executable(synth_window_messages_test synth_window_messages_test.cpp "${REVIEW_PANEL}" "${REVIEW_FORM}" "${MB_ROOT}/frontends/win32/synth_status_widget.cpp"
    "${MB_ROOT}/frontends/win32/controls.cpp" "${MB_ROOT}/frontends/win32/controls_input.cpp" "${MB_ROOT}/frontends/win32/live_pages.cpp" "${MB_ROOT}/frontends/win32/settings_file.cpp"
    "${MB_ROOT}/frontends/win32/display_pacer.cpp" "${MB_ROOT}/frontends/win32/ui_common.cpp" "${MB_ROOT}/frontends/win32/glue.cpp")
  target_include_directories(synth_window_messages_test PRIVATE "${MB_ROOT}/frontends/win32" "${MB_ROOT}/synths/win-integrated" "${MB_ROOT}/synths/desktop-common/src" "${MB_ROOT}/platform/android/synth"
    "${REVIEW_PLAYER_BUILD}/sonivox-win64/host_src" "${MB_ROOT}/android/third_party/sonivox/host_src" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(synth_window_messages_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(synth_window_messages_test PRIVATE "${REVIEW_PLAYER_BUILD}/Release/midibn_synth_sonivox_win.lib" ${REVIEW_SONIVOX_WIN}
    "${REVIEW_PLAYER_BUILD}/Release/midibn_synth_common.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_platform_win32.lib" "${REVIEW_PLAYER_BUILD}/Release/midibn_core.lib"
    winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 setupapi psapi version)
  # what reaches the chosen output: chosen_output_test [seek]. -DREVIEW_PAGE=<another synth_page.cpp> builds an earlier version;
  # -DREVIEW_FORWARDING=<folder with midibn/forwarding_output.h> takes another version of that header.
  set(REVIEW_PAGE "${MB_ROOT}/frontends/win32/synth_page.cpp" CACHE FILEPATH "the page's source")
  set(REVIEW_FORWARDING "${MB_ROOT}/core/include" CACHE PATH "the forwarding output's include folder")
  get_target_property(REVIEW_WINDOW_SOURCES synth_window_messages_test SOURCES)
  list(REMOVE_ITEM REVIEW_WINDOW_SOURCES synth_window_messages_test.cpp)
  get_target_property(REVIEW_WINDOW_INCLUDES synth_window_messages_test INCLUDE_DIRECTORIES)
  get_target_property(REVIEW_WINDOW_LIBS synth_window_messages_test LINK_LIBRARIES)
  add_executable(chosen_output_test chosen_output_test.cpp "${REVIEW_PAGE}" ${REVIEW_WINDOW_SOURCES})
  target_include_directories(chosen_output_test PRIVATE "${REVIEW_FORWARDING}" ${REVIEW_WINDOW_INCLUDES})
  target_compile_definitions(chosen_output_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(chosen_output_test PRIVATE ${REVIEW_WINDOW_LIBS})
  # the form helpers (synth_form.cpp); -DREVIEW_FORM=<another synth_form.cpp> builds it with an earlier version
  add_executable(synth_form_test synth_form_test.cpp ${REVIEW_WINDOW_SOURCES})
  target_include_directories(synth_form_test PRIVATE ${REVIEW_WINDOW_INCLUDES})
  target_compile_definitions(synth_form_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(synth_form_test PRIVATE ${REVIEW_WINDOW_LIBS})
  # the Wait limit's and the Lateness limit's rows: clicks on the words, times outside the limits, names
  add_executable(synth_form_limit_test synth_form_limit_test.cpp ${REVIEW_WINDOW_SOURCES})
  target_include_directories(synth_form_limit_test PRIVATE ${REVIEW_WINDOW_INCLUDES})
  target_compile_definitions(synth_form_limit_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(synth_form_limit_test PRIVATE ${REVIEW_WINDOW_LIBS} oleacc)
  # texts, places, Tab order and names at 75 to 200 %: synth_window_looks_test <folder for the pictures>
  add_executable(synth_window_looks_test synth_window_looks_test.cpp ${REVIEW_WINDOW_SOURCES})
  target_include_directories(synth_window_looks_test PRIVATE ${REVIEW_WINDOW_INCLUDES})
  target_compile_definitions(synth_window_looks_test PRIVATE UNICODE _UNICODE NOMINMAX)
  target_link_libraries(synth_window_looks_test PRIVATE ${REVIEW_WINDOW_LIBS} oleacc)
endif()
# the Track routing window's keys in the running player (hidden desktop): routing_keys_test <player.exe>
add_executable(routing_keys_test routing_keys_test.cpp)
target_include_directories(routing_keys_test PRIVATE "${MB_ROOT}/frontends/win32" "${MB_ROOT}/core/include")
target_compile_definitions(routing_keys_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(routing_keys_test PRIVATE user32 oleacc ole32 oleaut32)
# the Synth app's modes: synth_app_modes_test <Synth app> <folder with BASS> <folder for the pictures>
add_executable(synth_app_modes_test synth_app_modes_test.cpp)
target_compile_definitions(synth_app_modes_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(synth_app_modes_test PRIVATE user32 gdi32)
# the BASSMIDI window: synth_private_page_test ; -DREVIEW_PRIVATE=<another private_synths_ui.cpp> and -DREVIEW_FORM= build earlier versions
if(REVIEW_PLAYER_BUILD)
  set(REVIEW_PRIVATE "${MB_ROOT}/frontends/win32/private_synths_ui.cpp" CACHE FILEPATH "the BASSMIDI window's source")
  file(GLOB REVIEW_PLAYER_OBJECTS "${REVIEW_PLAYER_BUILD}/midibn-win32.dir/Release/*.obj")
  list(FILTER REVIEW_PLAYER_OBJECTS EXCLUDE REGEX "/(main|private_synths_ui|synth_form)\\.obj$")
  file(GLOB REVIEW_PLAYER_RES "${REVIEW_PLAYER_BUILD}/midibn-win32.dir/Release/*.res")
  file(GLOB REVIEW_PLAYER_LIBS "${REVIEW_PLAYER_BUILD}/Release/midibn_*.lib")
  add_executable(synth_private_page_test synth_private_page_test.cpp "${REVIEW_FORM}"
    "${MB_ROOT}/synths/win-integrated/bassmidi_win_output.cpp" "${MB_ROOT}/synths/win-integrated/bass_api.cpp")
  target_include_directories(synth_private_page_test PRIVATE ${REVIEW_WINDOW_INCLUDES})
  target_compile_definitions(synth_private_page_test PRIVATE UNICODE _UNICODE NOMINMAX REVIEW_PRIVATE="${REVIEW_PRIVATE}")
  target_link_libraries(synth_private_page_test PRIVATE ${REVIEW_PLAYER_OBJECTS} ${REVIEW_PLAYER_RES} ${REVIEW_PLAYER_LIBS}
    winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 oleacc setupapi psapi version)
endif()
