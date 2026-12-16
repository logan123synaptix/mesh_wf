#include "main.h"                    /* NVIC_SystemReset (host_board_reset), HAL_GetTick */
#include "splc_port.h"
#include "splc_wifi_port.h"
#include "splc_rtc_port.h"
#include "splc_indicators_port.h"
#include "splc_boot_button_port.h"   /* PA0 held 7 s -> system bootloader (DFU) */
#include "splc_wdt_port.h"           /* IWDG supervisor (SPLC_WDG_ENABLE), channel NET of the ST67 state machine */
#include "sx_mqtt.h"
#if SPLC_HTTP_HOST
#include "sx_http.h"          /* HTTP_CLIENT Outbound slots (non-OS) */
#endif
#if SPLC_TCP_HOST
#include "sx_tcp.h"           /* TCP client blocks (non-OS) */
#endif
#if SPLC_MODBUS_TCP
#include "st67_modbus_tcp.h"   /* Modbus TCP slave over the ST67 sockets (non-OS: st67_modbus_tcp_service) */
#endif

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "FreeRTOS.h"          /* the non-OS shim (libs/st67w611/port/nos/include): vTaskDelay = pumped wait */
#include "task.h"
#include "nos_rtos.h"
#include "nos_vendor.h"       /* nos_vendor_adapt_all() */

#include "plc_engine.h"
#include "plc_modbus_cfg.h"
#include "plc_secure_service.h"   /* wrap the TCP App-link like the board transport (plc_engine.c) */
#include "plc_systag.h"        /* System Tags 1000..1007 / Modbus 0x0820: SYS_COMM_OK source */
#include "sx_adc.h"
#include "splc_opt.h"
#if SPLC_MQTT_ENABLE
#include "st67_mqtt.h"         /* st67_mqtt_is_connected() for SYS_COMM_OK source 2 */
#endif
#include "splc_log.h"
#include "logger.h"

#if SPLC_HOST_WIFI_TASK
#include "st67w611.h"
#include "st67w611_spi_port.h"
#endif

static const char *TAG = "SPLC_PORT";


/* ------------------------------------------------------------------------ */
/* ------------------------------------------------------------------------ */
/* Assert capture (the shim's configASSERT calls nos_assert_failed, nos_rtos.c)  */
/* Plain globals, no logging: the failing assert may itself be in the log path.  */
/* After a hang: nm | findstr g_splc_assert, then -r32 <addr> 4 gives            */
/* {magic, file ptr, line, lr}; read the file string with -r8 <ptr> 64. The IWDG  */
/* then resets the board.                                                        */
/* ------------------------------------------------------------------------ */

typedef struct {
    volatile uint32_t magic;       /* 0xA55E7700 once an assert has fired */
    const char * volatile file;
    volatile int32_t  line;
    volatile uint32_t lr;          /* return address of the failing function */
} splc_assert_info_t;

splc_assert_info_t g_splc_assert;

/* Overrides the weak nos_assert_failed() of the shim. */
void nos_assert_failed(const char *file, int line)
{
    __disable_irq();
    g_splc_assert.file  = file;
    g_splc_assert.line  = (int32_t)line;
    g_splc_assert.lr    = (uint32_t)(uintptr_t)__builtin_return_address(0);
    g_splc_assert.magic = 0xA55E7700U;
    for (;;) {
    }
}

/* ------------------------------------------------------------------------ */
/* No ADC on this board (0 AI, no hadc1 in CubeMX): SPLC_ADC_BUILTIN = 0      */
/* makes the library expect the host to supply these two.                    */
/* ------------------------------------------------------------------------ */

void sx_adc_init(sx_adc_config_t *config, sx_adc_resolution_t resolution)
{
    (void)config;
    (void)resolution;
}

uint32_t sx_adc_read(sx_adc_config_t *config)
{
    (void)config;
    return 0U;
}

