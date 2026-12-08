# TM-009 transport regressions. Included by the parent host CMakeLists.txt.
add_executable(transport_recovery
    ${CMAKE_CURRENT_LIST_DIR}/test_transport_recovery.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_report.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_transport.c)
target_include_directories(transport_recovery PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/include)
target_compile_features(transport_recovery PRIVATE c_std_11)
target_compile_options(transport_recovery PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME transport_recovery COMMAND transport_recovery)

add_executable(app_transport_fault_fence
    ${CMAKE_CURRENT_LIST_DIR}/test_app_transport_fault_fence.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/app_pipeline.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/orientation.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/neutral_confidence.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/mouse_motion.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/touch_buttons.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_report.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_transport.c)
target_include_directories(app_transport_fault_fence PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../components/app_pipeline/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/orientation/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_motion/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_buttons/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/touch_input/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/include)
target_compile_features(app_transport_fault_fence PRIVATE c_std_11)
target_compile_options(app_transport_fault_fence PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(app_transport_fault_fence PRIVATE m)
add_test(NAME app_transport_fault_fence COMMAND app_transport_fault_fence)

add_executable(espnow_adapter
    ${CMAKE_CURRENT_LIST_DIR}/test_espnow_adapter.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/espnow_mouse/espnow_mouse.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/espnow_mouse/espnow_codec.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/espnow_mouse/espnow_health.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_report.c
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/mouse_transport.c)
target_include_directories(espnow_adapter PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/espnow_fakes
    ${CMAKE_CURRENT_LIST_DIR}/fakes
    ${CMAKE_CURRENT_LIST_DIR}/../../components/espnow_mouse/include
    ${CMAKE_CURRENT_LIST_DIR}/../../components/mouse_report/include)
target_compile_features(espnow_adapter PRIVATE c_std_11)
target_compile_options(espnow_adapter PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(espnow_adapter PRIVATE OpenSSL::Crypto)
add_test(NAME espnow_production_adapter COMMAND espnow_adapter)
add_test(NAME espnow_startup_cleanup COMMAND espnow_adapter --startup-cleanup)

# Optional exact companion checkout. Receiver source remains receiver-owned;
# the standalone runner verifies its pin and hashes the compiled source.
if(DEFINED TM_FNR_SOURCE_DIR)
    add_test(NAME receiver_interoperability
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_LIST_DIR}/../../tools/run_receiver_interop.py
            --receiver ${TM_FNR_SOURCE_DIR}
            --output ${CMAKE_CURRENT_BINARY_DIR}/receiver-interop)
endif()
