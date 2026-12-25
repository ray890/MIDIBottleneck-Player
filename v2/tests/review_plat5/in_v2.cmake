# adds stop_never_returns_test to a normal v2 build without a change to v2/CMakeLists.txt:
#   cmake -S v2 -B <build folder> ... -DCMAKE_PROJECT_INCLUDE=<full path of this file>     then build the target stop_never_returns_test
set(REVIEW_PLAT5_DIR "${CMAKE_CURRENT_LIST_DIR}")
function(review_plat5_targets)
  add_executable(stop_never_returns_test "${REVIEW_PLAT5_DIR}/stop_never_returns_test.cpp")
  target_link_libraries(stop_never_returns_test PRIVATE ${MIDIBN_PLATFORM})
  if(NOT MIDIBN_XP)   # (a trial by hand; the sound headers it needs do not compile with the XP tools)
    add_executable(real_synth_stop_trial "${REVIEW_PLAT5_DIR}/../review_plat6/real_synth_stop_trial.cpp")   #
    target_link_libraries(real_synth_stop_trial PRIVATE ${MIDIBN_PLATFORM} winmm ole32)
  endif()
  add_executable(short_of_memory_test "${REVIEW_PLAT5_DIR}/../review_plat7/short_of_memory_test.cpp")   #
  target_link_libraries(short_of_memory_test PRIVATE ${MIDIBN_PLATFORM})
  if(MIDIBN_XP)   # these programs come after v2/CMakeLists.txt gave every XP program this option
    foreach(t stop_never_returns_test short_of_memory_test)
      target_compile_options(${t} PRIVATE /Zc:twoPhase-)
    endforeach()
  endif()
endfunction()
if(NOT COMMAND review_plat5_done)
  function(review_plat5_done)
  endfunction()
  cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL review_plat5_targets)
endif()
