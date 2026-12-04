/*
 * nos_w61_at_common.c - non-OS wrapper around the UNMODIFIED vendor Driver/W61_at/w61_at_common.c.
 * Built instead of the vendor file when ST67W611_NON_OS=ON (see nos_vendor.h).
 */
#include "stm32h5xx.h"           /* CMSIS (__get_IPSR, ...): the vendor file got it through the real FreeRTOS.h */
#include "w61_at_common.c"        /* the vendor source, found through the vendor include directories */

#include <setjmp.h>
#include "nos_rtos.h"
#include "nos_vendor.h"

/* W61_Modem_Process_task() is `while (true) modem_cmd_handler_process()`, and that function itself loops
 * `do { read buffer; parse } while (err == 0)`: the read returns err 0 even when nothing arrived, so the loop only
 * ever waits INSIDE the read (xQueueReceive, portMAX_DELAY). A step cannot do that: it would block the pump while
 * the caller's own wait (for example the 4 s wait for "ready") needs the pump to run. So the step swaps the
 * interface read for one that never blocks: it hands over the buffers that are already queued, and when the
 * queue is empty it leaves the handler loop with longjmp (the loop is at its top then: the previous buffer is
 * fully parsed, no state is half written). The pump's busy flag keeps the step from re-entering itself. */
static jmp_buf        s_nos_modem_jb;
static volatile uint8_t s_nos_modem_in_step;

static int32_t nos_modem_iface_read(struct modem_iface *iface, uint8_t *buf, size_t size, size_t *bytes_read)
{
  if (nos_spi_rx_pending(SPI_MSG_CTRL_TRAFFIC_AT_CMD) == 0U)
  {
    if (s_nos_modem_in_step != 0U)
    {
      longjmp(s_nos_modem_jb, 1);
    }
    *bytes_read = 0;
    return -1;
  }
  return modem_iface_spi_read(iface, buf, size, bytes_read);   /* data is queued: returns at once */
}

static void nos_modem_process_step(void *arg)
{
  struct modem *mdm = (struct modem *) arg;

  if ((mdm->iface.mdm_read == NULL) || (nos_spi_rx_pending(SPI_MSG_CTRL_TRAFFIC_AT_CMD) == 0U))
  {
    return;
  }
  mdm->iface.mdm_read = nos_modem_iface_read;
  if (setjmp(s_nos_modem_jb) == 0)
  {
    s_nos_modem_in_step = 1U;
    modem_cmd_handler_process(&mdm->handler, &mdm->iface);   /* leaves only through the longjmp above */
  }
  s_nos_modem_in_step = 0U;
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