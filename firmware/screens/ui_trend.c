#include <math.h>
#include <string.h>

#include "lvgl.h"
#include "trendlog.h"
#include "gauges.h"
#include "ui.h"

/* --------------------------------------------------------------------------
 * Trend and the strip's sparkline, drawn straight from trend.c on a draw
 * event (no lv_chart, no point arrays in the LVGL heap).
 *   Trend   chart card 10,48 343x160: two plots, each gauge on its own log
 *           axis (the two can be six decades apart with the pump valve
 *           shut): the sample space over the pump line. Each axis spans the
 *           whole decades its trace covers in the window, 1000 mb at the
 *           most (a reading above it draws along the top), labelled at the
 *           top and bottom decade: plain from 1 mb up, "1E-2" below. Shading behind a plot is a valve that
 *           was open, with its key in the top row ("Valve open: Pump,
 *           Helium"): grey for the pump valve on both plots (it joins the
 *           sample space to the pump line), blue for the helium valve on
 *           the sample space only (helium goes into the sample space; with
 *           the pump valve shut whenever it is open, it never reaches the
 *           pump line). The pens are dark, so blue is only the helium
 *           valve. Up / Range / Down on the right: 1, 2, 5, 10, 30 min and
 *           1, 2, 4, 8 hours.
 *   Spark   the sample space gauge over the last 5 min (all of it before the first 5 min,
 *           at least 1 min), log scale, one dark pen, no axes. Its range is
 *           the trace's own, at least 0.2 decade, so a steady reading is a
 *           level line at mid height and a change fills the height.
 * ------------------------------------------------------------------------ */
#define COL_P1    UI_TEXT
#define COL_PUMP  UI_PICK(0xDCE2E8, 0x2A343E)   // pump valve open
#define COL_HE    UI_PICK(0xD3E4F3, 0x1F3A52)   // helium valve open
#define COL_GRID  UI_PICK(0xAEB9C4, 0x55616C)

// Points to plot: each the mean of the samples in a fixed slot of time,
// counted from start-up so a point keeps its value as the plot moves left.
// Pressures are log10(mb) x 1000, so the mean is the geometric one.
#define PTS_MAX 128
enum { V_P1, V_P2, V_HE, V_PUMP, V_N };
static struct {
    float age;            // seconds before the newest sample
    int32_t v[V_N];       // means, or TREND_NONE
} pts[PTS_MAX];
static int pts_n;

static int32_t val(const trend_pt_t *q, int k)
{
    switch (k) {
    case V_P1: return q->ch[TREND_PT1];
    case V_P2: return q->ch[TREND_PT2];
    case V_HE: return q->ch[TREND_HE];
    default:   return q->ch[TREND_PUMP];
    }
}

// Seconds between the stored samples a window of win seconds reads: 1 s
// up to 10 min, 10 s means up to an hour, 1 min means beyond.
static uint32_t spacing(uint32_t win)
{
    return win <= TREND_FINE_N ? 1 : win <= TREND_COARSE_N * 10 ? 10 : 60;
}

// The stored sample of spacing r covering age_s seconds ago.
static bool sample(uint32_t r, uint32_t age_s, trend_pt_t *o)
{
    return r == 1 ? trend_fine(age_s, o) : r == 10 ? trend_coarse(age_s, o) : trend_slow(age_s, o);
}

// Seconds per plotted point for a window of win seconds in n points.
static uint32_t slot_s(uint32_t win, int n)
{
    uint32_t r = spacing(win);
    uint32_t slot = (win + (uint32_t)(n - 2)) / (uint32_t)(n - 1);
    return (slot + r - 1) / r * r;
}

