get_target_property(TM_RAW_MAIN_SOURCES app_main_timing SOURCES)
get_target_property(TM_RAW_MAIN_INCLUDES app_main_timing INCLUDE_DIRECTORIES)
list(FILTER TM_RAW_MAIN_SOURCES EXCLUDE REGEX "test_app_main_timing\\.c$")
add_executable(app_main_capture
    ${CMAKE_CURRENT_LIST_DIR}/test_app_main_capture.c
    ${TM_RAW_MAIN_SOURCES}
    ${CMAKE_CURRENT_LIST_DIR}/../../components/raw_capture/raw_capture.c)
target_include_directories(app_main_capture PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../main
    ${CMAKE_CURRENT_LIST_DIR}/raw_main_fakes
    ${CMAKE_CURRENT_LIST_DIR}/../../components/raw_capture/include
    ${TM_RAW_MAIN_INCLUDES})
target_compile_definitions(app_main_capture PRIVATE
    CONFIG_TILTMOUSE_USB_DIAGNOSTICS=1 CONFIG_TILTMOUSE_RAW_STREAM=1)
target_compile_features(app_main_capture PRIVATE c_std_11)
target_compile_options(app_main_capture PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(app_main_capture PRIVATE m)
add_test(NAME app_main_capture COMMAND app_main_capture)
