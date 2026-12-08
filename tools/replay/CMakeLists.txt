cmake_minimum_required(VERSION 3.16)
project(tiltmouse_replay LANGUAGES C)
get_filename_component(TM_DEFAULT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(TM_SOURCE_ROOT "${TM_DEFAULT_ROOT}" CACHE PATH "Firmware source root")
option(TM_REFERENCE_ONLY "Compile against frozen PR25 source" OFF)
set(TM_COMPONENTS app_pipeline orientation mouse_motion gyro_bias touch_buttons mouse_report)
set(TM_SOURCES replay.c)
foreach(component IN LISTS TM_COMPONENTS)
    list(APPEND TM_SOURCES "${TM_SOURCE_ROOT}/components/${component}/${component}.c")
endforeach()
list(APPEND TM_SOURCES "${TM_SOURCE_ROOT}/components/mouse_report/mouse_transport.c")
add_executable(tm_replay ${TM_SOURCES})
target_compile_features(tm_replay PRIVATE c_std_11)
target_compile_options(tm_replay PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(tm_replay PRIVATE m)
foreach(component IN LISTS TM_COMPONENTS)
    target_include_directories(tm_replay PRIVATE "${TM_SOURCE_ROOT}/components/${component}/include")
endforeach()
target_include_directories(tm_replay PRIVATE
    "${TM_SOURCE_ROOT}/components/board/include"
    "${TM_SOURCE_ROOT}/components/touch_input/include")
if(NOT TM_REFERENCE_ONLY)
    target_compile_definitions(tm_replay PRIVATE TM_REPLAY_PROFILES=1)
    target_sources(tm_replay PRIVATE
        "${TM_SOURCE_ROOT}/components/app_pipeline/app_profiles.c"
        "${TM_SOURCE_ROOT}/components/orientation/neutral_confidence.c"
        "${TM_SOURCE_ROOT}/components/mouse_motion/motion_profiles.c"
        "${TM_SOURCE_ROOT}/components/gyro_bias/gyro_bias_robust.c")
endif()