static void pts_build(uint32_t win, int n)
{
    // The board draws in strips and the draw event runs once per strip:
    // the points are built once per new sample or window.
    static uint32_t b_win, b_total = UINT32_MAX;
    static int b_n;
    uint32_t total = trend_seconds();
    if (win == b_win && n == b_n && total == b_total)
        return;
    b_win = win;
    b_n = n;
    b_total = total;
    uint32_t r = spacing(win);
    uint32_t slot = slot_s(win, n);
    pts_n = 0;
    if (!total)
        return;
    uint32_t t_new = total - 1;
    uint32_t j0 = t_new / slot;
    uint32_t nslot = win / slot + 1;
    if (nslot > PTS_MAX) nslot = PTS_MAX;
    for (uint32_t j = nslot; j-- > 0;) {                  // oldest first
        if (j > j0) continue;
        uint32_t s0 = (j0 - j) * slot, s1 = s0 + slot - 1;
        if (s1 > t_new) s1 = t_new;
        if (t_new - s0 > win + slot) continue;
        int64_t sum[V_N] = { 0 };
        int cnt[V_N] = { 0 };
        for (uint32_t t = s0; t <= s1; t += r) {
            trend_pt_t q;
            uint32_t age = t_new - (r == 1 ? t : (t + r - 1 < t_new ? t + r - 1 : t_new));
            bool ok = sample(r, age, &q);
            if (!ok) continue;
            for (int k = 0; k < V_N; k++) {
                int32_t v = val(&q, k);
                if (v == TREND_NONE) continue;
                sum[k] += v;
                cnt[k]++;
            }
        }
        float age = (float)t_new - ((float)s0 + (float)s1) / 2.0f;
        if (age > (float)win) continue;
        for (int k = 0; k < V_N; k++)
            pts[pts_n].v[k] = cnt[k] ? (int32_t)(sum[k] / cnt[k]) : TREND_NONE;
        pts[pts_n].age = age;
        pts_n++;
    }
}

/* The board renders in strips and these draw events run once per strip, so
 * whatever misses the strip is skipped before LVGL makes a draw task. */
static bool off_strip(const lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    const lv_area_t *c = &layer->_clip_area;
    return x2 < c->x1 || x1 > c->x2 || y2 < c->y1 || y1 > c->y2;
}

static void line(lv_layer_t *layer, lv_color_t c, int32_t w, float x1, float y1, float x2, float y2)
{
    if (off_strip(layer, (int32_t)fminf(x1, x2) - w, (int32_t)fminf(y1, y2) - w,
                  (int32_t)fmaxf(x1, x2) + w, (int32_t)fmaxf(y1, y2) + w))
        return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.round_start = d.round_end = 1;
    d.p1.x = (lv_value_precise_t)x1;
    d.p1.y = (lv_value_precise_t)y1;
    d.p2.x = (lv_value_precise_t)x2;
    d.p2.y = (lv_value_precise_t)y2;
    lv_draw_line(layer, &d);
}

static void text(lv_layer_t *layer, const char *s, lv_color_t c, lv_text_align_t al,
                 int32_t x1, int32_t y1, int32_t x2)
{
    if (off_strip(layer, x1, y1, x2, y1 + 14))
        return;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = &ui_font_12;
    d.color = c;
    d.align = al;
    d.text = s;
    lv_area_t a = { x1, y1, x2, y1 + 14 };
    lv_draw_label(layer, &d, &a);
}

static void fill_r(lv_layer_t *layer, lv_color_t c, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t rad)
{
    if (off_strip(layer, x1, y1, x2, y2))
        return;
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = c;
    r.radius = rad;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(layer, &r, &a);
}

static void fill(lv_layer_t *layer, lv_color_t c, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    fill_r(layer, c, x1, y1, x2, y2, 0);
}

static void dot(lv_layer_t *layer, lv_color_t c, float x, float y)
{
    fill_r(layer, c, (int32_t)x - 2, (int32_t)y - 2, (int32_t)x + 2, (int32_t)y + 2, LV_RADIUS_CIRCLE);
}

typedef struct {
    float lo, hi, top, bot;   // values in the pen's units, pixel rows
} scale_t;

