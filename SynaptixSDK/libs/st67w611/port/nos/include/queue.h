#ifndef NOS_QUEUE_H
#define NOS_QUEUE_H

#include "FreeRTOS.h"
#include "task.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed-size ring buffer. Items are copied in and out (same as FreeRTOS). A blocking send/receive waits
 * while running the pump, so the step that fills or drains the queue still gets to run. */
typedef struct nos_queue *QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size);
void          vQueueDelete(QueueHandle_t q);
BaseType_t    xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks);
BaseType_t    xQueueSendToBack(QueueHandle_t q, const void *item, TickType_t ticks);
BaseType_t    xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks);
UBaseType_t   uxQueueMessagesWaiting(QueueHandle_t q);

#ifdef __cplusplus
}
#endif

#endif /* NOS_QUEUE_H */