/* ------------------------------------------------------------------------ */
/* System Tags: SYS_COMM_OK source (tag 1007 / Modbus 0x0827)                   */
/* SPLC_SYSTAG_COMM_SRC: 0 = none registered, SYS_COMM_OK stays 1 (as before)  */
/*                       1 = Wi-Fi has an IP address                            */
/*                       2 = MQTT client of the module is connected             */
/* PENDING the App team's answer: the meaning of SYS_COMM_OK is not decided.   */
/* Both getters are safe to call from the SPLC task (critical section / header */
/* says st67_mqtt_is_connected() may be called from any task) and do not block.*/
/* ------------------------------------------------------------------------ */

#ifndef SPLC_SYSTAG_COMM_SRC
#define SPLC_SYSTAG_COMM_SRC   0
#endif

#if SPLC_SYSTAG_ENABLE && (SPLC_SYSTAG_COMM_SRC == 1)
static bool systag_comm_ok(void)
{
    return splc_wifi_port_has_ip();
}
#elif SPLC_SYSTAG_ENABLE && (SPLC_SYSTAG_COMM_SRC == 2)
#if !SPLC_MQTT_ENABLE
#error "SPLC_SYSTAG_COMM_SRC 2 needs SPLC_MQTT_ENABLE = 1"
#endif
static bool systag_comm_ok(void)
{
    return st67_mqtt_is_connected();
}
#endif

/* ------------------------------------------------------------------------ */
/* Engine step (was the SPLC task)                                           */
/* ------------------------------------------------------------------------ */

/* Runs from nos_pump(): once per app_run() pass and in every wait of a blocking ST67 call. The pump skips it
 * while it is already running, so it is never re-entered. It must not wait for anything another step produces.
 * sx_mqtt_pump() only moves data between mailboxes (no ST67 call), so it is safe while an ST67 command is
 * waiting further down the stack. */
static void engine_step(void *arg)
{
    (void)arg;
    const uint32_t now = HAL_GetTick();
    plc_engine_poll();
    sx_mqtt_pump(now);
    splc_boot_button_poll(now);
}

/* ------------------------------------------------------------------------ */
/* ST67 state machine (was the Wi-Fi task)                                   */
/* ------------------------------------------------------------------------ */

#if SPLC_HOST_WIFI_TASK

enum {
    ST67_STAGE_IDLE = 0,
    ST67_STAGE_PROBE,      /* waiting for the module on RDY */
    ST67_STAGE_INIT,       /* st67w611_init() */
    ST67_STAGE_START,      /* st67w611_start(): W6X_Init + Wi-Fi init (blocking, pumped) */
    ST67_STAGE_READY,      /* SERVICE state */
    ST67_STAGE_FAILED,     /* bring-up failed: SERVICE state without MQTT */
};

/* Bring-up diagnosis without a debugger: read with the debugger / SWV. */
static volatile uint8_t  s_st67_stage;
static volatile int32_t  s_st67_last_status;
static volatile uint32_t s_st67_start_t0;     /* ms tick when st67w611_start() was called */
static volatile uint32_t s_st67_start_ms;     /* how long it took (0 = still running) */

typedef enum { HOST_PROBE = 0, HOST_BRINGUP, HOST_SERVICE } host_state_t;
static host_state_t s_host_state = HOST_PROBE;
static uint32_t     s_probe_next_ms;
static bool         s_probe_absent_logged;
static bool         s_st67_ok;                /* st67w611_start() returned OK: MQTT may run */

/* Vendor driver log -> the host logger, debug level. Runs from the log step (drained by the pump). */
static void st67_vendor_log_out(const char *message)
{
    log_debug(TAG, "vendor: %s", message);
}

static void st67_event_cb(st67w611_event_t event, void *event_data, void *user_context)
{
    (void)user_context;
    /* Runs in the vendor callback context: no blocking, no logging of long text.
     * The Wi-Fi glue only copies a few values and sets a command bit. */
    splc_wifi_port_on_event(event, event_data);
}

