/* nos_vendor_adapt.c - explicit registration of the three non-OS adapters (see nos_vendor.h). */
#include "nos_vendor.h"

void nos_adapt_spi_iface_public(void);
void nos_adapt_modem_public(void);
void nos_adapt_logging_public(void);

void nos_vendor_adapt_all(void)
{
  nos_adapt_spi_iface_public();
  nos_adapt_modem_public();
  nos_adapt_logging_public();
}
