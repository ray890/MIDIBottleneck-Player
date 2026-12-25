# stage_bench: the integrated synths' event buffer cost per message. Standalone timing project: no sound, no synth.
#   cmake -S v2/tools/stage_bench -B <build folder>-x64 -G "Visual Studio 17 2022" -A x64
#   cmake --build <dir> --config Release -- /m:4
# Run: stage_bench.exe [seconds per run, default 1] [runs, default 5] [only rows whose name contains this text, e.g. FULLQ]
cmake_minimum_required(VERSION 3.20)
project(midibn_stage_bench LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
set(MB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(stage_bench stage_bench.cpp "${MB_ROOT}/core/src/output/synth_event_buffer.cpp")
target_include_directories(stage_bench PRIVATE "${MB_ROOT}/core/include")
target_compile_definitions(stage_bench PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
