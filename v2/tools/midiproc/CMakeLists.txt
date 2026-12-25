# offline experiment, not part of the player's build. See README.md.
cmake_minimum_required(VERSION 3.20)
project(midiproc CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
add_compile_options(/W4 /utf-8)
add_compile_definitions(_WIN32_WINNT=0x0A00 UNICODE _UNICODE)
add_executable(midiproc-send midiproc_send.cpp)
add_executable(midiproc-helper midiproc_helper.cpp)
