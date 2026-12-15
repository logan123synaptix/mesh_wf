/**
 * @file sx_sockprobe.h
 * @brief TEMPORARY test aid (branch test/socket_probe only): which of the module's 5 connections are in use?
 *
 * Question: does the module's MQTT client use one of the 5 connections (W61_NET_MAX_CONNECTIONS)?
 * Switch: SPLC_SOCKPROBE = 1 builds the probe, 0 builds nothing (empty inline function). Default 1 on the test
 * branch; it can be overridden with -DSPLC_SOCKPROBE=0. The probe lives here, not in main.c, because the vendor
 * header w6x_api.h is only visible to the targets that list the vendor Api directory (sx_http does).
 *
 * Call sx_sockprobe_step() once per loop pass, AFTER app_run(): Wi-Fi, MQTT, HTTP and Modbus TCP all run
 * inside host_service() called by app_run(), so the probe must never run before it.
 */
#ifndef SX_SOCKPROBE_H
#define SX_SOCKPROBE_H

#include <stdbool.h>

#ifndef SPLC_SOCKPROBE
#define SPLC_SOCKPROBE 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if SPLC_SOCKPROBE
/* wifi_ip: Wi-Fi has an IP. mqtt_up: MQTT session is connected. Non-blocking apart from the module queries. */
void sx_sockprobe_step(bool wifi_ip, bool mqtt_up);
#else
static inline void sx_sockprobe_step(bool wifi_ip, bool mqtt_up) { (void)wifi_ip; (void)mqtt_up; }
#endif

#ifdef __cplusplus
}
#endif

#endif /* SX_SOCKPROBE_H */