/* The module restarted (soft reset / reset): its MQTT session is gone. The hook runs under the
 * facade's lock, so it only sets a flag. */
static st67w611_status_t st67_after_restart(void *context)
{
    (void)context;
    sx_mqtt_notify_module_reset();
    return ST67W611_OK;
}

/* PROBE: the presence gate. With no module fitted (RDY floating) the vendor driver must not be started: the
 * board keeps running (USB link, rules, RS485) without Wi-Fi. Re-probed every 5 s, so a module that is still
 * booting, or fitted later, is picked up. Never blocks. */
static void host_probe(void)
{
    s_st67_stage = ST67_STAGE_PROBE;
    const uint32_t now = HAL_GetTick();
    if ((int32_t)(now - s_probe_next_ms) < 0) {
        plc_wdt_alive(SPLC_WDT_CH_NET);   /* no module fitted is not a fault: the re-probe state is alive */
        splc_wifi_port_loop_tick();       /* indicator: the ST67 state machine is running */
        return;
    }
    if (!meshwf_st67_module_present()) {
        if (!s_probe_absent_logged) {
            log_warn(TAG, "ST67 module not detected on RDY: Wi-Fi/MQTT off, re-probing every 5 s");
            s_probe_absent_logged = true;
        }
        s_probe_next_ms = now + 5000U;
        plc_wdt_alive(SPLC_WDT_CH_NET);
        splc_wifi_port_loop_tick();
        return;
    }
    if (s_probe_absent_logged) {
        log_debug(TAG, "ST67 module detected, starting the driver");
    }
    s_host_state = HOST_BRINGUP;
}

/* BRINGUP: st67w611_init() + st67w611_start() block for several seconds (start ~5.8 s). The shim pumps while
 * they wait (engine, IWDG step, SPI/AT steps). While they run, host code reached from the pump must not call
 * the ST67 facade: it returns BUSY. */
static void host_bringup(void)
{
    static const st67w611_lifecycle_hooks_t hooks = {
        .before_transport_restart = NULL,
        .after_transport_restart  = st67_after_restart,
        .context                  = NULL,
    };

    static const st67w611_config_t cfg = {
        .port_ops     = &meshwf_st67_port_ops,
        .port_context = NULL,
        .event_cb     = st67_event_cb,
        .user_context = NULL,
        .capabilities = NULL,
        .lifecycle    = &hooks,
        .recovery     = {
            .max_transport_retries = 2U,
            .retry_delay_ms        = 100U,
            .reset_timeout_ms      = 3000U,
        },
    };

    /* Vendor logging must be set up before the driver runs: its log queue is NULL until then. */
    if (st67w611_vendor_log_init(st67_vendor_log_out) != ST67W611_OK) {
        log_error(TAG, "ST67 vendor log init failed (vendor messages will be lost)");
    }

    /* Give channel NET room; plc_wdt_alive() below sets the normal deadline again once the bring-up is over. */
    plc_wdt_grace(SPLC_WDT_CH_NET, SPLC_WDG_ST67_START_GRACE_MS);
    s_st67_stage = ST67_STAGE_INIT;
    st67w611_status_t st = st67w611_init(&cfg);
    if (st == ST67W611_OK) {
        s_st67_start_t0 = HAL_GetTick();
        s_st67_stage = ST67_STAGE_START;
        st = st67w611_start();
        s_st67_start_ms = HAL_GetTick() - s_st67_start_t0;
    }
    s_st67_last_status = (int32_t)st;
    s_st67_ok = (st == ST67W611_OK);
    if (!s_st67_ok) {
        s_st67_stage = ST67_STAGE_FAILED;
        log_error(TAG, "ST67 bring-up failed: %s", st67w611_status_string(st));
    } else {
        s_st67_stage = ST67_STAGE_READY;
        log_debug(TAG, "ST67 READY");
        splc_wifi_port_set_ready(true);   /* from now on connect / scan are accepted */
    }
    plc_wdt_alive(SPLC_WDT_CH_NET);   /* bring-up over: back to the normal deadline */
    splc_wifi_port_loop_tick();
    s_host_state = HOST_SERVICE;
}

