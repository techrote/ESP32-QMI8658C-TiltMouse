add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../../tools/replay
    ${CMAKE_CURRENT_BINARY_DIR}/precision_replay)
add_test(NAME precision_replay_schema
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/test_precision_replay.py
        $<TARGET_FILE:tm_replay>)
add_test(NAME target_acquisition_instrument
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/test_target_acquisition.py
        --runner $<TARGET_FILE:tm_replay>)
