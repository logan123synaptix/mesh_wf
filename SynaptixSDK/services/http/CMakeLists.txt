# services/http - HTTP client of SimplePLC over the ST67 vendor sockets (non-OS build only).
# w6x_net.c is already built by the st67w611 facade; only its headers are needed here.
set(ST67_VENDOR_DRV "${ST67W611_VENDOR_DIR}/Middlewares/ST/ST67W6X_Network_Driver")

add_library(sx_http STATIC sx_http.c sx_sockprobe.c)   # sx_sockprobe.c: TEMPORARY test aid (branch test/socket_probe)
target_include_directories(sx_http PUBLIC ${CMAKE_CURRENT_LIST_DIR})
target_include_directories(sx_http PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../libs/st67w611/inc
    ${CMAKE_CURRENT_LIST_DIR}/../../libs/st67w611/port/include
    ${ST67_VENDOR_DRV}/Api
    ${ST67_VENDOR_DRV}/Core
    ${ST67_VENDOR_DRV}/Core/Inc
    ${ST67_VENDOR_DRV}/Driver/W61_at
    ${ST67_VENDOR_DRV}/Driver/W61_bus
    ${ST67_VENDOR_DRV}/Utils/Logging
    ${ST67_VENDOR_DRV}/Utils/Misc
)
target_compile_definitions(sx_http PUBLIC SPLC_HTTP_HOST=1)
target_link_libraries(sx_http PUBLIC splc st67w611 PRIVATE stm32cubemx)