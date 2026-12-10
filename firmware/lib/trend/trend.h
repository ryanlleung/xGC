#ifndef _TREND_H_
#define _TREND_H_

#include <stdbool.h>
#include <stdint.h>

#include "lib_config.h"

/**
 * @brief History for a Trend page and sparklines: TREND_CH values a sample.
 * One sample a second for 10 minutes, one every 10 s (the mean of those
 * ten) for an hour and one every minute (the mean of those sixty) for 8
 * hours. RAM only: empty after a restart.
 *
 * From lib_config.h:
 *   TREND_CH    values in a sample (the product names them)
 *   TREND_16    1: values are int16_t (half the RAM); else int32_t
 *   TREND_LAST  a bit for each value that is not averaged: its 10 s and
 *               1 min samples take the last second's value (a setpoint)
 * RAM: 1440 samples of TREND_CH values.
 */
#define TREND_FINE_N    600     // 1 s samples
#define TREND_COARSE_N  360     // 10 s samples
#define TREND_SLOW_N    480     // 60 s samples

#if defined(TREND_16) && TREND_16
typedef int16_t trend_val_t;
#define TREND_NONE      INT16_MIN
#else
typedef int32_t trend_val_t;
#define TREND_NONE      INT32_MIN
#endif
#ifndef TREND_LAST
#define TREND_LAST      0u
#endif

typedef struct {
    trend_val_t ch[TREND_CH];   // each a value, or TREND_NONE (nothing to record)
} trend_pt_t;

// The values now. Call about once a second: one sample goes into each
// one-second slot of real time, the slots fixed from the first call. A late
// call still fills its own slot, a second call in a slot is dropped, and
// slots that were skipped (a stall) go in as TREND_NONE, so ages stay true
// on the plot.
void trend_add(const trend_pt_t *q);
uint32_t trend_seconds(void);                     // samples taken since start-up
// The 1 s sample age_s seconds ago (0 = newest), false if none.
bool trend_fine(uint32_t age_s, trend_pt_t *o);
// The 10 s sample covering age_s seconds ago, false if none.
bool trend_coarse(uint32_t age_s, trend_pt_t *o);
// The 60 s sample covering age_s seconds ago, false if none.
bool trend_slow(uint32_t age_s, trend_pt_t *o);

#endif // _TREND_H_