static float y_of(const scale_t *s, int32_t v)
{
    float r = ((float)v - s->lo) / (s->hi - s->lo);
    if (r < 0) r = 0;
    if (r > 1) r = 1;
    return s->bot - r * (s->bot - s->top);
}

// One pen through the points, win seconds from x0 to x1; gaps lift it.
static bool pen(lv_layer_t *layer, uint32_t win, int k, float x0, float x1, const scale_t *s,
                lv_color_t c, int32_t w, float *lx, float *ly)
{
    bool have = false, any = false;
    float px = 0, py = 0;
    for (int i = 0; i < pts_n; i++) {
        int32_t v = pts[i].v[k];
        if (v == TREND_NONE) {
            have = false;
            continue;
        }
        float x = x1 - (x1 - x0) * pts[i].age / (float)win, y = y_of(s, v);
        if (x < x0) x = x0;
        if (have)
            line(layer, c, w, px, py, x, y);
        px = x;
        py = y;
        have = any = true;
    }
    if (any) {
        *lx = px;
        *ly = py;
    }
    return any;
}

// The decades the pressures span, whole, at least min_dec of them, the top
// one 1000 mb at the most; false with no reading.
#define P_TOP 3   // 1000 mb
static bool p_decades(int k0, int k1, int min_dec, int *lo, int *hi)
{
    bool any = false;
    int32_t a = 0, b = 0;
    for (int i = 0; i < pts_n; i++)
        for (int k = k0; k <= k1; k++) {
            int32_t v = pts[i].v[k];
            if (v == TREND_NONE)
                continue;
            if (!any || v < a) a = v;
            if (!any || v > b) b = v;
            any = true;
        }
    if (!any) {
        *lo = -3;
        *hi = 3;
        return false;
    }
    *lo = (int)floorf((float)a / 1000.0f);
    *hi = (int)ceilf((float)b / 1000.0f);
    if (*hi > P_TOP) *hi = P_TOP;
    while (*hi - *lo < min_dec) {
        if (*lo > -6) (*lo)--;
        if (*hi - *lo < min_dec && *hi < P_TOP) (*hi)++;
        if (*lo <= -6 && *hi >= P_TOP) break;
    }
    return true;
}

/* --------------------------------------------------------------------------
 * The strip's sparkline: the sample space gauge, 5 min, log. The range is the lowest to the
 * highest point in the window (log10(mb) x 1000) with 8 % of the span
 * spare at each end; under 0.2 decade (a factor of 1.6) it is 0.2 decade
 * about the middle, so only a real change moves the line.
 * ------------------------------------------------------------------------ */
#define SPARK_WIN  300
#define SPARK_MIN  60
#define SPARK_N    61    // one per 5 s at 5 min
#define SPARK_SPAN 200   // the least range, log10 x 1000

static void spark_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    uint32_t win = trend_seconds();
    win = win < SPARK_MIN ? SPARK_MIN : win > SPARK_WIN ? SPARK_WIN : win;
    pts_build(win, SPARK_N);
    bool any = false;
    int32_t lo = 0, hi = 0;
    for (int i = 0; i < pts_n; i++) {
        int32_t v = pts[i].v[V_P1];
        if (v == TREND_NONE)
            continue;
        if (!any || v < lo) lo = v;
        if (!any || v > hi) hi = v;
        any = true;
    }
    if (!any)
        return;
    float l, h;
    if (hi - lo < SPARK_SPAN) {
        float m = ((float)lo + (float)hi) / 2.0f;
        l = m - SPARK_SPAN / 2;
        h = m + SPARK_SPAN / 2;
    } else {
        float pad = (float)(hi - lo) * 0.08f;
        l = (float)lo - pad;
        h = (float)hi + pad;
    }
    scale_t s = { l, h, (float)a.y1 + 2, (float)a.y2 - 2 };
    float lx, ly;
    if (pen(layer, win, V_P1, a.x1, a.x2 - 3, &s, UI_TEXT, 2, &lx, &ly))
        dot(layer, UI_TEXT, lx, ly);
}

