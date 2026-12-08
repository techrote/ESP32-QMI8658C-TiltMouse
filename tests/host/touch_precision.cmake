add_executable(touch_precision
    ${CMAKE_CURRENT_LIST_DIR}/test_touch_precision.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/touch_buttons.c)
target_include_directories(touch_precision PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_input/include)
target_compile_features(touch_precision PRIVATE c_std_11)
target_compile_options(touch_precision PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME touch_precision COMMAND touch_precision)

add_executable(touch_replay
    ${CMAKE_CURRENT_LIST_DIR}/../../tools/touch_replay.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/touch_buttons.c)
target_include_directories(touch_replay PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_input/include)
target_compile_features(touch_replay PRIVATE c_std_11)
target_compile_options(touch_replay PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME touch_replay_schema
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_LIST_DIR}/test_touch_replay.py $<TARGET_FILE:touch_replay>)
add_test(NAME touch_comparison
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_LIST_DIR}/../../tools/compare_touch.py
        --replay $<TARGET_FILE:touch_replay>
        --output ${CMAKE_CURRENT_BINARY_DIR}/touch-comparison --check)
