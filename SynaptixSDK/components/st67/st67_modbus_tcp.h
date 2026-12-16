/**
 * @file st67_modbus_tcp.h
 * @brief Modbus TCP slave transport for SimplePLC over the ST67W611 vendor sockets (T01, AT).
 *
 * Plugs into plc_modbus_cfg_add_transport() (needs SPLC_MODBUS_MAX_TRANSPORTS >= 2). It does
 * not modify simple_plc or the vendor code.
 *
 * Why two tasks: the vendor socket calls block. W6X_Net_Accept() never returns while nobody
 * connects, and W6X_Net_Recv() waits up to 100 ms when there is no data, so none of them may
 * run in the SPLC engine task that calls read()/write() of the transport.
 *
 *   MBTCP_ACC : creates the listener, blocks in W6X_Net_Accept(), hands new sockets to MBTCP_IO.
 *   MBTCP_IO  : polls every client socket, assembles complete MBAP frames, gives ONE frame at
 *               a time to the engine, waits for the answer and sends it to the SAME client.
 *   engine    : read()/write() only copy bytes to/from a RAM buffer and never block.
 *
 * Several clients may be connected; their requests are served one after the other (the
 * library serves one request per scan and shares all state, so this is the same as the USB
 * App link: one App configures the device at a time).
 *
 * NON-OS build (ST67_NON_OS=1): st67_modbus_tcp_nos.c replaces the two tasks by one state machine,
 * st67_modbus_tcp_service(), called from the host's service loop (see below). One client.
 *
 * Modbus TCP has no authentication: anyone on the LAN can write rules or reset the device.
 */
#ifndef ST67_MODBUS_TCP_H
#define ST67_MODBUS_TCP_H

#include <stdbool.h>
#include <stdint.h>

#include "modbus_transport.h"

#ifndef ST67_MBTCP_PORT
#define ST67_MBTCP_PORT              5020U
#endif
/* Simultaneous clients, 1..4. The vendor has 5 module connections and 6 socket slots; the
 * listener and the pending accept use two slots. An idle client costs up to 100 ms of extra
 * latency for the clients polled after it (W6X_Net_Recv waits 100 ms without data). */
#ifndef ST67_MBTCP_MAX_CLIENTS
#define ST67_MBTCP_MAX_CLIENTS       2U
#endif
/* A client that sends nothing for this long is closed (0 = never). */
#ifndef ST67_MBTCP_IDLE_MS
#define ST67_MBTCP_IDLE_MS           120000U
#endif
/* A frame that stays incomplete for this long closes the client. */
#ifndef ST67_MBTCP_PARTIAL_MS
#define ST67_MBTCP_PARTIAL_MS        2000U
#endif
/* How long the I/O task waits for the engine's answer to one request. */
#ifndef ST67_MBTCP_RESP_MS
#define ST67_MBTCP_RESP_MS           500U
#endif
/* Below the engine task (SPLC) and the ST67 task, above nothing the engine depends on. */
#ifndef ST67_MBTCP_IO_PRIO
#define ST67_MBTCP_IO_PRIO           4U
#endif
#ifndef ST67_MBTCP_ACC_PRIO
#define ST67_MBTCP_ACC_PRIO          3U
#endif
#ifndef ST67_MBTCP_IO_STACK_WORDS
#define ST67_MBTCP_IO_STACK_WORDS    1024U
#endif
#ifndef ST67_MBTCP_ACC_STACK_WORDS
#define ST67_MBTCP_ACC_STACK_WORDS   768U
#endif

/* NON-OS only. A client that sends nothing for this long is closed (0 = never). Shorter than the RTOS
 * value because the module does not tell the host that a client went away: a client that vanished
 * blocks the next one until this timeout (or a Recv/Send error) frees the only connection. */
#ifndef ST67_MBTCP_NOS_IDLE_MS
#define ST67_MBTCP_NOS_IDLE_MS       60000U
#endif
/* NON-OS only. Every this many ms ask the module whether the client's link still exists (one AT
 * command; its cost is not measured yet). 0 = no polling. */
/* NON-OS only. A vendor call that takes at least this long is logged (diagnostics). */
#ifndef ST67_MBTCP_NOS_SLOW_MS
#define ST67_MBTCP_NOS_SLOW_MS       50U
#endif
/* NON-OS only. Largest MBAP length field accepted (unit id + PDU). 254 = plain Modbus TCP, the default and the
 * same behaviour as before. For a TEST of longer frames (secure frames, ICD 15: up to 1059) build with
 * -DST67_MBTCP_NOS_MAX_LEN=1059U. Costs RAM: s_buf = 2 frames, s_req, s_rsp = 1 frame each, so
 * 4 * (6 + MAX_LEN) bytes (1040 B at 254, 4260 B at 1059). */
#ifndef ST67_MBTCP_NOS_MAX_LEN
#define ST67_MBTCP_NOS_MAX_LEN       254U
#endif
#ifndef ST67_MBTCP_NOS_POLL_MS
#define ST67_MBTCP_NOS_POLL_MS       250U
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Engine task, once, after plc_engine_init() and after the ST67 task exists.
 * Creates the two tasks (they wait until link_up() is true) and fills *out, which the caller
 * passes to plc_modbus_cfg_add_transport(). link_up: true while Wi-Fi has an IP address
 * (splc_wifi_port_has_ip). Returns false (and logs) when a task or queue cannot be created. */
bool st67_modbus_tcp_create(modbus_transport_t *out, bool (*link_up)(void));

/* NON-OS only. Called (from st67_modbus_tcp_service) when the old listener could not be released for about
 * 15 s (3 tries): the hook resets the ST67 and returns true when it did. false = not reset, asked again
 * after 3 more tries. Without a hook only the warning is logged. */
void st67_modbus_tcp_set_reset_fn(bool (*reset_module)(const char *why));

#if ST67_NON_OS
/* NON-OS: one step of the Modbus TCP state machine. Call it from the host's service loop (not from a
 * pump step: it calls the vendor ST67 driver, which a step must not do) every pass, only while the ST67
 * is up. now_ms: a free-running millisecond tick. It never blocks for long: every vendor call it makes
 * is guarded so that it returns at once (see st67_modbus_tcp_nos.c). */
void st67_modbus_tcp_service(uint32_t now_ms);
#endif

#ifdef __cplusplus
}
#endif

#endif /* ST67_MODBUS_TCP_H */