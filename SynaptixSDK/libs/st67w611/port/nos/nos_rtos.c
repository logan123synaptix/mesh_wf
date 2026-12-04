/*
 * nos_rtos.c - FreeRTOS-API shim for a bare-metal super-loop (see nos_rtos.h for the model).
 * Main context only, except the *FromISR calls, xPortIsInsideInterrupt(), enter/exit_critical.
 */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "event_groups.h"
#include "timers.h"
#include "nos_rtos.h"

#include <stdlib.h>
#include <string.h>

#ifdef NOS_HOST_TEST
#include "nos_host_stubs.h"
#else
#include "stm32h5xx_hal.h"
#endif

volatile uint32_t nos_capped_waits = 0U;

/* ------------------------------------------------------------------ critical section (PRIMASK, nestable) */

static volatile uint32_t s_crit_nest   = 0U;
static volatile uint32_t s_crit_primask = 0U;

void nos_enter_critical(void)
{
    const uint32_t pm = __get_PRIMASK();
    __disable_irq();
    if (s_crit_nest == 0U) {
        s_crit_primask = pm;
    }
    s_crit_nest++;
}

void nos_exit_critical(void)
{
    if (s_crit_nest > 0U) {
        s_crit_nest--;
        if (s_crit_nest == 0U) {
            __set_PRIMASK(s_crit_primask);
        }
    }
}

BaseType_t xPortIsInsideInterrupt(void)
{
    return (__get_IPSR() != 0U) ? pdTRUE : pdFALSE;
}

/* ------------------------------------------------------------------ heap / assert */

void *pvPortMalloc(size_t size)
{
    return malloc(size);
}

void vPortFree(void *ptr)
{
    free(ptr);
}

__attribute__((weak)) void nos_assert_failed(const char *file, int line)
{
    (void)file;
    (void)line;
    __disable_irq();
    for (;;) {
        /* the independent watchdog resets the MCU */
    }
}

/* ------------------------------------------------------------------ steps and the pump */

typedef struct {
    nos_step_fn   fn;
    void         *arg;
    const char   *name;
    volatile uint8_t busy;
} nos_step_t;

static nos_step_t s_steps[NOS_MAX_STEPS];
static uint32_t   s_nsteps = 0U;

bool nos_register_step(nos_step_fn fn, void *arg, const char *name)
{
    if (fn == NULL) {
        return false;
    }
    int32_t free_slot = -1;
    for (uint32_t i = 0U; i < s_nsteps; i++) {
        if (s_steps[i].fn == fn) {
            return true;
        }
        if ((s_steps[i].fn == NULL) && (free_slot < 0)) {
            free_slot = (int32_t)i;
        }
    }
    if (free_slot < 0) {
        if (s_nsteps >= NOS_MAX_STEPS) {
            return false;
        }
        free_slot = (int32_t)s_nsteps++;
    }
    s_steps[free_slot].arg  = arg;
    s_steps[free_slot].name = name;
    s_steps[free_slot].busy = 0U;
    s_steps[free_slot].fn   = fn;
    return true;
}

void nos_unregister_step(nos_step_fn fn)
{
    for (uint32_t i = 0U; i < s_nsteps; i++) {
        if (s_steps[i].fn == fn) {
            s_steps[i].fn = NULL;     /* tombstone: a pump pass in progress keeps its indices */
        }
    }
}

static void timers_service(void);

/* ------------------------------------------------------------------ task adapters (xTaskCreate -> step) */

typedef struct {
    void (*task_fn)(void *arg);
    nos_step_fn step;
} nos_adapter_t;

static nos_adapter_t s_adapters[NOS_MAX_TASK_ADAPTERS];

