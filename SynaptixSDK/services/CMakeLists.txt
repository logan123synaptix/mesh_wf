# services - middleware. Exposes one INTERFACE target: sx_services.
#
# services/mqtt (sx_mqtt) bridges SimplePLC and the module's MQTT client.
# services/http (sx_http) is the HTTP client of SimplePLC (non-OS build only).
# Same pattern as components/: one STATIC library per service, linked into sx_services.
add_subdirectory(mqtt)

add_library(sx_services INTERFACE)
target_link_libraries(sx_services INTERFACE sx_mqtt)
if(ST67W611_NON_OS)
    add_subdirectory(http)
    target_link_libraries(sx_services INTERFACE sx_http)
    add_subdirectory(tcp)
    target_link_libraries(sx_services INTERFACE sx_tcp)
endif()