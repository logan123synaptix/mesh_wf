# app - the ONLY module that attaches SynaptixSDK to the firmware executable.
#
# IMPORTANT: plain signature (no PRIVATE/PUBLIC) on purpose. The CubeMX file
# cmake/stm32cubemx/CMakeLists.txt links ${CMAKE_PROJECT_NAME} with the plain
# signature, and CMake forbids mixing plain and keyword forms on one target.

target_link_libraries(${CMAKE_PROJECT_NAME}
    sx_libs
    sx_components
    sx_services
    sx_ports
)

target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # app_init() / app_run(): the super-loop entry points called by main()
    app.c
    # SimplePLC + ST67 glue (engine step, ST67 state machine, IWDG step)
    $<TARGET_OBJECTS:meshwf_splc_port>
)

# main.c includes "app.h" (this directory).
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR})

# Non-OS build: no FreeRTOS, no MX_FREERTOS_Init(), no splc_platform_freertos
# (SX_OS_USE_FREERTOS = 0 in splcopts.h). main.c calls app_init()/app_run().
target_link_options(${CMAKE_PROJECT_NAME} PRIVATE
    # No EN pin: recover a missing "ready" banner with AT+RST
    # (libs/st67w611/port/src/st67w611_ready_recover.c)
    -Wl,--wrap=W61_WaitForReady
)