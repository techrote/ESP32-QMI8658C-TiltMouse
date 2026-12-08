# Include after precision_replay.cmake, which owns the shared tm_replay target
# and the original fixed-controller tests. This is a separate identification
# study with no per-profile dynamic controller tuning.
add_test(NAME identified_target_acquisition_instrument
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_LIST_DIR}/test_identified_target_acquisition.py
        --runner $<TARGET_FILE:tm_replay>)
set_tests_properties(identified_target_acquisition_instrument PROPERTIES TIMEOUT 120)
