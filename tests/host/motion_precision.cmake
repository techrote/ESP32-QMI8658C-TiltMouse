# Included by the parent host suite. No target-hardware dependencies.
add_executable(precision_motion
    ${CMAKE_CURRENT_LIST_DIR}/test_precision_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/orientation.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/neutral_confidence.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/mouse_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/motion_profiles.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/gyro_bias/gyro_bias.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/gyro_bias/gyro_bias_robust.c)
target_include_directories(precision_motion PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/gyro_bias/include)
target_compile_features(precision_motion PRIVATE c_std_11)
target_compile_options(precision_motion PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(precision_motion PRIVATE m)
add_test(NAME precision_motion COMMAND precision_motion)

# Explicitly invoked host throughput instrument; timing is not a CTest gate.
add_executable(benchmark_motion EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_LIST_DIR}/../../tools/benchmark_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/orientation.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/mouse_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/motion_profiles.c)
target_include_directories(benchmark_motion PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/include)
target_compile_definitions(benchmark_motion PRIVATE TM_BENCH_PROFILES=1)
target_compile_features(benchmark_motion PRIVATE c_std_11)
target_compile_options(benchmark_motion PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(benchmark_motion PRIVATE m)
