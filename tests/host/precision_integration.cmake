add_executable(precision_integration
    ${CMAKE_CURRENT_LIST_DIR}/test_precision_integration.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/app_pipeline.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/app_profiles.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/orientation.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/neutral_confidence.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/mouse_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/motion_profiles.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/gyro_bias/gyro_bias.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/gyro_bias/gyro_bias_robust.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/touch_buttons.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_report.c)
target_include_directories(precision_integration PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/board/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/gyro_bias/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_input/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/include)
target_compile_features(precision_integration PRIVATE c_std_11)
target_compile_options(precision_integration PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(precision_integration PRIVATE m)
add_test(NAME precision_integration COMMAND precision_integration)
