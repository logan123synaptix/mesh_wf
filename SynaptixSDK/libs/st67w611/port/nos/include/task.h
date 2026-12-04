#ifndef NOS_TASK_H
#define NOS_TASK_H

#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/* There are no tasks: a vendor task body is a `while (1)` loop that blocks, which cannot run without its own
 * stack. xTaskCreate() therefore does NOT start the given function. It looks the function up in the adapter
 * table (nos_task_adapter(), nos_rtos.h) and registers the matching STEP instead; a task function with no
 * adapter makes xTaskCreate() return pdFAIL. The vendor sources are NOT modified: the steps live in the
 * wrappers of port/nos/vendor_wrap (nos_vendor.h), and the vendor's own xTaskCreate()/vTaskDelete() calls
 * stay exactly as the vendor wrote them. */
typedef void (*TaskFunction_t)(void *arg);

BaseType_t  xTaskCreate(TaskFunction_t task_fn, const char *name, uint32_t stack_words, void *arg,
                        UBaseType_t priority, TaskHandle_t *handle);
void        vTaskDelete(TaskHandle_t task);   /* unregisters the step; NULL (= "myself") does nothing */
/* vTaskDelay(): waits `ticks` ms WHILE RUNNING THE PUMP (the registered steps), it never just spins. */
void        vTaskDelay(TickType_t ticks);
TickType_t  xTaskGetTickCount(void);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
const char *pcTaskGetName(TaskHandle_t task);
void        taskYIELD(void);                 /* one pump pass */
BaseType_t  xPortIsInsideInterrupt(void);    /* IPSR != 0 */

void nos_enter_critical(void);
void nos_exit_critical(void);
#define taskENTER_CRITICAL()    nos_enter_critical()
#define taskEXIT_CRITICAL()     nos_exit_critical()

#ifdef __cplusplus
}
#endif

#endif /* NOS_TASK_H */