static void spark_tap(lv_event_t *e)
{
    (void)e;
    ui_open(&ui_scr_trend);
}

lv_obj_t *ui_spark(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, bool valve)
{
    (void)valve;
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_ext_click_area(o, 4);
    lv_obj_add_event_cb(o, spark_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, spark_tap, LV_EVENT_CLICKED, NULL);
    return o;
}

/* --------------------------------------------------------------------------
 * Trend
 * ------------------------------------------------------------------------ */
static const uint32_t WINS[] = { 60, 120, 300, 600, 1800, 3600, 7200, 14400, 28800 };
static const char *const WIN_NAME[] = { "1 min", "2 min", "5 min", "10 min", "30 min", "1 hour",
                                        "2 hours", "4 hours", "8 hours" };
#define N_WIN ((int)(sizeof WINS / sizeof WINS[0]))
static int win_i = 3;   // 10 min; kept between visits

static struct {
    lv_obj_t *plot, *range, *up, *down;
    uint32_t seen;
    int win_seen;
} tr;

#define CARD_W 343
// Inside the card: captions and axis labels 12 px in from the left, as every
// card's caption; the plots X0..X1, 8 px clear of the widest label ("1000").
#define PAD 12
#define X0 48
#define X1 331
#define TREND_N ((X1 - X0) / 2 + 1)   // a point every 2 px

// Where the pump valve (k V_PUMP, pilot on half the slot or more) or the
// helium valve (V_HE, any opening) was open, from y0 to y1.
static void shade(lv_layer_t *layer, uint32_t win, int k, float x0, float x1, int32_t y0, int32_t y1, lv_color_t c)
{
    float px = 0;
    bool have = false;
    for (int i = 0; i < pts_n; i++) {
        float x = x1 - (x1 - x0) * pts[i].age / (float)win;
        if (x < x0) x = x0;
        int32_t v = pts[i].v[k];
        if (have && v != TREND_NONE && v >= (k == V_PUMP ? 50 : 1))
            fill(layer, c, (int32_t)lroundf(px), y0, (int32_t)lroundf(x), y1);
        px = x;
        have = true;
    }
}

// One gauge's plot, from row top to bot of the card: shading (the helium
// valve's only with he), the decades (a full line at the top and bottom
// one, a tick at the others), the pen.
static void plot(lv_layer_t *layer, const lv_area_t *a, uint32_t win, int k, int32_t top, int32_t bot,
                 const char *cap, bool he)
{
    int32_t x0 = a->x1 + X0, x1 = a->x1 + X1, y0 = a->y1 + top, y1 = a->y1 + bot;
    text(layer, cap, UI_TEXT, LV_TEXT_ALIGN_LEFT, a->x1 + PAD, y0 - 24, a->x1 + 130);
    shade(layer, win, V_PUMP, (float)x0, (float)x1, y0, y1, COL_PUMP);
    if (he)
        shade(layer, win, V_HE, (float)x0, (float)x1, y0, y1, COL_HE);
    int lo, hi;
    bool any = p_decades(k, k, 1, &lo, &hi);
    scale_t s = { (float)lo * 1000.0f, (float)hi * 1000.0f, (float)y0, (float)y1 };
    char buf[16];
    for (int d = lo; d <= hi; d++) {
        int32_t y = (int32_t)lroundf(y_of(&s, d * 1000));
        fill(layer, COL_GRID, x0, y, d == lo || d == hi ? x1 : x0 + 5, y);
        if (d != lo && d != hi)
            continue;
        gauge_decade(buf, sizeof buf, d);
        text(layer, buf, UI_MUTED, LV_TEXT_ALIGN_RIGHT, a->x1 + PAD, y - 7, x0 - 9);
    }
    float lx, ly;
    if (pen(layer, win, k, (float)x0, (float)x1, &s, COL_P1, 2, &lx, &ly))
        fill_r(layer, COL_P1, (int32_t)lx - 3, (int32_t)ly - 3, (int32_t)lx + 3, (int32_t)ly + 3, LV_RADIUS_CIRCLE);
    if (!any)
        text(layer, trend_seconds() ? "No reading" : "No samples yet", UI_IDLE, LV_TEXT_ALIGN_CENTER, x0,
             (y0 + y1) / 2 - 7, x1);
}

