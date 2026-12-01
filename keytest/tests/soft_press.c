/* SPDX-License-Identifier: MPL-2.0
 * KEYTEST: a soft press, sample by sample, through lib/sense.c at the stock threshold and at lighter ones.
 *   cc -I base/include -I base/lib keytest/tests/soft_press.c -lm -o /tmp/soft && /tmp/soft */
#include <stdio.h>
#include <stdint.h>
#include "fastmath.h"
static inline int32_t clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
#include "sense.c"

static void cfg(uint32_t press)
{
    sn_cfg.touch = 900; sn_cfg.press = (uint16_t)press; sn_cfg.release = (uint16_t)(press + (900u - press) / 2u);
    sn_cfg.wait = 0; sn_cfg.drive = 0; sn_cfg.ticks_per_ms = 24000;   /* as KEYTEST's light_apply */
}
/* a quick tap: deep enough, but below the touch line for only `n` samples (2.2 ms each) */
static int tap(uint32_t wait, uint32_t n, uint32_t *t)
{
    sense_ev_t e;
    uint32_t i;
    int on = 0;
    sense_init(1u);
    cfg(400);
    sn_cfg.wait = (uint8_t)wait;
    for (i = 0; i < n; i++) sense_sample(0, 300, (*t += 53000), 0);
    for (i = 0; i < 4; i++) sense_sample(0, 1023, (*t += 53000), 0);
    while (sense_take(&e)) on += e.type == EV_ON;
    return on;
}
/* one press: falls to `deep` over a few samples, holds, rises back open (pulled-up samples only) */
static void press(uint32_t key, uint32_t deep, uint32_t *t)
{
    static const float F[] = {0.0f, 0.3f, 0.7f, 1.0f};
    uint32_t i;
    for (i = 0; i < 4; i++) sense_sample(key, (uint32_t)(1023 - (1023 - deep) * F[i]), (*t += 53000), 0);
    for (i = 0; i < 40; i++) sense_sample(key, deep + (i & 1u) * 6u, (*t += 53000), 0);   /* held, with noise */
    for (i = 4; i-- > 0;) sense_sample(key, (uint32_t)(1023 - (1023 - deep) * F[i]), (*t += 53000), 0);
    for (i = 0; i < 4; i++) sense_sample(key, 1023, (*t += 53000), 0);
}
static int count(int type) { sense_ev_t e; int n = 0; while (sense_take(&e)) n += e.type == type; return n; }

int main(void)
{
    static const uint32_t DEEP[] = {300, 450, 550, 650, 750};    /* firm .. very light */
    static const uint32_t PRESS[] = {400, 520, 600, 700, 800};   /* LIGHTNESS 0, 6, 10, 15, 20 */
    uint32_t i, j, t = 0;
    int fails = 0;
    printf("deepest reading:   ");
    for (j = 0; j < 5; j++) printf("%6u", DEEP[j]);
    printf("\n");
    for (i = 0; i < 5; i++) {
        printf("counts below %3u: ", PRESS[i]);
        for (j = 0; j < 5; j++) {
            int on, off;
            sense_init(1u);
            cfg(PRESS[i]);
            press(0, DEEP[j], &t);
            on = count(EV_ON);
            sense_init(1u); cfg(PRESS[i]);
            press(0, DEEP[j], &t);
            { sense_ev_t e; off = 0; while (sense_take(&e)) off += e.type == EV_OFF; }
            printf("%6s", on == 1 ? "plays" : "MISS");
            if ((DEEP[j] < PRESS[i]) != (on == 1) || (on == 1 && off != 1)) fails++;
        }
        printf("\n");
    }
    printf("a 2-sample tap (4 ms): old wait %s, KEYTEST %s\n", tap(2, 2, &t) ? "plays" : "MISS", tap(0, 2, &t) ? "plays" : "MISS");
    if (tap(2, 2, &t) || !tap(0, 1, &t) || !tap(0, 2, &t)) fails++;
    printf(fails ? "FAIL %d\n" : "ok\n", fails);
    return fails != 0;
}
