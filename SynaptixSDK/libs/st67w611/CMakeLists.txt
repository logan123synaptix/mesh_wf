# CMake build configuration for the standalone ST67W611 Wi-Fi Driver Library
add_library(st67w611 STATIC)

set(ST67W611_VENDOR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../x-cube-st67w61"
    CACHE PATH "X-CUBE-ST67W61 vendor directory")
set(ST67W611_ARCH "T02" CACHE STRING "ST67 architecture (T01 or T02)")
set_property(CACHE ST67W611_ARCH PROPERTY STRINGS T01 T02)

# ON  = no operating system: the FreeRTOS-API shim (port/nos) and its pump replace FreeRTOS, and the vendor
#       tasks run as steps added by wrappers (port/nos/vendor_wrap). The vendor sources are never modified.
# OFF = FreeRTOS from the stm32cubemx target, the vendor files build as they are.
option(ST67W611_NON_OS "Build the ST67 driver without an RTOS (non-OS shim + pump)" ON)

if(NOT ST67W611_ARCH STREQUAL "T01" AND NOT ST67W611_ARCH STREQUAL "T02")
    message(FATAL_ERROR "ST67W611_ARCH must be T01 or T02")
endif()

if(ST67W611_ARCH STREQUAL "T01")
    target_compile_definitions(st67w611 PUBLIC ST67_ARCH=1)
else()
    target_compile_definitions(st67w611 PUBLIC ST67_ARCH=2)
endif()

# Backend file names are lower case (st67w611_backend_t01.c): Windows does not care,
# Linux does.
string(TOLOWER "${ST67W611_ARCH}" ST67W611_ARCH_LC)

if(NOT EXISTS "${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver")
    message(FATAL_ERROR "ST67W611 vendor driver not found: ${ST67W611_VENDOR_DIR}")
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/vendor-version.cmake)
message(STATUS "st67w611 vendor ${ST67W611_VENDOR_RELEASE} (${ST67W611_VENDOR_COMMIT})")

# The user must provide the include path for st67w611_conf.h in their project.
# Example: target_include_directories(st67w611 PUBLIC ${CMAKE_SOURCE_DIR}/Core/Inc)

target_sources(st67w611 PRIVATE
    # Vendor Core
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Core/w6x_sys.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Core/w6x_wifi.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Core/w6x_net.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Core/w6x_netif.c
    # Vendor Driver/W61_bus
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_bus/w61_io.c
    # Vendor Driver/W61_at
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_at/w61_at_sys.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_at/w61_at_wifi.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_at/w61_at_net.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_at/modem_cmd_handler.c
    # Vendor Utils
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Utils/Misc/common_parser.c
    
    ${CMAKE_CURRENT_SOURCE_DIR}/src/st67w611.c
    ${CMAKE_CURRENT_SOURCE_DIR}/port/src/st67w611_port.c
    ${CMAKE_CURRENT_SOURCE_DIR}/port/src/st67w611_vendor_bridge.c
    ${CMAKE_CURRENT_SOURCE_DIR}/port/src/st67w611_ready_recover.c
    ${CMAKE_CURRENT_SOURCE_DIR}/port/src/st67w611_ble_stub.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/backend/st67w611_backend_${ST67W611_ARCH_LC}.c
)

# Only our facade and port/config headers are public. Vendor headers remain
# private implementation details of this target.
target_include_directories(st67w611 PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

set(ST67W611_VENDOR_TASK_SOURCES
    # The three vendor files that own an RTOS task (SPI engine, AT receive, log output)
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_bus/spi_iface.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_at/w61_at_common.c
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Utils/Logging/logging.c
)

if(ST67W611_NON_OS)
    message(STATUS "st67w611: NON-OS build (FreeRTOS-API shim, pump); vendor sources are NOT modified")
    # PUBLIC: the host also includes FreeRTOS.h / task.h (vTaskDelay) and nos_rtos.h (nos_pump).
    # These headers must come before any real FreeRTOS include path.
    target_include_directories(st67w611 BEFORE PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/port/nos/include)
    target_compile_definitions(st67w611 PUBLIC ST67_NON_OS=1)
    # The three task-owning vendor files are built through wrappers that #include the unmodified vendor
    # source and add a non-blocking step for its task (port/nos/include/nos_vendor.h).
    target_sources(st67w611 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/port/nos/nos_rtos.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/nos/vendor_wrap/nos_spi_iface.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/nos/vendor_wrap/nos_w61_at_common.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/nos/vendor_wrap/nos_logging.c
        ${CMAKE_CURRENT_SOURCE_DIR}/port/nos/vendor_wrap/nos_vendor_adapt.c
    )
else()
    message(STATUS "st67w611: FreeRTOS build (vendor code unchanged)")
    target_sources(st67w611 PRIVATE ${ST67W611_VENDOR_TASK_SOURCES})
endif()

target_include_directories(st67w611 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/backend
    ${CMAKE_CURRENT_SOURCE_DIR}/port/include
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Api
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Core
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Core/Inc
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_at
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Driver/W61_bus
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Utils/Logging
    ${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver/Utils/Misc
)

# NOTE: The parent project provides the RTOS and HAL through the stm32cubemx target.
# The concrete SPI/GPIO implementation is supplied by the consumer port target.
# Vendor sources remain private implementation details of this target.
target_link_libraries(st67w611 PRIVATE stm32cubemx)