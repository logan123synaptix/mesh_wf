#ifndef NOS_FREERTOS_H
#define NOS_FREERTOS_H

/*
 * FreeRTOS.h - NON-OS shim (st67w611/port/nos).
 *
 * The ST67W6X vendor driver is written against the FreeRTOS API (tasks, queues, semaphores, event groups).
 * This project runs WITHOUT an operating system, so this directory provides headers with the same names
 * and signatures, implemented on a cooperative "pump" (see nos_rtos.h). The vendor sources stay unchanged
 * except where a vendor TASK has to become a step function (see nos_rtos.h, vendor patch).
 *
 * Tick = 1 ms = HAL_GetTick().
 */

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t  BaseType_t;
typedef uint32_t UBaseType_t;
typedef uint32_t TickType_t;
typedef uint32_t EventBits_t;
typedef void    *TaskHandle_t;     /* an opaque token: there are no tasks (see task.h) */

#define pdFALSE                 ((BaseType_t)0)
#define pdTRUE                  ((BaseType_t)1)
#define pdPASS                  (pdTRUE)
#define pdFAIL                  (pdFALSE)
#define portMAX_DELAY           ((TickType_t)0xFFFFFFFFUL)
#define configTICK_RATE_HZ      1000U
#define portTICK_PERIOD_MS      1U
#define pdMS_TO_TICKS(ms)       ((TickType_t)(ms))
#define pdTICKS_TO_MS(t)        ((uint32_t)(t))
#define tskIDLE_PRIORITY        0U

/* Heap: newlib malloc/free (the linker's heap size must cover what the driver allocates). Main context only,
 * never from an interrupt. */
void *pvPortMalloc(size_t size);
void  vPortFree(void *ptr);

/* There is no scheduler: nothing to yield to when an ISR sets an event. */
#define portYIELD_FROM_ISR(x)   do { (void)(x); } while (0)

/* A failed assertion calls this (weak default in nos_rtos.c: log nothing, spin until the watchdog resets). */
void nos_assert_failed(const char *file, int line);
#define configASSERT(x)         do { if (!(x)) { nos_assert_failed(__FILE__, __LINE__); } } while (0)

#ifdef __cplusplus
}
#endif

#endif /* NOS_FREERTOS_H */
