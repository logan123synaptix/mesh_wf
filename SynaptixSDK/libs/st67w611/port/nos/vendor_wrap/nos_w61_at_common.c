/*
 * nos_w61_at_common.c - non-OS wrapper around the UNMODIFIED vendor Driver/W61_at/w61_at_common.c.
 * Built instead of the vendor file when ST67W611_NON_OS=ON (see nos_vendor.h).
 */
#include "stm32h5xx.h"           /* CMSIS (__get_IPSR, ...): the vendor file got it through the real FreeRTOS.h */
#include "w61_at_common.c"        /* the vendor source, found through the vendor include directories */

#include "nos_rtos.h"
#include "nos_vendor.h"

/* One pass of W61_Modem_Process_task(): the task blocks in modem_iface_spi_read() until a buffer arrives
 * (it waits forever for the AT traffic queue). Here the pass runs only when a buffer is already queued, so it
 * never blocks. Leftover bytes in the handler's linear buffer are handled by the same call, exactly as in the
 * task loop. */
static void nos_modem_process_step(void *arg)
{
  struct modem *mdm = (struct modem *) arg;

  if (nos_spi_rx_pending(SPI_MSG_CTRL_TRAFFIC_AT_CMD) > 0U)
  {
    modem_cmd_handler_process(&mdm->handler, &mdm->iface);
  }
}

static void nos_adapt_modem(void)
{
  (void)nos_task_adapter(W61_Modem_Process_task, nos_modem_process_step);
}

__attribute__((constructor)) static void nos_adapt_modem_ctor(void)
{
  nos_adapt_modem();
}

void nos_adapt_modem_public(void)
{
  nos_adapt_modem();
}