/* SERVICE: one pass = the worker of the SimplePLC Wi-Fi block (connect, scan, IP polling; it waits for a
 * command at most SPLC_HOST_ST67_LOOP_MS, pumping) + the MQTT client of the module + the Modbus TCP slave
 * (both only after a good bring-up). connect / scan / MQTT calls inside block for seconds but are pumped. */
static void host_service(void)
{
    splc_wifi_port_service(SPLC_HOST_ST67_LOOP_MS);
    if (s_st67_ok) {
        sx_mqtt_service(HAL_GetTick(), splc_wifi_port_has_ip());
#if SPLC_HTTP_HOST
        sx_http_service(HAL_GetTick(), splc_wifi_port_has_ip());
#endif
#if SPLC_TCP_HOST
        sx_tcp_service(HAL_GetTick(), splc_wifi_port_has_ip());
#endif
#if SPLC_MODBUS_TCP
        st67_modbus_tcp_service(HAL_GetTick());   /* Modbus TCP slave state machine (never blocks long) */
#endif
    }
#if !SPLC_WIFI_ENABLE
    {   /* the service call is a no-op without the Wi-Fi block */
        const uint32_t t0 = HAL_GetTick();
        while ((uint32_t)(HAL_GetTick() - t0) < 250U) {
            nos_pump();
        }
    }
#endif
    plc_wdt_alive(SPLC_WDT_CH_NET);   /* one full pass of the ST67 state machine */
    splc_wifi_port_loop_tick();       /* indicator: LEDs report FAILED when this stops (SPLC_IND_NET_STALE_MS) */
}

#endif /* SPLC_HOST_WIFI_TASK */

/* Last resort of the MQTT supervisor (sx_mqtt.c, D14/D16): reset the whole board. Called from the SERVICE state
 * only when MQTT has been down for SX_MQTT_BOARD_RESET_AFTER_MS AND the module does not answer.
 * The next boot logs "reset cause ... SOFT=1" (splc_wdt_port_boot_report). Not tied to
 * SPLC_WDG_ENABLE: it is a plain system reset. */
static void host_board_reset(const char *why)
{
    log_error("NET_RECOVERY", "resetting the board: %s", (why != NULL) ? why : "?");
    vTaskDelay(pdMS_TO_TICKS(200U));   /* a pumped wait: lets the log line leave over USB-CDC (tud_task) */
    NVIC_SystemReset();
}

/* Boot-phase IWDG refresh: the CubeMX IWDG already counts when app_init() runs, and the pump (supervisor step)
 * is not running yet during the long init calls below. */
static void boot_kick(void)
{
    splc_wdt_port_boot_kick();
}

