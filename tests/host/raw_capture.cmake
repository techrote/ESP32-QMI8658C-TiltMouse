add_executable(raw_capture
    ${CMAKE_CURRENT_LIST_DIR}/test_raw_capture.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/raw_capture/raw_capture.c)
target_include_directories(raw_capture PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/raw_capture/include)
target_compile_features(raw_capture PRIVATE c_std_11)
target_compile_options(raw_capture PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME raw_capture COMMAND raw_capture)
add_test(NAME raw_capture_decoder
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_LIST_DIR}/test_raw_capture_decoder.py $<TARGET_FILE:raw_capture>)
