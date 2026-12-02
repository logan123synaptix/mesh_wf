#ifndef ST67W611_SOFT_RESET_H
#define ST67W611_SOFT_RESET_H

/* Soft reset (AT+RST) of the ST67W611 (works without an EN pin).
 *
 * Thin wrapper of st67w611_soft_reset() (libs/st67w611). The facade owns the
 * operation lock and the state machine, so the reset is serialised against
 * connect/disconnect/scan by the library itself and the state ends READY.
 *
 * Do NOT use st67w611_reset() on a board without EN: it de-initialises the
 * vendor driver before its hardware reset fails and leaves the driver stopped.
 *
 * What it can NOT do: recover a module that is hung hard and does not answer
 * AT commands (the vendor reset fails at its first AT command and changes
 * nothing; state ERROR, retry-safe). Only the EN pin can. Report the error.
 *
 * Blocking (seconds), task context only. All sockets/MQTT sessions and the AP
 * link are lost; connect again with meshwf_st67_wifi_switch().
 *
 * Return: st67w611_soft_reset() codes (OK, NOT_INITIALIZED, INVALID_STATE,
 * NOT_READY, BUSY, TIMEOUT, VENDOR, or what a lifecycle hook returned). */

#include <stdbool.h>
#include "main.h"            /* CubeMX labels: ST67_EN_GPIO_Port / ST67_EN_Pin when the EN pin exists */
#include "st67w611.h"

/* MESHWF_ST67_HW_RESET selects the reset used by the Wi-Fi recovery, at compile time:
 *   1 = the board has an EN pin: hardware reset (meshwf_st67_hard_reset). The soft reset is not used
 *       by the recovery any more.
 *   0 = no EN pin: soft reset (AT+RST, meshwf_st67_soft_reset), exactly as before. No hardware-reset
 *       code is compiled.
 * Default: 1 when main.h defines the CubeMX label ST67_EN (ST67_EN_GPIO_Port and ST67_EN_Pin), else 0.
 * Override with -DMESHWF_ST67_HW_RESET=0 to force the soft reset on a board that has EN. */
#ifndef MESHWF_ST67_HW_RESET
#if defined(ST67_EN_GPIO_Port) && defined(ST67_EN_Pin)
#define MESHWF_ST67_HW_RESET   1
#else
#define MESHWF_ST67_HW_RESET   0
#endif
#endif
#if MESHWF_ST67_HW_RESET && !(defined(ST67_EN_GPIO_Port) && defined(ST67_EN_Pin))
#error "MESHWF_ST67_HW_RESET = 1 needs the CubeMX label ST67_EN (ST67_EN_GPIO_Port / ST67_EN_Pin in main.h)"
#endif

st67w611_status_t meshwf_st67_soft_reset(void);

#if MESHWF_ST67_HW_RESET
/* Hardware reset through the EN pin + full driver re-initialisation (st67w611_reset()): the way out
 * of a module that is hung hard and no longer answers AT commands. Only built when the board has EN
 * (MESHWF_ST67_HW_RESET = 1); without EN the soft reset above is the only reset and this function
 * does not exist. On success the state is READY and the facade posts READY (the Wi-Fi glue then
 * rejoins the network). If it fails midway the driver stays stopped (state ERROR, not started):
 * call it again, it recovers from that state. Blocking (~6..8 s), task context only. */
st67w611_status_t meshwf_st67_hard_reset(void);
#endif

#endif