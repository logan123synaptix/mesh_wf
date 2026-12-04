#ifndef NOS_EVENT_GROUPS_H
#define NOS_EVENT_GROUPS_H

#include "FreeRTOS.h"
#include "timers.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A volatile word of bits. Set from an ISR or the main context; waits run the pump. */
typedef struct nos_evg *EventGroupHandle_t;

EventGroupHandle_t xEventGroupCreate(void);
void               vEventGroupDelete(EventGroupHandle_t g);
EventBits_t        xEventGroupSetBits(EventGroupHandle_t g, EventBits_t bits);
BaseType_t         xEventGroupSetBitsFromISR(EventGroupHandle_t g, EventBits_t bits,
                                             BaseType_t *higher_priority_task_woken);
EventBits_t        xEventGroupClearBits(EventGroupHandle_t g, EventBits_t bits);   /* returns the bits BEFORE */
EventBits_t        xEventGroupGetBits(EventGroupHandle_t g);
EventBits_t        xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t mask, BaseType_t clear_on_exit,
                                       BaseType_t wait_for_all, TickType_t ticks);

#ifdef __cplusplus
}
#endif

#endif /* NOS_EVENT_GROUPS_H */
