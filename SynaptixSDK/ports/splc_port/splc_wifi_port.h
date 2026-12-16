/**
 * @file splc_wifi_port.h
 * @brief Glue between SimplePLC's Wi-Fi block (plc_wifi, ICD WIFI-004, 0x1300..0x13FF)
 *        and the ST67W611 facade (libs/st67w611, AT mode T01) of the meshwf board.
 *
 * plc_wifi owns no radio: it keeps what the App wrote and calls the NON-BLOCKING
 * functions registered here (engine task). Everything slow (connect, scan, IP query)
 * runs in the EXISTING "ST67" task of splc_port.c - no extra task, no extra stack
 * (the FreeRTOS heap of this board is only 32 KB). The callbacks only set a flag or
 * copy a cached value and return at once.
 *
 * Wiring (see splc_port.c):
 *   engine task : plc_engine_init();  splc_wifi_port_init();
 *   ST67 task   : st67w611_init/start OK -> splc_wifi_port_set_ready(true);
 *                 then loop { splc_wifi_port_service(250); ... }
 *   st67 event_cb: splc_wifi_port_on_event(event, data);
 *
 * What the ST67 facade can and cannot report (read in libs/st67w611, not assumed):
 *   - AUTH_FAILED / SSID_NOT_FOUND are not distinguished: a failed connect is reported as
 *     DISCONNECTED with error_code 3 (driver).
 *   - RSSI: st67w611_get_rssi() = UNSUPPORTED, so rssi_dbm is 0 ("unknown").
 *   - Scan results: ssid, rssi, channel, bssid. No security mode, so auth_mode = 0.
 *     Only the 8 strongest networks are kept.
 *   - Static IP, SoftAP and STA+AP are NOT in the facade: a CONNECT asking for them is
 *     refused (error 3) instead of silently falling back to DHCP / station.
 *   - st67w611_get_state() takes the facade's operation lock (it fails while a connect
 *     runs), so the engine-side status() never calls the facade: it reads a cache that
 *     the events and the ST67 task keep up to date.
 *
 * Persistence: none here. The configuration is the Wi-Fi section of the library's Config record
 * (plc_config_flash), written only when the App Deploys and restored at boot BEFORE this glue is
 * registered; plc_wifi then connects through op_connect when Enable and Auto-reconnect are set.
 *
 * Compiles to nothing when SPLC_WIFI_ENABLE = 0.
 */
#ifndef SPLC_WIFI_PORT_H
#define SPLC_WIFI_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include "splc_opt.h"
#include "st67w611.h"

/* How long after a connect the ST67 task keeps asking the module for the IP (DHCP). */
#ifndef SPLC_HOST_WIFI_IP_WAIT_MS
#define SPLC_HOST_WIFI_IP_WAIT_MS     15000U
#endif
/* A scan whose results never arrive is declared FAILED after this time. */
#ifndef SPLC_HOST_WIFI_SCAN_TIMEOUT_MS
#define SPLC_HOST_WIFI_SCAN_TIMEOUT_MS 15000U
#endif

#if SPLC_WIFI_ENABLE

#include "plc_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register the host functions with the library. Engine task, once, after plc_engine_init().
 * Logs and returns when registration fails. */
void splc_wifi_port_init(void);

/* ST67 task: tell the glue whether the module finished st67w611_init() + start(). Until it
 * is true, connect/scan answer error 4 (hardware not ready) and the library retries. */
void splc_wifi_port_set_ready(bool ready);

/* ST67 task: call in a loop. Blocks up to wait_ms for work, then runs it (connect,
 * disconnect, scan, IP polling). Never returns an error; failures end up in status(). */
void splc_wifi_port_service(uint32_t wait_ms);

/* Any task: true while the link has an IP address (conn_status GOT_IP). Reads the cache the
 * events and the ST67 task keep, never calls the facade. */
bool splc_wifi_port_has_ip(void);

/* Any task, non-blocking (reads the same cache as has_ip). Link state for the connection
 * indicator, as an SPLC_LINK_STATE value (plc_indicator_err_define.h):
 *   2 CONNECTED   IP address obtained
 *   1 CONNECTING  module starting, joining, associated without IP, or no error and not yet joined
 *   3 FAILED      a driver / join error is latched, or a connect / disconnect request was made
 *                 (the App's, or the boot auto-connect) and the link is down with no connect
 *                 running (link lost, or Wi-Fi switched off by the App: the two cannot be told
 *                 apart here). A boot whose Config has Enable = 0, or no Auto-reconnect, makes
 *                 no request: it reports 1 until the App sends CONNECT.
 *   0 DISABLED    only without SPLC_WIFI_ENABLE */
int splc_wifi_port_link_state(void);

/* ST67 task liveness for the indicator. The LEDs are drawn from caches and flags that the ST67
 * task (and the vendor callbacks) keep; if that task hangs they keep saying "connected". The ST67
 * task calls splc_wifi_port_loop_tick() once per loop pass; splc_wifi_port_loop_age_ms() is the time
 * since the last tick (0 until the first one). Any task. */
void     splc_wifi_port_loop_tick(void);
uint32_t splc_wifi_port_loop_age_ms(void);

/* ST67 task (called by the MQTT supervisor, sx_mqtt.c). Asks the worker to drop the Wi-Fi link and join
 * the configured network again. Never blocks: it only queues the request. Returns false when there is
 * nothing to rejoin (the App does not want the link, module not ready) or a connect is already
 * running; the caller may ask again later. */
bool splc_wifi_port_relink(const char *why);

/* Any task. true while the Wi-Fi worker knows the ST67 does not answer: the last AT probe made while
 * the link was down got no answer, or the last soft reset failed. Cleared by an answered probe or a
 * successful reset. Lets the MQTT supervisor see a hung module when there is no IP to ask through. */
bool splc_wifi_port_module_unresponsive(void);

/* ST67 task only (it runs the reset itself, blocking). Resets the ST67 unless one was tried less than
 * SPLC_HOST_WIFI_MODULE_RESET_MIN_MS ago. true = the reset finished OK. */
bool splc_wifi_port_reset_module(const char *why);

/* Facade event hook (st67w611_config_t.event_cb). Vendor callback context: it only copies
 * a few values and wakes the ST67 task. Safe to call before splc_wifi_port_init(). */
void splc_wifi_port_on_event(st67w611_event_t event, void *event_data);

#ifdef __cplusplus
}
#endif

#else  /* SPLC_WIFI_ENABLE == 0 */

static inline void splc_wifi_port_init(void) {}
static inline void splc_wifi_port_set_ready(bool ready) { (void)ready; }
static inline void splc_wifi_port_service(uint32_t wait_ms) { (void)wait_ms; }
static inline bool splc_wifi_port_has_ip(void) { return false; }
static inline int  splc_wifi_port_link_state(void) { return 0; }
static inline void     splc_wifi_port_loop_tick(void) {}
static inline uint32_t splc_wifi_port_loop_age_ms(void) { return 0U; }
static inline bool splc_wifi_port_relink(const char *why) { (void)why; return false; }
static inline bool splc_wifi_port_module_unresponsive(void) { return false; }
static inline bool splc_wifi_port_reset_module(const char *why) { (void)why; return false; }
static inline void splc_wifi_port_on_event(st67w611_event_t event, void *event_data)
{ (void)event; (void)event_data; }

#endif /* SPLC_WIFI_ENABLE */

#endif /* SPLC_WIFI_PORT_H */