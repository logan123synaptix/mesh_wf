#ifndef SX_HTTP_H
#define SX_HTTP_H

/* HTTP client of SimplePLC (Outbound slots, BlockKind = 1) over the ST67 vendor sockets, non-OS build.
 * Plain http:// only. One request at a time; only the status code of the answer is read.
 * Design: libs/simple_plc/docs/firmware/SPLC_LAYOUT_HTTP.md section 7. */

#include <stdbool.h>
#include <stdint.h>

/* Registers the request function with splc. Call before plc_engine_init(). */
void sx_http_init(void);

/* One step of the state machine, from host_service() (not a pump step: vendor calls are made here).
 * link_up = the station has an IP address. Every accepted request ends in splc_http_complete(). */
void sx_http_service(uint32_t now_ms, bool link_up);

#endif /* SX_HTTP_H */