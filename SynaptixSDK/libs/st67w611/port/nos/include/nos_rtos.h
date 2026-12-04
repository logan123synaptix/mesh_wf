#ifndef NOS_RTOS_H
#define NOS_RTOS_H

/*
 * nos_rtos.h - the "pump" of the non-OS port (st67w611/port/nos).
 *
 * Model: one stack, no scheduler. What used to be an RTOS task is a STEP: a function that does one bounded
 * piece of work and returns, and that must not block waiting for something only another step can produce
 * (check "is there work" first). Steps are registered once and called by nos_pump().
 *
 * Every blocking primitive of the shim (xSemaphoreTake, xEventGroupWaitBits, xQueueReceive/Send, vTaskDelay)
 * waits like this:  check the condition; if not met and not timed out, nos_pump(); repeat.
 * So while a vendor call waits (for example W6X_WiFi_Connect for 20 s), every registered step still runs:
 * the SPI engine, the AT receive parser, the watchdog hook and the PLC engine.
 *
 * Re-entrancy: a step that is already running (it is the one blocked, further down this stack) is skipped by
 * the pump. A step must not start an ST67 command from inside the pump while an ST67 command is waiting
 * further down the stack (the command lock is held by that outer frame): the host facade returns BUSY.
 *
 * Call nos_pump() once per pass of app_run() as well, so the steps run when nothing is blocked.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*nos_step_fn)(void *arg);

/* Registers a step (up to NOS_MAX_STEPS). Order of registration = order of execution in a pump pass.
 * Registering the same fn again returns true without a second entry. */
bool nos_register_step(nos_step_fn fn, void *arg, const char *name);

/* Removes a step (the vendor "vTaskDelete" of its task). Safe to call from the step itself. */
void nos_unregister_step(nos_step_fn fn);

/* Tells xTaskCreate() what to run instead of `task_fn`: the step `step`, called with the task's argument.
 * Must be called before the vendor's xTaskCreate(task_fn, ...) (the wrappers do it from constructors).
 * Up to NOS_MAX_TASK_ADAPTERS. Registering the same task_fn again replaces its step. Returns false when
 * the table is full. */
bool nos_task_adapter(void (*task_fn)(void *arg), nos_step_fn step);

/* Runs every registered step that is not already running. Does nothing in an interrupt. */
void nos_pump(void);

/* Counters, for the diagnostics log. A wait with portMAX_DELAY is capped at NOS_MAX_WAIT_MS (default 60000)
 * so a lost event can never hang the loop forever; each cap is counted here. */
extern volatile uint32_t nos_capped_waits;

#ifndef NOS_MAX_WAIT_MS
#define NOS_MAX_WAIT_MS 60000U
#endif
#ifndef NOS_MAX_STEPS
#define NOS_MAX_STEPS   8U
#endif
#ifndef NOS_MAX_TASK_ADAPTERS
#define NOS_MAX_TASK_ADAPTERS 4U
#endif

#ifdef __cplusplus
}
#endif

#endif /* NOS_RTOS_H */