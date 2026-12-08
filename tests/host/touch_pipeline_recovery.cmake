add_executable(touch_pipeline_recovery
    ${CMAKE_CURRENT_LIST_DIR}/test_touch_pipeline_recovery.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/app_pipeline.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/orientation.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/neutral_confidence.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/mouse_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/touch_buttons.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_report.c)
target_include_directories(touch_pipeline_recovery PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_input/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/include)
target_compile_features(touch_pipeline_recovery PRIVATE c_std_11)
target_compile_options(touch_pipeline_recovery PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(touch_pipeline_recovery PRIVATE m)
add_test(NAME touch_pipeline_recovery COMMAND touch_pipeline_recovery)
