#include "app.h"
#include "splc_port.h"

/*
 * Super-loop of the non-OS firmware (branch non_os). main() calls app_init() once, then app_run() forever.
 * All the work is in ports/splc_port (splc_host_init / splc_host_run): engine, IWDG supervisor and the ST67
 * state machine. app_run() can take seconds (blocking ST67 calls); the pump runs the engine and the IWDG
 * supervisor during those waits (libs/st67w611/port/nos/include/nos_rtos.h).
 */

void app_init(void)
{
    if (!splc_host_init()) {
        /* Logger is not necessarily up. The IWDG (when enabled) resets the board if the pump never runs. */
    }
}

void app_run(void)
{
    splc_host_run();
}