static void trend_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(tr.plot, &a);
    int wi = tr.win_seen >= 0 ? tr.win_seen : win_i;
    uint32_t win = WINS[wi];
    pts_build(win, TREND_N);
    // Each caption 8 px above its plot's top label, 8 px below the plot
    // above; 10 px clear of the card at the top and the bottom.
    plot(layer, &a, win, V_P1, 31, 71, "Sample space, mb", true);
    plot(layer, &a, win, V_P2, 105, 145, "Pump line, mb", false);
    // The key, in the top row right of the caption: what each shading is.
    text(layer, "Valve open:", UI_MUTED, LV_TEXT_ALIGN_RIGHT, a.x1 + 124, a.y1 + 7, a.x1 + 204);
    fill_r(layer, COL_PUMP, a.x1 + 210, a.y1 + 8, a.x1 + 221, a.y1 + 19, 2);
    text(layer, "Pump", UI_TEXT, LV_TEXT_ALIGN_LEFT, a.x1 + 225, a.y1 + 7, a.x1 + 268);
    fill_r(layer, COL_HE, a.x1 + 271, a.y1 + 8, a.x1 + 282, a.y1 + 19, 2);
    text(layer, "Helium", UI_TEXT, LV_TEXT_ALIGN_LEFT, a.x1 + 286, a.y1 + 7, a.x2 - PAD + 1);
}

static void trend_view(void);

static void range_cb(lv_event_t *e)
{
    int d = lv_event_get_user_data(e) ? 1 : -1;
    if (ui_btn_disabled(e))
        return;
    win_i += d;
    if (win_i < 0) win_i = 0;
    if (win_i > N_WIN - 1) win_i = N_WIN - 1;
    trend_view();
}

static void trend_build(lv_obj_t *scr)
{
    tr.plot = ui_card(scr, 10, 48, CARD_W, 160);
    lv_obj_add_event_cb(tr.plot, trend_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    tr.up = ui_btn(scr, 361, 48, 109, 48, UI_SECONDARY, "", range_cb, (void *)1);
    ui_btn_arrow(tr.up, true);
    tr.range = ui_info(scr, 361, 104, 109, 48, "Range");
    tr.down = ui_btn(scr, 361, 160, 109, 48, UI_SECONDARY, "", range_cb, NULL);
    ui_btn_arrow(tr.down, false);
    tr.seen = UINT32_MAX;
    tr.win_seen = -1;
}

// The plot is redrawn when a plotted point completes or the range changes,
// not at every sample.
static void trend_view(void)
{
    ui_set_text(tr.range, WIN_NAME[win_i]);
    ui_btn_enable(tr.up, win_i < N_WIN - 1);
    ui_btn_enable(tr.down, win_i > 0);
    uint32_t done = trend_seconds() / slot_s(WINS[win_i], TREND_N);
    if (done != tr.seen || win_i != tr.win_seen) {
        tr.seen = done;
        tr.win_seen = win_i;
        lv_obj_invalidate(tr.plot);
    }
}

static void trend_refresh(void)
{
    trend_view();
    ui_status_line();
}

bool ui_trend_decades(bool pump_line, int *lo, int *hi)
{
    pts_build(WINS[win_i], TREND_N);
    return p_decades(pump_line ? V_P2 : V_P1, pump_line ? V_P2 : V_P1, 1, lo, hi);
}

const ui_screen_t ui_scr_trend = { "Trend", trend_build, trend_refresh, NULL, NULL };
