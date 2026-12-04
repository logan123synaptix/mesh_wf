#ifndef SPLC_PORT_H
#define SPLC_PORT_H

/*
 * splc_port - product glue of the Wi-Fi IO board (meshwf): starts SimplePLC and the ST67W611 bring-up in
 * the NON-OS super-loop (branch non_os). No CubeMX file is edited.
 *
 * Started by SynaptixSDK/app/app.c: main() calls app_init() once (-> splc_host_init()), then app_run()
 * in `while (1)` (-> splc_host_run()).
 *
 * No tasks. What used to be tasks:
 *   SPLC   a pump STEP (engine_step): plc_engine_poll() + sx_mqtt_pump() + boot button. Runs from
 *          nos_pump(), i.e. once per app_run() pass AND while any blocking ST67 call waits.
 *   ST67   a state machine in splc_host_run(): PROBE (module on RDY, every 5 s) -> BRINGUP (st67w611_init/
 *          start, blocking but pumped) -> SERVICE (splc_wifi_port_service + sx_mqtt_service).
 *   WDT    a pump step (splc_wdt_port.c): plc_wdt_service() every SPLC_WDG_SERVICE_MS.
 *   MBTCP  not yet (phase 2): compiled out unless the CMake option SPLC_MODBUS_TCP_ENABLE is ON.
 * SimplePLC is single-threaded by design; here the engine step is "reentrancy-guarded" by the pump (a step
 * that is already running is skipped), so tags, rules and the Modbus draft are only touched from one stack
 * frame at a time.
 */

#include <stdbool.h>
#include "splc_opt.h"   /* SPLC_MQTT_ENABLE */

#ifdef __cplusplus
extern "C" {
#endif

/* Wi-Fi/ST67 state machine: bring-up (init + start), then the worker of splc_wifi_port.c (connect / scan /
 * IP polling of the SimplePLC Wi-Fi block). 0 = no ST67 at all. */
#ifndef SPLC_HOST_WIFI_TASK
#define SPLC_HOST_WIFI_TASK          1
#endif

/* Pass of the SERVICE state: wait for a Wi-Fi command at most this long (the wait runs the pump).
 * With MQTT on, the same pass sends the queued publishes (one per pass), so it is shorter. */
#ifndef SPLC_HOST_ST67_LOOP_MS
#if SPLC_MQTT_ENABLE
#define SPLC_HOST_ST67_LOOP_MS   50U
#else
#define SPLC_HOST_ST67_LOOP_MS   250U
#endif
#endif

/* One-time start-up (from app_init()): IWDG hooks, engine init, pump steps. Returns false when a step cannot
 * be registered. Safe to call twice (the second call returns false and does nothing). */
bool splc_host_init(void);

/* One pass of the main loop (from app_run()): nos_pump() + the ST67 state machine. A pass can last seconds
 * (blocking ST67 calls); the pump keeps the engine and the IWDG alive meanwhile. */
void splc_host_run(void);

#ifdef __cplusplus
}
#endif

#endif /* SPLC_PORT_H */