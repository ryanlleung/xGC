#include "lvgl.h"   // lv_tick_get
#include "io.h"
#include "gauges.h"
#include "outputs.h"
#include "trendlog.h"

void trend_task(void)
{
    // One sample a second, on a one-second grid fixed from the first
    // reading; trend_add fills the seconds a stall skipped as no data.
    static uint32_t next_ms;
    static bool started;
    uint32_t now = lv_tick_get();
    if (!started) {
        if (!io_state()->started)
            return;
        started = true;
        next_ms = now;
    }
    int32_t late = (int32_t)(now - next_ms);
    if (late < 0)
        return;
    next_ms += ((uint32_t)late / 1000 + 1) * 1000;

    trend_pt_t q;
    for (int g = 0; g < 2; g++)
        q.ch[TREND_PT1 + g] = gauge_ok((io_gauge_t)g) ? (trend_val_t)gauge_log_milli(gauge_mbar((io_gauge_t)g)) : TREND_NONE;
    q.ch[TREND_HE] = (trend_val_t)((out_helium_peak() + 5) / 10);   // a Low temp pulse is shorter than a second
    q.ch[TREND_PUMP] = out_pilot() ? 100 : 0;
    trend_add(&q);
}
