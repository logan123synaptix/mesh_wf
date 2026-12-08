# splc_port - SimplePLC + ST67 start-up glue of the meshwf board.
#
# Target name is meshwf_splc_port on purpose: `splc_port` is already the Layer 3.5
# target inside libs/simple_plc.
#
# OBJECT library, not STATIC: app/CMakeLists.txt adds $<TARGET_OBJECTS:meshwf_splc_port>
# to the executable (nos_assert_failed() overrides a weak symbol of the shim: it must not
# be dropped from a static archive).
#
# This directory also holds splcopts.h (libs/CMakeLists.txt sets SPLC_OPTS_DIR here).
add_library(meshwf_splc_port OBJECT
    splc_port.c
    splc_wifi_port.c
    splc_rtc_port.c
    splc_indicators_port.c
    splc_boot_button_port.c
    splc_wdt_port.c
    # TEMPORARY: ECC timing
    plc_ecc_bench.c
    ../../libs/simple_plc/libs/micro_ecc/uECC.c
)
target_include_directories(meshwf_splc_port PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../libs/simple_plc/libs/micro_ecc
)
set_source_files_properties(../../libs/simple_plc/libs/micro_ecc/uECC.c PROPERTIES COMPILE_OPTIONS "-O2")

target_include_directories(meshwf_splc_port PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}
)

# app_config.h (default Wi-Fi network, default broker) lives in SynaptixSDK/app.
target_include_directories(meshwf_splc_port PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../app
)

target_link_libraries(meshwf_splc_port PRIVATE
    splc
    st67w611        # ST67_NON_OS + the non-OS shim include dir (nos_rtos.h)
    sx_st67         # SPLC_MODBUS_TCP when the Modbus TCP option is ON
    st67w611_port
    sx_mqtt
    sx_rtc
    stm32cubemx
)