bool splc_host_init(void)
{
    static bool started;
    if (started) {
        return false;
    }
    started = true;

    boot_kick();
    /* Registers the vendor steps (SPI engine, Modem_Process, log output) if the startup code did not run the
     * constructors of port/nos/vendor_wrap. Registering twice is harmless. Without these steps xTaskCreate()
     * of the vendor fails ("xTaskCreate failed to create"). */
    nos_vendor_adapt_all();

    splc_wdt_port_init();   /* hooks + channel NET (no logging yet) */
    if (!splc_wdt_port_start()) {   /* the supervisor step: the only caller of the IWDG refresh from now on */
        return false;
    }

#if SPLC_MQTT_ENABLE
    {
        static const sx_mqtt_recovery_ops_t recovery_ops = {
            .wifi_relink         = splc_wifi_port_relink,
            .board_reset         = host_board_reset,
            .module_unresponsive = splc_wifi_port_module_unresponsive,
        };
        sx_mqtt_set_recovery_ops(&recovery_ops);   /* before the ST67 state machine runs */
    }
#endif

    sx_mqtt_init();      /* register the publish callback BEFORE the engine starts (plc_mqtt.h) */
#if SPLC_HTTP_HOST
    sx_http_init();      /* registers the HTTP request function: capability bit 12 */
#endif
#if SPLC_TCP_HOST
    sx_tcp_init();       /* registers the TCP send function: capability bit 17 */
#endif
    boot_kick();
    plc_engine_init();   /* board_hw_init() runs inside: log UART, DI/DO, RS485 link */
    boot_kick();
    splc_wdt_port_boot_report();   /* reset cause + IWDG settings (needs the logger) */
#if SPLC_SYSTAG_ENABLE && (SPLC_SYSTAG_COMM_SRC != 0)
    plc_systag_set_comm_ok_fn(systag_comm_ok);   /* before the first scan; without it SYS_COMM_OK = 1 */
    log_debug(TAG, "System Tags: SYS_COMM_OK source = %d (1 = Wi-Fi IP, 2 = MQTT connected)",
             (int)SPLC_SYSTAG_COMM_SRC);
#elif SPLC_SYSTAG_ENABLE
    log_debug(TAG, "System Tags: no SYS_COMM_OK source registered, SYS_COMM_OK = 1");
#endif
    splc_rtc_port_init();    /* external RTC (I2C1): chip init + plc_rtc hooks, before the first scan */
    boot_kick();
    splc_wifi_port_init();   /* register the Wi-Fi ops (0x1300 block); the ST67 state machine does the work */
    splc_indicators_port_init();   /* 3 LEDs; the library closes its table at the first scan */
    boot_kick();

#if SPLC_MODBUS_TCP
    /* Modbus TCP slave: second App-link transport next to USB. Driven by st67_modbus_tcp_service() in
     * host_service(); not built while the CMake option SPLC_MODBUS_TCP_ENABLE is OFF (default here). */
    {
        modbus_transport_t tcp_raw;
        modbus_transport_t tcp_tr;
#if ST67_NON_OS
        st67_modbus_tcp_set_reset_fn(splc_wifi_port_reset_module);   /* stuck listener -> reset the ST67 */
#endif
        if (!st67_modbus_tcp_create(&tcp_raw, splc_wifi_port_has_ip)) {
            log_error(TAG, "Modbus TCP: create failed, TCP slave is off");
        } else if (!plc_secure_service_wrap(&tcp_raw, &tcp_tr)) {
            /* No secure link slot: never leave Modbus TCP open next to a STRICT USB link. */
            log_error(TAG, "Modbus TCP: secure wrap failed, TCP slave is off");
        } else if (!plc_modbus_cfg_add_transport(&tcp_tr)) {
            log_error(TAG, "Modbus TCP: plc_modbus_cfg_add_transport failed");
        } else {
            log_debug(TAG, "Modbus TCP slave registered as App-link transport");
        }
    }
#else
    log_debug(TAG, "Modbus TCP: not built in this firmware (SPLC_MODBUS_TCP_ENABLE OFF)");
#endif

    /* Last: the engine step, so no scan runs from a pump during the init above. */
    if (!nos_register_step(engine_step, NULL, "splc")) {
        log_error(TAG, "cannot register the engine step (NOS_MAX_STEPS)");
        return false;
    }
    boot_kick();
    return true;
}

void splc_host_run(void)
{
    nos_pump();   /* every registered step: engine, IWDG supervisor, SPI engine, AT parser, log */
#if SPLC_HOST_WIFI_TASK
    switch (s_host_state) {
    case HOST_PROBE:   host_probe();   break;
    case HOST_BRINGUP: host_bringup(); break;
    case HOST_SERVICE: host_service(); break;
    default:           s_host_state = HOST_PROBE; break;
    }
#endif
}