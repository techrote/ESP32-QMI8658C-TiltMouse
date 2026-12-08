# Policy/binding tests use synthetic metadata and require no target toolchain.
add_test(NAME firmware_evidence
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/test_firmware_evidence.py)