bool nos_task_adapter(void (*task_fn)(void *arg), nos_step_fn step)
{
    if ((task_fn == NULL) || (step == NULL)) {
        return false;
    }
    nos_adapter_t *slot = NULL;
    for (uint32_t i = 0U; i < NOS_MAX_TASK_ADAPTERS; i++) {
        if (s_adapters[i].task_fn == task_fn) {
            slot = &s_adapters[i];
            break;
        }
        if ((s_adapters[i].task_fn == NULL) && (slot == NULL)) {
            slot = &s_adapters[i];
        }
    }
    if (slot == NULL) {
        return false;
    }
    slot->task_fn = task_fn;
    slot->step    = step;
    return true;
}

BaseType_t xTaskCreate(TaskFunction_t task_fn, const char *name, uint32_t stack_words, void *arg,
                       UBaseType_t priority, TaskHandle_t *handle)
{
    (void)stack_words;
    (void)priority;
    for (uint32_t i = 0U; i < NOS_MAX_TASK_ADAPTERS; i++) {
        if ((s_adapters[i].task_fn == task_fn) && (task_fn != NULL)) {
            if (!nos_register_step(s_adapters[i].step, arg, name)) {
                return pdFAIL;
            }
            if (handle != NULL) {
                *handle = (TaskHandle_t)&s_adapters[i];
            }
            return pdPASS;
        }
    }
    return pdFAIL;              /* no adapter: this task cannot run without an OS */
}

void vTaskDelete(TaskHandle_t task)
{
    nos_adapter_t *a = (nos_adapter_t *)task;
    if ((a >= &s_adapters[0]) && (a < &s_adapters[NOS_MAX_TASK_ADAPTERS])) {
        nos_unregister_step(a->step);
    }
}

void nos_pump(void)
{
    if (xPortIsInsideInterrupt() != pdFALSE) {
        return;
    }
    timers_service();
    for (uint32_t i = 0U; i < s_nsteps; i++) {
        nos_step_t *e = &s_steps[i];
        if ((e->fn == NULL) || (e->busy != 0U)) {
            continue;
        }
        e->busy = 1U;
        e->fn(e->arg);
        e->busy = 0U;
    }
}

/* ------------------------------------------------------------------ waiting */

typedef struct {
    uint32_t t0;
    uint32_t limit_ms;
    bool     capped;
} nos_wait_t;

static nos_wait_t wait_begin(TickType_t ticks)
{
    nos_wait_t w;
    w.t0     = HAL_GetTick();
    w.capped = (ticks == portMAX_DELAY);
    w.limit_ms = w.capped ? (uint32_t)NOS_MAX_WAIT_MS : (uint32_t)ticks;
    return w;
}

/* True once the limit has passed (unsigned subtraction: safe across the 32-bit tick wrap). */
static bool wait_over(const nos_wait_t *w)
{
    if ((HAL_GetTick() - w->t0) >= w->limit_ms) {
        if (w->capped) {
            nos_capped_waits++;
        }
        return true;
    }
    return false;
}

void vTaskDelay(TickType_t ticks)
{
    if (ticks == 0U) {
        nos_pump();
        return;
    }
    const nos_wait_t w = wait_begin(ticks);
    do {
        nos_pump();
    } while (!wait_over(&w));
}

TickType_t xTaskGetTickCount(void)
{
    return (TickType_t)HAL_GetTick();
}

static const char s_main_name[] = "main";

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    return (TaskHandle_t)s_main_name;
}

const char *pcTaskGetName(TaskHandle_t task)
{
    (void)task;
    return s_main_name;
}

void taskYIELD(void)
{
    nos_pump();
}

/* ------------------------------------------------------------------ event groups */

struct nos_evg {
    volatile EventBits_t bits;
};

EventGroupHandle_t xEventGroupCreate(void)
{
    struct nos_evg *g = (struct nos_evg *)malloc(sizeof(*g));
    if (g != NULL) {
        g->bits = 0U;
    }
    return g;
}

void vEventGroupDelete(EventGroupHandle_t g)
{
    free(g);
}

EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t bits)
{
    nos_enter_critical();
    g->bits |= bits;
    const EventBits_t now = g->bits;
    nos_exit_critical();
    return now;
}

