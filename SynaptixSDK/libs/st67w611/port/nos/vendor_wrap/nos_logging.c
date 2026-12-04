/*
 * nos_logging.c - non-OS wrapper around the UNMODIFIED vendor Utils/Logging/logging.c.
 * Built instead of the vendor file when ST67W611_NON_OS=ON (see nos_vendor.h).
 */
#include "stm32h5xx.h"           /* CMSIS (__get_IPSR, ...): the vendor file got it through the real FreeRTOS.h */
#include "logging.c"              /* the vendor source, found through the vendor include directories */

#include "nos_rtos.h"
#include "nos_vendor.h"

/* One pass of OutputTask(): drains the log queue (at most a few messages, so a burst of logs cannot hold the
 * loop) instead of blocking on it. The vendor task reads message_id AFTER freeing the structure; the step
 * reads the fields first. */
static void nos_log_output_step(void *arg)
{
  LogMessage_t *receivedLog = NULL;
  uint32_t budget = 4U;

  (void)arg;
  if (LoggingQueue == NULL)
  {
    return;
  }
  while ((budget-- > 0U) && (xQueueReceive(LoggingQueue, &receivedLog, 0U) == pdPASS))
  {
    if ((receivedLog != NULL) && (receivedLog->message != NULL))
    {
      const uint32_t message_id  = receivedLog->message_id;
      const uint32_t message_len = receivedLog->message_len;

      if (LoggingConfig.log_output != NULL)
      {
        LoggingConfig.log_output(receivedLog->message);
        (void)fflush(stdout);
      }
      LOG_FREE(receivedLog->message);
      LOG_FREE(receivedLog);

      if ((message_id == LOG_MESSAGE_ID) && (LoggingConfig.allocated_log_mem >= message_len))
      {
        LoggingConfig.allocated_log_mem -= message_len;
      }
    }
  }
}

static void nos_adapt_logging(void)
{
  (void)nos_task_adapter(OutputTask, nos_log_output_step);
}

__attribute__((constructor)) static void nos_adapt_logging_ctor(void)
{
  nos_adapt_logging();
}

void nos_adapt_logging_public(void)
{
  nos_adapt_logging();
}