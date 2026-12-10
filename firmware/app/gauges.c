#include <math.h>

#include "lvgl.h"
#include "gauges.h"
#include "rpt200.h"

// The sample space gauge's tag goes with its model: PT-2 the PCR 280 direct,
// PT-3 the PCR 280 through the OmniControl, PT-4 the RPT 200 AR.
const char *gauge_name(io_gauge_t g)
{
    if (g != IO_PT1)
        return "PT-1";
    const io_state_t *s = io_state();
    return s->pt1_rpt ? "PT-4" : s->pt1_d ? "PT-2" : "PT-3";
}

bool gauge_mv_valid(int32_t mv) { return mv >= GAUGE_MV_MIN && mv <= GAUGE_MV_MAX; }

float gauge_mbar_of_mv(int32_t mv)
{
    return powf(10.0f, (float)mv / 1000.0f - 5.5f);
}

static bool rpt(io_gauge_t g) { return g == IO_PT1 && io_state()->pt1_rpt; }

bool gauge_ok(io_gauge_t g)
{
    const io_state_t *s = io_state();
    if (rpt(g))
        return s->started && s->rpt_ok;
    return s->started && s->aio_ok && gauge_mv_valid(s->mv[g]);
}

float gauge_mbar(io_gauge_t g)
{
    if (!gauge_ok(g))
        return -1.0f;
    return rpt(g) ? io_state()->rpt_mbar : gauge_mbar_of_mv(io_state()->mv[g]);
}

int32_t gauge_mmbar(io_gauge_t g)
{
    if (!gauge_ok(g))
        return INT32_MIN;
    float p = gauge_mbar(g) * 1000.0f + 0.5f;
    return p > 2.0e9f ? 2000000000 : (int32_t)p;
}

int gauge_top_mbar(io_gauge_t g) { return rpt(g) ? RPT200_TOP_MBAR : GAUGE_TOP_MBAR; }

bool gauge_over(io_gauge_t g)
{
    if (!gauge_ok(g))
        return false;
    return rpt(g) ? io_state()->rpt_over : io_state()->mv[g] > GAUGE_MV_TOP;
}

const char *gauge_fmt(char *buf, size_t n, float mbar)
{
    if (!(mbar > 0)) {
        lv_snprintf(buf, n, "0.00E+00");
        return buf;
    }
    int e = (int)floorf(log10f(mbar));
    int32_t m = (int32_t)lroundf(mbar / powf(10.0f, (float)e) * 100.0f);
    // Rounding can carry into the next decade (9.996 -> 10.00), and the
    // float power can land just under a decade (0.999...).
    if (m >= 1000) { m = (m + 5) / 10; e++; }
    if (m < 100)   { m *= 10; e--; }
    lv_snprintf(buf, n, "%ld.%02ldE%c%02d", (long)(m / 100), (long)(m % 100), e < 0 ? '-' : '+', e < 0 ? -e : e);
    return buf;
}

const char *gauge_text(char *buf, size_t n, float mbar)
{
    // Row r reads with r decimals from lo[r] up to lo[r - 1].
    static const float lo[3] = { 100.0f, 10.0f, 1.0f };
    static const long scale[3] = { 1, 10, 100 };
    if (!(mbar > 0.0f)) {
        lv_snprintf(buf, n, "0");
        return buf;
    }
    if (mbar < 1.0f) {
        // Rounding can carry into the next decade (0.09996 -> 1.00E-1),
        // and the float power can land just under one.
        int e = (int)floorf(log10f(mbar));
        long m = lroundf(mbar / powf(10.0f, (float)e) * 100.0f);
        if (m >= 1000) { m = 100; e++; }
        if (m < 100)   { m *= 10; e--; }
        if (e < 0) {
            lv_snprintf(buf, n, "%ld.%02ldE-%d", m / 100, m % 100, -e);
            return buf;
        }
        mbar = 1.0f;   // 0.9996 rounds to 1.00
    }
    int r = 0;
    while (r < 2 && mbar < lo[r])
        r++;
    long v = lroundf(mbar * (float)scale[r]);
    // Rounding carried into the row above: 9.996 is 10.00, read as 10.0.
    while (r > 0 && v >= lroundf(lo[r - 1] * (float)scale[r])) {
        r--;
        v = lroundf(mbar * (float)scale[r]);
    }
    if (r == 0)
        lv_snprintf(buf, n, "%ld", v);
    else
        lv_snprintf(buf, n, "%ld.%0*ld", v / scale[r], r, v % scale[r]);
    return buf;
}

const char *gauge_decade(char *buf, size_t n, int dec)
{
    static const char *const d[] = { "1", "10", "100", "1000", "10000" };
    if (dec >= 0 && dec <= 4)
        lv_snprintf(buf, n, "%s", d[dec]);
    else
        lv_snprintf(buf, n, "1E%d", dec);
    return buf;
}

int16_t gauge_log_milli(float mbar)
{
    if (!(mbar > 0))
        return INT16_MIN;
    float l = log10f(mbar) * 1000.0f;
    if (l < -6000) l = -6000;
    if (l > 4000) l = 4000;
    return (int16_t)lroundf(l);
}

float gauge_mbar_of_log(int32_t log_milli)
{
    return powf(10.0f, (float)log_milli / 1000.0f);
}
