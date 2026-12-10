#ifndef _TRENDLOG_H_
#define _TRENDLOG_H_

#include "trend.h"

/**
 * @brief What the trend records each second (lib/trend), for the Trend
 * page and the Home sparkline.
 *
 * Pressures are kept as log10(mbar) x 1000 (both gauges span decades), so
 * a 10 s or 1 min mean is the geometric mean.
 */
enum {
    TREND_PT1,    // the sample space gauge: log10(mbar) x 1000, or TREND_NONE (no reading)
    TREND_PT2,    // PT-1, the same
    TREND_HE,     // helium valve command, %, the largest in the second
    TREND_PUMP,   // pump valve pilot on, % of the time (0 or 100 in a 1 s sample)
};

void trend_task(void);              // every main loop pass: one sample a second

#endif // _TRENDLOG_H_
