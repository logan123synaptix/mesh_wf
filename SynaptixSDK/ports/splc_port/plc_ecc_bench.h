/* TEMPORARY: times the three P-256 operations of the handshake. Remove after measuring. */
#ifndef PLC_ECC_BENCH_H
#define PLC_ECC_BENCH_H
#include <stdint.h>

typedef struct {
    uint32_t make_key_us, shared_us, sign_us, cpu_hz;
    uint8_t  ok;   /* 1 = all calls succeeded and ECDH matched vector V0 */
} plc_ecc_bench_t;

/* kick refreshes the watchdog (may be NULL). Each time is the worst of 3 runs. */
void plc_ecc_bench_run(plc_ecc_bench_t *r, void (*kick)(void));
#endif