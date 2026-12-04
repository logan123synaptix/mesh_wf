#ifndef NOS_SEMPHR_H
#define NOS_SEMPHR_H

#include "FreeRTOS.h"
#include "queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Binary semaphore = a flag. Mutex = a flag that starts "free". There is no owner and no priority
 * inheritance: with one stack, the only way a Take can wait for a lock is that an OUTER frame of the same
 * call chain holds it (the pump ran a step inside a blocked call). That wait can only end by timeout, so
 * the caller must not re-enter the ST67 API from a pump step while a call is in progress (st67_busy()). */
typedef struct nos_sem *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateBinary(void);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
void              vSemaphoreDelete(SemaphoreHandle_t s);
BaseType_t        xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks);
BaseType_t        xSemaphoreGive(SemaphoreHandle_t s);
BaseType_t        xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t *higher_priority_task_woken);

#ifdef __cplusplus
}
#endif

#endif /* NOS_SEMPHR_H */
