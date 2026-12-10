#include <string.h>

#include "lvgl.h"   // lv_tick_get
#include "trend.h"

/*
 * Three rings: fine[] holds the last 600 one-second samples, coarse[] the
 * last 360 ten-second means (an hour), slow[] the last 480 one-minute means
 * (8 hours). The newest sample of each is at index (count - 1) % N.
 */
static trend_pt_t fine[TREND_FINE_N], coarse[TREND_COARSE_N], slow[TREND_SLOW_N];
static uint32_t fine_n, coarse_n, slow_n;
typedef struct {
    int64_t sum[TREND_CH];
    int n[TREND_CH];
    trend_val_t last[TREND_CH];
} acc_t;
static acc_t acc10, acc60;

static trend_val_t mean(int64_t sum, int n)
{
    if (!n)
        return TREND_NONE;
    return (trend_val_t)(sum >= 0 ? (sum + n / 2) / n : (sum - n / 2) / n);
}

static void acc_add(acc_t *a, const trend_pt_t *q)
{
    for (int k = 0; k < TREND_CH; k++) {
        if (q->ch[k] != TREND_NONE) {
            a->sum[k] += q->ch[k];
            a->n[k]++;
        }
        a->last[k] = q->ch[k];
    }
}

// The mean of the seconds added since the last call; a TREND_LAST value is
// the last second's.
static trend_pt_t acc_take(acc_t *a)
{
    trend_pt_t c;
    for (int k = 0; k < TREND_CH; k++)
        c.ch[k] = (TREND_LAST >> k & 1u) ? a->last[k] : mean(a->sum[k], a->n[k]);
    memset(a, 0, sizeof *a);
    return c;
}

static void push(const trend_pt_t *qp)
{
    trend_pt_t q = *qp;
    fine[fine_n % TREND_FINE_N] = q;
    fine_n++;

    acc_add(&acc10, &q);
    acc_add(&acc60, &q);
    if (fine_n % 10 == 0) {
        coarse[coarse_n % TREND_COARSE_N] = acc_take(&acc10);
        coarse_n++;
    }
    if (fine_n % 60 == 0) {
        slow[slow_n % TREND_SLOW_N] = acc_take(&acc60);
        slow_n++;
    }
}

void trend_add(const trend_pt_t *q)
{
    // One sample per one-second slot of real time, the slots fixed from the
    // first call: a late call still fills its own slot, and slots the main
    // loop skipped (a stall) go in as no-data samples, so ages stay true on
    // the plot. slot_ms is where the next slot starts.
    static uint32_t slot_ms, last_ms;
    static bool started;
    uint32_t now = lv_tick_get();
    if (started) {
        int32_t early = (int32_t)(now - slot_ms);
        if (early < 0) {
            if (now - last_ms <= 500)
                return;                    // this slot already has its sample
            // A new second that falls just before the slot edge: the first
            // call came later in its second than this one (the caller is on
            // its own 1 s grid, a few ms late or more). Without this, about
            // every other reading would be dropped. The slots start here.
            slot_ms = now;
            early = 0;
        }
        uint32_t gap = (uint32_t)early / 1000, fill = gap;
        if (fill > TREND_SLOW_N * 60)
            fill = TREND_SLOW_N * 60;      // 8 hours is all that is kept
        trend_pt_t none;
        for (int k = 0; k < TREND_CH; k++)
            none.ch[k] = TREND_NONE;
        for (uint32_t i = 0; i < fill; i++)
            push(&none);
        slot_ms += (gap + 1) * 1000;
    } else {
        started = true;
        slot_ms = now + 1000;
    }
    last_ms = now;
    push(q);
}

uint32_t trend_seconds(void) { return fine_n; }

bool trend_fine(uint32_t age_s, trend_pt_t *o)
{
    if (age_s >= fine_n || age_s >= TREND_FINE_N)
        return false;
    *o = fine[(fine_n - 1 - age_s) % TREND_FINE_N];
    return true;
}

bool trend_coarse(uint32_t age_s, trend_pt_t *o)
{
    // The newest coarse sample covers the 10 s before the last multiple of
    // 10; the seconds since are only in fine[].
    uint32_t r = fine_n % 10;
    if (age_s < r)
        return trend_fine(age_s, o);
    uint32_t k = (age_s - r) / 10;
    if (k >= coarse_n || k >= TREND_COARSE_N)
        return false;
    *o = coarse[(coarse_n - 1 - k) % TREND_COARSE_N];
    return true;
}

bool trend_slow(uint32_t age_s, trend_pt_t *o)
{
    // As trend_coarse: the seconds since the last multiple of 60 are only
    // in coarse[] and fine[].
    uint32_t r = fine_n % 60;
    if (age_s < r)
        return trend_coarse(age_s, o);
    uint32_t k = (age_s - r) / 60;
    if (k >= slow_n || k >= TREND_SLOW_N)
        return false;
    *o = slow[(slow_n - 1 - k) % TREND_SLOW_N];
    return true;
}
