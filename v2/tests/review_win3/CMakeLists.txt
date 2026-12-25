# review_win3: tests of faults found in the review of the Analysis window, the program start and the BASSMIDI window.
# Standalone project: no sound, no MIDI device opened, nothing installed. The programs open windows: run them on the hidden desktop
# (v2/tools/visual/run-hidden.ps1).
#   cmake -S v2/tests/review_win3 -B <build folder> -G "Visual Studio 17 2022" -A x64 -DREVIEW_PLAYER_BUILD=<build folder of v2, player built>
#   cmake --build <build folder> --config Release -- -m:2
# Each test compiles the one source it looks at and links the player's own object files for the rest, so nothing is replaced by a stand-in.
# -DREVIEW_ANALYSIS=<another analysis_window.cpp> and -DREVIEW_PRIVATE=<another private_synths_ui.cpp> build them with earlier versions.
# Exit 0 = pass, 1 = fail, 2 = could not run.
cmake_minimum_required(VERSION 3.20)
project(review_win3 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
get_filename_component(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(NOT REVIEW_PLAYER_BUILD)
  message(FATAL_ERROR "say -DREVIEW_PLAYER_BUILD=<build folder of v2, with the player built>")
endif()
set(REVIEW_ANALYSIS "${MB_ROOT}/frontends/win32/analysis_window.cpp" CACHE FILEPATH "the Analysis window's source")
set(REVIEW_PRIVATE "${MB_ROOT}/frontends/win32/private_synths_ui.cpp" CACHE FILEPATH "the BASSMIDI window's source")
file(GLOB PLAYER_OBJECTS "${REVIEW_PLAYER_BUILD}/midibn-win32.dir/Release/*.obj")
if(NOT PLAYER_OBJECTS)
  message(FATAL_ERROR "no object files of the player in ${REVIEW_PLAYER_BUILD}/midibn-win32.dir/Release")
endif()
file(GLOB PLAYER_RESOURCES "${REVIEW_PLAYER_BUILD}/midibn-win32.dir/Release/*.res")   # (its pixel font)
file(GLOB PLAYER_LIBS "${REVIEW_PLAYER_BUILD}/Release/midibn_*.lib")

function(review_test name without)
  add_executable(${name} ${name}.cpp)
  set(objects ${PLAYER_OBJECTS})
  list(FILTER objects EXCLUDE REGEX "/(main|${without})\\.obj$")
  target_include_directories(${name} PRIVATE "${MB_ROOT}/frontends/win32" "${MB_ROOT}/synths/win-integrated" "${MB_ROOT}/synths/desktop-common/src"
    "${MB_ROOT}/platform/android/synth" "${REVIEW_PLAYER_BUILD}/sonivox-win64/host_src" "${MB_ROOT}/android/third_party/sonivox/host_src"
    "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
  target_compile_definitions(${name} PRIVATE UNICODE _UNICODE NOMINMAX REVIEW_ANALYSIS="${REVIEW_ANALYSIS}" REVIEW_PRIVATE="${REVIEW_PRIVATE}")
  target_link_libraries(${name} PRIVATE ${objects} ${PLAYER_RESOURCES} ${PLAYER_LIBS} winmm advapi32 shell32 comctl32 comdlg32 user32 gdi32 ole32 oleaut32 oleacc setupapi psapi version)
endfunction()
review_test(analysis_window_size_test analysis_window)   # <a MIDI file>
set(REVIEW_CONTROLS "${MB_ROOT}/frontends/win32" CACHE PATH "the folder with controls.cpp and controls_input.cpp")
review_test(input_controls_test "controls|controls_input")   # no arguments
target_sources(input_controls_test PRIVATE "${REVIEW_CONTROLS}/controls.cpp" "${REVIEW_CONTROLS}/controls_input.cpp")
review_test(analysis_window_focus_test analysis_window)   # <a MIDI file>
review_test(font_report_label_test private_synths_ui)
target_sources(font_report_label_test PRIVATE "${MB_ROOT}/synths/win-integrated/bassmidi_win_output.cpp" "${MB_ROOT}/synths/win-integrated/bass_api.cpp"
    "${MB_ROOT}/synths/ownsynth/ownsynth_sfz.cpp" "${MB_ROOT}/synths/ownsynth/ownsynth_vorbis.cpp")   # (not in the public player)
target_compile_definitions(font_report_label_test PRIVATE MIDIBN_OWNSFZ_NO_DRFLAC_IMPL)   # (dr_flac is in the Sonivox library)
review_test(soundfont_list_test private_synths_ui)   #
target_sources(soundfont_list_test PRIVATE "${MB_ROOT}/synths/win-integrated/bassmidi_win_output.cpp" "${MB_ROOT}/synths/win-integrated/bass_api.cpp"
    "${MB_ROOT}/synths/ownsynth/ownsynth_sfz.cpp" "${MB_ROOT}/synths/ownsynth/ownsynth_vorbis.cpp")
target_compile_definitions(soundfont_list_test PRIVATE MIDIBN_OWNSFZ_NO_DRFLAC_IMPL)
review_test(kdmapi_long_path_test no_object)   # <the bridge DLL of this size>
target_include_directories(kdmapi_long_path_test BEFORE PRIVATE "${MB_ROOT}/platform/win32")
review_test(bridge_long_path_test no_object)   # <the bridge DLL of this size>
target_include_directories(bridge_long_path_test BEFORE PRIVATE "${MB_ROOT}/platform/win32")
set(REVIEW_KDMAPI "" CACHE FILEPATH "another kdmapi_midi_output.cpp, in place of the player's")
if(REVIEW_KDMAPI)
  target_sources(kdmapi_long_path_test PRIVATE "${REVIEW_KDMAPI}")
  target_include_directories(kdmapi_long_path_test PRIVATE "${MB_ROOT}/synths/kdmapi-bridge")
  target_sources(bridge_long_path_test PRIVATE "${REVIEW_KDMAPI}")
  target_include_directories(bridge_long_path_test PRIVATE "${MB_ROOT}/synths/kdmapi-bridge")
endif()
add_executable(stay_in_back_test stay_in_back_test.cpp)   # ; -DREVIEW_BACK=<another stay_in_back.h>
target_include_directories(stay_in_back_test PRIVATE "${MB_ROOT}/frontends/win32")
if(REVIEW_BACK)
  target_compile_definitions(stay_in_back_test PRIVATE REVIEW_BACK="${REVIEW_BACK}")
endif()
target_link_libraries(stay_in_back_test PRIVATE user32)
add_executable(player_files_test player_files_test.cpp)   # <player.exe> <a made-up MIDI file>
target_compile_definitions(player_files_test PRIVATE UNICODE _UNICODE)
target_link_libraries(player_files_test PRIVATE user32 shell32)
add_executable(slow_soundfont_test slow_soundfont_test.cpp)   # <player.exe> <a MIDI file of over 60 seconds> <a soundfont>
target_compile_definitions(slow_soundfont_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(slow_soundfont_test PRIVATE user32)
add_executable(main_window_size_test main_window_size_test.cpp)   # <player.exe>
target_compile_definitions(main_window_size_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(main_window_size_test PRIVATE user32)
add_executable(settings_place_test settings_place_test.cpp)   # <player.exe>
target_compile_definitions(settings_place_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(settings_place_test PRIVATE user32)
set(REVIEW_LABELS "${MB_ROOT}/frontends/win32/vlabels.h" CACHE FILEPATH "the drawn labels' source")
# window_labels_test: no arguments. Without the player's objects: they hold vlabels.h's inline functions of their own build,
# and the linker took those in place of the ones under test.
add_executable(window_labels_test window_labels_test.cpp "${MB_ROOT}/frontends/win32/ui_common.cpp")
target_include_directories(window_labels_test PRIVATE "${MB_ROOT}/frontends/win32" "${MB_ROOT}/core/include" "${MB_ROOT}/platform/win32")
target_compile_definitions(window_labels_test PRIVATE UNICODE _UNICODE NOMINMAX REVIEW_LABELS="${REVIEW_LABELS}")
target_link_libraries(window_labels_test PRIVATE ${PLAYER_LIBS} winmm version psapi user32 gdi32 ole32 oleaut32 comctl32 uxtheme advapi32 shell32)
set(REVIEW_CHANNELS "${MB_ROOT}/frontends/win32/channels_window.cpp" CACHE FILEPATH "the Channels window's source")
set(REVIEW_FORM "${MB_ROOT}/frontends/win32/synth_form.cpp" CACHE FILEPATH "the synth windows' source")
review_test(file_box_test "channels_window|synth_form")   # <a new folder> [short]
target_sources(file_box_test PRIVATE "${REVIEW_FORM}" "${MB_ROOT}/frontends/win32/midibn-win32.manifest")
target_compile_definitions(file_box_test PRIVATE REVIEW_CHANNELS="${REVIEW_CHANNELS}")
add_executable(main_window_play_test main_window_play_test.cpp)   # <player.exe>
target_compile_definitions(main_window_play_test PRIVATE UNICODE _UNICODE NOMINMAX)
target_link_libraries(main_window_play_test PRIVATE user32 shell32)