BaseType_t xEventGroupSetBitsFromISR(EventGroupHandle_t g, EventBits_t bits, BaseType_t *woken)
{
    (void)xEventGroupSetBits(g, bits);
    if (woken != NULL) {
        *woken = pdFALSE;
    }
    return pdPASS;
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t bits)
{
    nos_enter_critical();
    const EventBits_t before = g->bits;
    g->bits &= ~bits;
    nos_exit_critical();
    return before;
}

EventBits_t xEventGroupGetBits(EventGroupHandle_t g)
{
    return g->bits;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t mask, BaseType_t clear_on_exit,
                                BaseType_t wait_for_all, TickType_t ticks)
{
    const nos_wait_t w = wait_begin(ticks);
    for (;;) {
        nos_enter_critical();
        const EventBits_t b = g->bits;
        const bool ok = (wait_for_all != pdFALSE) ? ((b & mask) == mask) : ((b & mask) != 0U);
        if (ok && (clear_on_exit != pdFALSE)) {
            g->bits &= ~mask;
        }
        nos_exit_critical();
        if (ok) {
            return b;                 /* the bits at the moment the condition was met, before the clear */
        }
        if (wait_over(&w)) {
            return b;                 /* timed out: the current bits, the caller tests them */
        }
        nos_pump();
    }
}

/* ------------------------------------------------------------------ semaphores / mutex */

struct nos_sem {
    volatile uint8_t count;           /* 0 or 1 */
};

static struct nos_sem *sem_create(uint8_t initial)
{
    struct nos_sem *s = (struct nos_sem *)malloc(sizeof(*s));
    if (s != NULL) {
        s->count = initial;
    }
    return s;
}

SemaphoreHandle_t xSemaphoreCreateBinary(void) { return sem_create(0U); }
SemaphoreHandle_t xSemaphoreCreateMutex(void)  { return sem_create(1U); }

void vSemaphoreDelete(SemaphoreHandle_t s)
{
    free(s);
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks)
{
    const nos_wait_t w = wait_begin(ticks);
    for (;;) {
        bool got = false;
        nos_enter_critical();
        if (s->count != 0U) {
            s->count = 0U;
            got = true;
        }
        nos_exit_critical();
        if (got) {
            return pdTRUE;
        }
        if (wait_over(&w)) {
            return pdFALSE;
        }
        nos_pump();
    }
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    BaseType_t ok = pdFALSE;
    nos_enter_critical();
    if (s->count == 0U) {
        s->count = 1U;
        ok = pdTRUE;
    }
    nos_exit_critical();
    return ok;
}

BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t *woken)
{
    if (woken != NULL) {
        *woken = pdFALSE;
    }
    return xSemaphoreGive(s);
}

/* ------------------------------------------------------------------ queues */

struct nos_queue {
    uint32_t length;
    uint32_t item_size;
    volatile uint32_t head;           /* index of the oldest item */
    volatile uint32_t count;
    uint8_t  buf[];
};

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    if ((length == 0U) || (item_size == 0U)) {
        return NULL;
    }
    struct nos_queue *q = (struct nos_queue *)malloc(sizeof(*q) + (size_t)length * item_size);
    if (q != NULL) {
        q->length    = length;
        q->item_size = item_size;
        q->head      = 0U;
        q->count     = 0U;
    }
    return q;
}

void vQueueDelete(QueueHandle_t q)
{
    free(q);
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q)
{
    return q->count;
}

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks)
{
    const nos_wait_t w = wait_begin(ticks);
    for (;;) {
        bool done = false;
        nos_enter_critical();
        if (q->count < q->length) {
            const uint32_t tail = (q->head + q->count) % q->length;
            (void)memcpy(&q->buf[(size_t)tail * q->item_size], item, q->item_size);
            q->count++;
            done = true;
        }
        nos_exit_critical();
        if (done) {
            return pdPASS;
        }
        if (wait_over(&w)) {
            return pdFAIL;
        }
        nos_pump();
    }
}

