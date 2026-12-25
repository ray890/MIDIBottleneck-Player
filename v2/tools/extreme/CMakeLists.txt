# the finished player's engine and built-in synths playing a section of a huge song in real time without a sound device (Windows x64).
#   cmake -S v2/tools/extreme -B <folder> -A x64; cmake --build <folder> --config Release --target midibn-real-play
cmake_minimum_required(VERSION 3.20)
project(midibn_extreme LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/Zi)   # names for the profile; the code itself stays as in the player
add_link_options(/DEBUG /OPT:REF /OPT:ICF)
get_filename_component(XV2 "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_subdirectory("${XV2}" v2 EXCLUDE_FROM_ALL)
add_executable(midibn-song-look song_look.cpp)
target_compile_definitions(midibn-song-look PRIVATE _CRT_SECURE_NO_WARNINGS)
add_executable(midibn-real-play real_play.cpp)
target_compile_definitions(midibn-real-play PRIVATE _CRT_SECURE_NO_WARNINGS)
target_compile_options(midibn-real-play PRIVATE /utf-8 /wd4996)
target_include_directories(midibn-real-play PRIVATE "${XV2}/synths/win-integrated" "${XV2}/platform/win32" "${XV2}/platform/win32/src" "${XV2}/platform/win32/include")
target_link_libraries(midibn-real-play PRIVATE midibn_synth_sonivox_win midibn_synth_fm_win midibn_platform_win32 midibn_core dbghelp)
