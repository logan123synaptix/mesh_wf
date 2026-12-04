#ifndef NOS_TIMERS_H
#define NOS_TIMERS_H

#include "FreeRTOS.h"
#include "task.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Software timers. There is no timer task: the pump checks the timers on every pass (nos_pump()), so a
 * callback runs in the main context, at most one pump pass late, and never in an interrupt. */
typedef struct nos_timer *TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t timer);

TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t auto_reload,
                           void *timer_id, TimerCallbackFunction_t callback);
BaseType_t    xTimerStart(TimerHandle_t t, TickType_t block_ticks);   /* (re)starts: expires `period` from now */
BaseType_t    xTimerStop(TimerHandle_t t, TickType_t block_ticks);
BaseType_t    xTimerDelete(TimerHandle_t t, TickType_t block_ticks);
void         *pvTimerGetTimerID(TimerHandle_t t);

#ifdef __cplusplus
}
#endif

#endif /* NOS_TIMERS_H */
