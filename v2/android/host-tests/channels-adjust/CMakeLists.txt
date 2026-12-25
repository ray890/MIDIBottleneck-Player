# The PC test of Android's "Adjust channels" (../channels_adjust_test.cpp) with the shared core; run by ../run-channels-adjust-test.cmd.
cmake_minimum_required(VERSION 3.20)
project(channels_adjust_test C CXX)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)   # as the core itself
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_subdirectory(../../.. v2 EXCLUDE_FROM_ALL)
add_executable(channels-adjust-test ../channels_adjust_test.cpp)
target_link_libraries(channels-adjust-test PRIVATE midibn_core)
