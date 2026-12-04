#ifndef NOS_VENDOR_H
#define NOS_VENDOR_H

/*
 * nos_vendor.h - what the non-OS wrappers (the files of port/nos/vendor_wrap) add around the UNMODIFIED vendor sources.
 *
 * The vendor driver (x-cube-st67w61) is never edited. Three of its files own an RTOS task whose body is a
 * blocking loop. For those, the non-OS build compiles a wrapper instead of the vendor file: the wrapper
 * #includes the vendor .c (so it sees the file's static data) and appends a non-blocking STEP for the task.
 * Each wrapper registers its step with nos_task_adapter() from a constructor (it runs before main()), so the
 * vendor's own xTaskCreate() call finds it. See task.h / nos_rtos.h.
 *
 *   nos_spi_iface.c         vendor Driver/W61_bus/spi_iface.c      task "spi_xfer_engine"
 *   nos_w61_at_common.c     vendor Driver/W61_at/w61_at_common.c   task "Modem_Process"
 *   nos_logging.c           vendor Utils/Logging/logging.c         task "OutputTask"
 *
 * With ST67W611_NON_OS=OFF none of this is compiled and the vendor files build as they are.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Defined in nos_spi_iface.c (it needs the vendor's static xfer_engine): number of received buffers queued
 * for a traffic type, without blocking. 0 when the type is not bound. */
uint32_t nos_spi_rx_pending(uint8_t traffic_type);

/* Registers the three adapters. The wrappers already do it from constructors; calling this again is harmless
 * (the adapter table is idempotent). Use it if the startup code does not run the C constructors. */
void nos_vendor_adapt_all(void);

#ifdef __cplusplus
}
#endif

#endif /* NOS_VENDOR_H */