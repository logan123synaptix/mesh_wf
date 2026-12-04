/*
 * nos_spi_iface.c - non-OS wrapper around the UNMODIFIED vendor Driver/W61_bus/spi_iface.c.
 * Built instead of the vendor file when ST67W611_NON_OS=ON (see nos_vendor.h).
 */
#include "stm32h5xx.h"           /* CMSIS (__get_IPSR, ...): the vendor file got it through the real FreeRTOS.h */
#include "spi_iface.c"            /* the vendor source, found through the vendor include directories */

#include "nos_rtos.h"
#include "nos_vendor.h"

/* One pass of spi_xfer_engine_task(): the loop body, without waiting. A transfer runs only when the
 * "pending" or "ready" event is already set; while it runs it waits for its own interrupt events inside
 * spi_do_xfer(), and that wait pumps the other steps. */
static void nos_spi_xfer_engine_step(void *arg)
{
  EventBits_t bits;
  struct spi_xfer_engine *engine = arg;

  if (engine->stop != 0)
  {
    return;
  }
  bits = xEventGroupWaitBits(engine->event, SPI_EVT_TXN_PENDING | SPI_EVT_TXN_RDY, pdTRUE, pdFALSE, 0U);
  if ((bits & SPI_EVT_TXN_RDY) != 0U)
  {
    (void)spi_do_xfer(engine, SPI_XFER_F_SKIP_FIRST_TXN_WAIT);
  }
  else if ((bits & SPI_EVT_TXN_PENDING) != 0U)
  {
    (void)spi_do_xfer(engine, 0U);
  }
  else
  {
    /* nothing to do */
  }
  engine->state = SPI_XFER_STATE_IDLE;
}

uint32_t nos_spi_rx_pending(uint8_t traffic_type)
{
  if ((traffic_type >= (uint8_t)SPI_MSG_CTRL_TRAFFIC_TYPE_MAX) || (xfer_engine.rxq[traffic_type] == NULL))
  {
    return 0U;
  }
  return (uint32_t)uxQueueMessagesWaiting(xfer_engine.rxq[traffic_type]);
}

static void nos_adapt_spi_iface(void)
{
  (void)nos_task_adapter(spi_xfer_engine_task, nos_spi_xfer_engine_step);
}

__attribute__((constructor)) static void nos_adapt_spi_iface_ctor(void)
{
  nos_adapt_spi_iface();
}

void nos_adapt_spi_iface_public(void)   /* used by nos_vendor_adapt_all() */
{
  nos_adapt_spi_iface();
}