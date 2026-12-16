#ifndef SX_TCP_H
#define SX_TCP_H

/* TCP client of SimplePLC (2 slots) over the ST67 vendor sockets, non-OS build.
 * Design: libs/simple_plc/docs/firmware/SPLC_LAYOUT_TCP_CLIENT.md section 5b. */

#include <stdbool.h>
#include <stdint.h>

/* Registers the send function with splc (capability bit 17). Call before plc_engine_init(). */
void sx_tcp_init(void);

/* One step, from host_service(): at most ONE blocking vendor command per call.
 * link_up = the station has an IP address. */
void sx_tcp_service(uint32_t now_ms, bool link_up);

#endif /* SX_TCP_H */