BaseType_t xQueueSendToBack(QueueHandle_t q, const void *item, TickType_t ticks)
{
    return xQueueSend(q, item, ticks);
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks)
{
    const nos_wait_t w = wait_begin(ticks);
    for (;;) {
        bool done = false;
        nos_enter_critical();
        if (q->count > 0U) {
            (void)memcpy(item, &q->buf[(size_t)q->head * q->item_size], q->item_size);
            q->head = (q->head + 1U) % q->length;
            q->count--;
            done = true;
        }
        nos_exit_critical();
        if (done) {
            return pdPASS;
        }
        if (wait_over(&w)) {
            return pdFAIL;
        }
        nos_pump();
    }
}

/* ------------------------------------------------------------------ software timers */

#ifndef NOS_MAX_TIMERS
#define NOS_MAX_TIMERS 4U
#endif

struct nos_timer {
    TimerCallbackFunction_t cb;
    void     *id;
    uint32_t  period_ms;
    uint32_t  start_ms;
    volatile uint8_t active;
    uint8_t   auto_reload;
};

static struct nos_timer *s_timers[NOS_MAX_TIMERS];
static volatile uint8_t  s_timers_busy = 0U;

TimerHandle_t xTimerCreate(const char *name, TickType_t period, UBaseType_t auto_reload,
                           void *timer_id, TimerCallbackFunction_t callback)
{
    (void)name;
    if ((callback == NULL) || (period == 0U)) {
        return NULL;
    }
    struct nos_timer *t = (struct nos_timer *)malloc(sizeof(*t));
    if (t == NULL) {
        return NULL;
    }
    t->cb          = callback;
    t->id          = timer_id;
    t->period_ms   = period;
    t->start_ms    = 0U;
    t->active      = 0U;
    t->auto_reload = (auto_reload != 0U) ? 1U : 0U;
    nos_enter_critical();
    for (uint32_t i = 0U; i < NOS_MAX_TIMERS; i++) {
        if (s_timers[i] == NULL) {
            s_timers[i] = t;
            nos_exit_critical();
            return t;
        }
    }
    nos_exit_critical();
    free(t);
    return NULL;
}

BaseType_t xTimerStart(TimerHandle_t t, TickType_t block_ticks)
{
    (void)block_ticks;
    if (t == NULL) {
        return pdFAIL;
    }
    t->start_ms = HAL_GetTick();
    t->active   = 1U;
    return pdPASS;
}

BaseType_t xTimerStop(TimerHandle_t t, TickType_t block_ticks)
{
    (void)block_ticks;
    if (t == NULL) {
        return pdFAIL;
    }
    t->active = 0U;
    return pdPASS;
}

BaseType_t xTimerDelete(TimerHandle_t t, TickType_t block_ticks)
{
    (void)block_ticks;
    if (t == NULL) {
        return pdFAIL;
    }
    nos_enter_critical();
    for (uint32_t i = 0U; i < NOS_MAX_TIMERS; i++) {
        if (s_timers[i] == t) {
            s_timers[i] = NULL;
        }
    }
    nos_exit_critical();
    t->active = 0U;
    free(t);
    return pdPASS;
}

void *pvTimerGetTimerID(TimerHandle_t t)
{
    return (t != NULL) ? t->id : NULL;
}

static void timers_service(void)
{
    if (s_timers_busy != 0U) {
        return;                       /* a callback is waiting inside the pump: do not run timers again */
    }
    s_timers_busy = 1U;
    for (uint32_t i = 0U; i < NOS_MAX_TIMERS; i++) {
        struct nos_timer *t = s_timers[i];
        if ((t == NULL) || (t->active == 0U)) {
            continue;
        }
        if ((HAL_GetTick() - t->start_ms) >= t->period_ms) {
            if (t->auto_reload != 0U) {
                t->start_ms += t->period_ms;
            } else {
                t->active = 0U;
            }
            t->cb(t);                 /* the callback may delete this timer: t is not used after it */
        }
    }
    s_timers_busy = 0U;
}