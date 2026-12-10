#include <string.h>

#include "lvgl.h"
#include "io.h"
#include "gauges.h"
#include "outputs.h"
#include "seq.h"
#include "cfg.h"
#include "fixed.h"
#include "ui.h"
#include "ethlink.h"
#include "events.h"

/* --------------------------------------------------------------------------
 * Home, Mode and Menu.
 *
 * Home: the process drawing in one card, Mode, the IP tile and Menu on
 * the right, the status line under it. The IP tile has the address and
 * prefix the link uses ("192.168.1.101/24"); a tap opens System. The Mode
 * button has a dark tag under its name: "Purged" and a tick with Purged
 * set, a cross with it clear:
 *
 *   helium bottle - helium valve -----------+      cryostat   mb bar
 *                   pump valve (angle) -----+------ sample space
 *   pump ----------- gauge -----+
 *
 * Each line is a pipe with dark walls, its core filled with the gas in it
 * as the cryostat is: blue with helium, grey with gas not known to be
 * helium, as strong as the pressure on a log scale, empty (the card's
 * colour) at and below 1 mb and full at 1000 mb, in 16 steps; red where
 * its gauge has no reading. Whether a valve is open shows by its symbol.
 * The pipes:
 *   the bottle to the helium valve: a darker blue with the supply switch
 *     PSL-1 closed, empty with it open, red with it not read (the bottle
 *     itself is an outline, red with no supply);
 *   the sample side, one volume with both valves shut (the run from the
 *     helium valve to the junction and down, and the sample line from the
 *     pump valve through the junction into the cryostat): the cryostat's
 *     own colour, by the sample space gauge;
 *   the pump line, from the pump valve down and along to the pump: by the
 *     pump line gauge, blue while helium in the space goes out through the
 *     open pump valve, grey otherwise.
 * With no sample space reading the cryostat has no colour and the bar no
 * fill. The pump valve is filled dark when shown open, grey between its
 * switches, and outlined red with its switches not read; the helium
 * valve's opening reads "----" in red with its outputs not answering.
 * Helium is in the space from the helium valve opening with the supply
 * there until the pump valve has been shown open with the
 * sample space under 1 mb for 300 ms (seq_helium_in). Any other
 * gas at 1 mb or more is not known. The bar beside it is the sample
 * space pressure on a log scale, 1E-3 to 1000 mb between ticks as far in
 * from each end, with 1 mb at the middle and the running step's target
 * marked (step_target): Pump to while Purge or Low temp pumps, Fill to
 * while Purge fills, the setpoint all through Low temp; none in High temp. The
 * setpoint is set in Menu > Mode settings > Low temp and by SETPOINT on
 * the text port; Home shows it on the bar, the step line and the Mode
 * page.
 * ------------------------------------------------------------------------ */
#define DARK     UI_TEXT
#define LINE_OFF UI_PICK(0x8795A3, 0x6E7A86)
#define HE_FULL  UI_PICK(0x7FB2E0, 0x2F6EA3)   // the cryostat's blue at 1000 mb
#define HE_SRC   UI_PICK(0x2F6DAF, 0x4A8FD0)   // the helium supply's darker blue
#define GAS_FULL UI_PICK(0xAEB9C4, 0x546374)   // the cryostat's grey at 1000 mb
#define BOX_BG   UI_SHADE

// The drawing's places in the card.
#define LX 33    // pump and helium bottle centre x
#define HX 126   // helium valve and pump line gauge x
#define HY 38    // helium line y
#define SY 80    // pump valve and sample line y
#define PY 130   // pump line y
#define AX 206   // pump valve x
#define JX 247   // junction of the helium and sample lines
#define CX 284   // cryostat centre x
#define BX 319   // the pressure bar's left edge

const char *ui_mbar_text(char *buf, size_t n, int32_t v)
{
    return gauge_text(buf, n, (float)v / 1000.0f);
}

// "50 %", "24.5 %": a helium opening (0.1 %).
static const char *pct(char *b, size_t n, int16_t pm)
{
    if (pm % 10) lv_snprintf(b, n, "%d.%d %%", pm / 10, pm % 10);
    else         lv_snprintf(b, n, "%d %%", pm / 10);
    return b;
}

static struct {
    lv_obj_t *card, *he_lbl, *he_state, *xv_state, *p1, *p2, *tag, *ip;
    bool purged;           // the tag's mark: a tick, else a cross
    bool he_in;            // helium let in since the space was last pumped under 1 mb: the cryostat's blue
    uint8_t blue;          // the cryostat's colour, 0 (none) to 16 (full)
    uint32_t sig;          // what the drawing shows, to redraw on a change
    uint16_t sig2;         // and the pump line's and the valves' state
    int32_t lvl, sp;       // bar fill top and setpoint mark, card y; -1 none
    bool he_on, xv_on, he_red;
    bool he_sup;           // helium at the valve: the supply switch PSL-1 closed
    int8_t pl_step;        // the pump line's gas strength (gas_step), -1 with no reading
    bool pl_he;            // the pump line's gas helium: helium in the space and the pump valve open
    bool ss_none;          // no sample space reading: the sample side red
    bool xv_moving;        // the pump valve between its switches
    bool xv_unknown;       // its switches not read (DIGI I/O not answering)
    bool sup_unknown;      // PSL-1 not read (DIGI I/O not answering)
    uint8_t rtick;         // the 10 Hz count for the readings
} hm;

// Nothing of a shape is drawn outside the part being redrawn (screen
// coordinates): a shape off it costs nothing.
static bool d_off(const lv_layer_t *l, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    const lv_area_t *c = &l->_clip_area;
    return x2 < c->x1 || x1 > c->x2 || y2 < c->y1 || y1 > c->y2;
}

// The bar's y for a pressure, log10(mb) x 1000: 11 px a decade, 1 mb at
// y 68, so the 1000 mb tick (y 35) is as far under the bar's top (y 30) as
// the 0.001 mb tick (y 101) is over its bottom (y 106). About 0.0003 to
// 3000 mb in all.
static int32_t bar_y(int32_t log_milli)
{
    int32_t y = 68 - (log_milli * 11 + (log_milli < 0 ? -500 : 500)) / 1000;
    return y < 30 ? 30 : y > 107 ? 107 : y;
}

// A gas colour's strength for a gauge, as the cryostat's: 0 (1 mb and
// below) to 16 (1000 mb) on a log scale; -1 with no reading.
static int8_t gas_step(io_gauge_t g)
{
    if (!gauge_ok(g))
        return -1;
    int32_t lm = gauge_log_milli(gauge_mbar(g));
    lm = lm < 0 ? 0 : lm > 3000 ? 3000 : lm;
    return (int8_t)(lm * 16 / 3000);
}

// The gas colour for a strength (gas_step) and gas: helium blue, other gas
// grey, mixed with the card; the card's own colour (empty) at 0; red with
// no reading.
static lv_color_t gas_color(int8_t step, bool helium)
{
    if (step < 0)
        return UI_FAULT;
    return lv_color_mix(helium ? HE_FULL : GAS_FULL, UI_CARD, (uint8_t)(step * 255 / 16));
}

// A pipe: PIPE_W px wide, its walls dark (pass 0) and its core PIPE_CORE px
// of the gas colour (pass 1). Walls first for every piece, then the cores,
// so the pieces join without a seam.
#define PIPE_W    5
#define PIPE_CORE 3
static void d_pipe(lv_layer_t *l, const lv_area_t *a, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int pass,
                   lv_color_t core)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = pass == 0 ? DARK : core;
    d.width = pass == 0 ? PIPE_W : PIPE_CORE;
    d.round_start = d.round_end = 1;
    d.p1.x = a->x1 + x1; d.p1.y = a->y1 + y1;
    d.p2.x = a->x1 + x2; d.p2.y = a->y1 + y2;
    if (d_off(l, LV_MIN(d.p1.x, d.p2.x) - PIPE_W, LV_MIN(d.p1.y, d.p2.y) - PIPE_W, LV_MAX(d.p1.x, d.p2.x) + PIPE_W,
              LV_MAX(d.p1.y, d.p2.y) + PIPE_W))
        return;
    lv_draw_line(l, &d);
}

static void d_stroke_c(lv_layer_t *l, const lv_area_t *a, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t w,
                       lv_color_t c)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.round_start = d.round_end = 1;
    d.p1.x = a->x1 + x1; d.p1.y = a->y1 + y1;
    d.p2.x = a->x1 + x2; d.p2.y = a->y1 + y2;
    if (d_off(l, LV_MIN(d.p1.x, d.p2.x) - w, LV_MIN(d.p1.y, d.p2.y) - w, LV_MAX(d.p1.x, d.p2.x) + w, LV_MAX(d.p1.y, d.p2.y) + w))
        return;
    lv_draw_line(l, &d);
}

static void d_stroke(lv_layer_t *l, const lv_area_t *a, int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t w)
{
    d_stroke_c(l, a, x1, y1, x2, y2, w, DARK);
}

static void d_rect(lv_layer_t *l, const lv_area_t *a, int32_t x, int32_t y, int32_t w, int32_t h, int32_t r,
                   lv_color_t bg, int32_t bw, lv_color_t bc)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = bg;
    d.radius = r;
    d.border_width = bw;
    d.border_color = bc;
    lv_area_t b = { a->x1 + x, a->y1 + y, a->x1 + x + w - 1, a->y1 + y + h - 1 };
    if (d_off(l, b.x1, b.y1, b.x2, b.y2))
        return;
    lv_draw_rect(l, &d, &b);
}

static void d_circle(lv_layer_t *l, const lv_area_t *a, int32_t cx, int32_t cy, int32_t r, lv_color_t bg, int32_t bw)
{
    d_rect(l, a, cx - r, cy - r, 2 * r + 1, 2 * r + 1, LV_RADIUS_CIRCLE, bg, bw, DARK);
}

static void d_fill_tri(lv_layer_t *l, const lv_area_t *a, const int16_t p[6], lv_color_t c)
{
    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.color = c;
    for (int i = 0; i < 3; i++) {
        t.p[i].x = a->x1 + p[2 * i];
        t.p[i].y = a->y1 + p[2 * i + 1];
    }
    if (d_off(l, LV_MIN3(t.p[0].x, t.p[1].x, t.p[2].x) - 1, LV_MIN3(t.p[0].y, t.p[1].y, t.p[2].y) - 1,
              LV_MAX3(t.p[0].x, t.p[1].x, t.p[2].x) + 1, LV_MAX3(t.p[0].y, t.p[1].y, t.p[2].y) + 1))
        return;
    lv_draw_triangle(l, &t);
}

// A triangle with a 2 px outline, filled dark when its valve is open.
static void d_tri_c(lv_layer_t *l, const lv_area_t *a, const int16_t p[6], lv_color_t fill, lv_color_t edge)
{
    d_fill_tri(l, a, p, fill);
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        d_stroke_c(l, a, p[2 * i], p[2 * i + 1], p[2 * j], p[2 * j + 1], 2, edge);
    }
}

static void d_tri(lv_layer_t *l, const lv_area_t *a, const int16_t p[6], bool fill)
{
    d_tri_c(l, a, p, fill ? DARK : UI_CARD, DARK);
}

static void d_arc(lv_layer_t *l, const lv_area_t *a, int32_t cx, int32_t cy, int32_t r, int32_t w, int32_t from,
                  int32_t to, lv_color_t c)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = c;
    d.width = w;
    d.center.x = a->x1 + cx;
    d.center.y = a->y1 + cy;
    d.radius = (uint16_t)r;
    d.start_angle = from;
    d.end_angle = to;
    if (d_off(l, d.center.x - r - 1, d.center.y - r - 1, d.center.x + r + 1, d.center.y + r + 1))
        return;
    lv_draw_arc(l, &d);
}

static void proc_draw(lv_event_t *e)
{
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(hm.card, &a);
    const bool he = hm.he_on, xv = hm.xv_on;
    // The pump valve's name and state on a grey box.
    d_rect(l, &a, AX - 93, SY - 27, 117, 51, 6, BOX_BG, 0, DARK);
    // Pipes, each filled with the gas in it as the cryostat is. The helium
    // bottle to its valve: a darker blue with the supply switch closed, empty
    // with it open, red with it not read. The sample side (the helium valve
    // to the junction and down, the pump valve through the junction to the
    // cryostat): the cryostat's own colour, red with no sample space
    // reading. The pump line: by its gauge, blue with helium pumped out
    // through the open pump valve, grey otherwise, red with no reading.
    const lv_color_t bc_core = hm.sup_unknown ? UI_FAULT : hm.he_sup ? HE_SRC : UI_CARD;
    const lv_color_t ss_core = hm.ss_none ? UI_FAULT : gas_color((int8_t)hm.blue, hm.he_in);
    const lv_color_t pl_core = gas_color(hm.pl_step, hm.pl_he);
    for (int pass = 0; pass < 2; pass++) {
        d_pipe(l, &a, LX + 10, HY, HX - 12, HY, pass, bc_core);
        d_pipe(l, &a, HX + 12, HY, JX, HY, pass, ss_core);
        d_pipe(l, &a, JX, HY, JX, SY, pass, ss_core);
        d_pipe(l, &a, AX + 18, SY, CX - 14, SY, pass, ss_core);
        d_pipe(l, &a, AX, SY + 18, AX, PY, pass, pl_core);
        d_pipe(l, &a, AX, PY, LX + 16, PY, pass, pl_core);
    }
    // The cryostat: open at the top, blue with helium in it and grey with
    // gas that is not known to be helium, the sample stick down the
    // middle. One solid fill, its colour mixed with the card's.
    lv_color_t fill = lv_color_mix(hm.he_in ? HE_FULL : GAS_FULL, UI_CARD, (uint8_t)(hm.blue * 255 / 16));
    d_rect(l, &a, CX - 13, 20, 27, 86, 3, fill, 0, DARK);
    d_stroke(l, &a, CX - 14, 20, CX - 14, 102, 2);
    d_stroke(l, &a, CX + 14, 20, CX + 14, 102, 2);
    d_stroke(l, &a, CX - 10, 106, CX + 10, 106, 2);
    d_arc(l, &a, CX - 10, 102, 5, 2, 90, 180, DARK);
    d_arc(l, &a, CX + 10, 102, 5, 2, 0, 90, DARK);
    d_stroke(l, &a, CX, 14, CX, 90, 3);
    d_rect(l, &a, CX - 6, 90, 12, 12, 2, DARK, 0, DARK);
    // The sample space bar: the track, filled to the reading, a tick at
    // 0.001, 1 and 1000 mb, the setpoint in Low temp.
    d_rect(l, &a, BX, 30, 8, 77, 2, UI_TRACK, 0, DARK);
    if (hm.lvl >= 0)
        d_rect(l, &a, BX, hm.lvl, 8, 107 - hm.lvl, 2, UI_FILL, 0, DARK);
    for (int dec = -3; dec <= 3; dec += 3) {
        int32_t ty = bar_y(dec * 1000);
        d_rect(l, &a, BX, ty, 8, 1, 0, hm.lvl >= 0 && ty > hm.lvl ? UI_CARD : UI_TICK, 0, DARK);
    }
    if (hm.sp >= 0)
        d_rect(l, &a, BX - 2, hm.sp - 1, 12, 2, 0, UI_BLUE, 0, DARK);
    // The helium bottle: an outline, red with no supply.
    lv_color_t bc = hm.he_red ? UI_FAULT : DARK;
    d_rect(l, &a, LX - 10, HY - 17, 20, 34, 6, UI_CARD, 2, bc);
    d_rect(l, &a, LX - 5, HY - 22, 10, 5, 0, bc, 0, bc);
    // The helium valve: two triangles tip to tip, filled when open.
    static const int16_t hv1[6] = { HX - 12, HY - 9, HX - 12, HY + 9, HX, HY };
    static const int16_t hv2[6] = { HX + 12, HY - 9, HX + 12, HY + 9, HX, HY };
    d_tri(l, &a, hv1, he);
    d_tri(l, &a, hv2, he);
    // The pump valve: an angle valve with its actuator, filled when shown
    // open, grey between its switches, outlined red with them not read.
    static const int16_t av1[6] = { AX + 18, SY - 9, AX + 18, SY + 9, AX, SY };
    static const int16_t av2[6] = { AX - 9, SY + 18, AX + 9, SY + 18, AX, SY };
    const lv_color_t av_fill = hm.xv_unknown ? UI_CARD : xv ? DARK : hm.xv_moving ? LINE_OFF : UI_CARD;
    const lv_color_t av_edge = hm.xv_unknown ? UI_FAULT : DARK;
    d_tri_c(l, &a, av1, av_fill, av_edge);
    d_tri_c(l, &a, av2, av_fill, av_edge);
    d_stroke(l, &a, AX, SY, AX, SY - 12, 2);
    d_arc(l, &a, AX, SY - 12, 10, 10, 180, 360, UI_CARD);
    d_arc(l, &a, AX, SY - 12, 10, 2, 180, 360, DARK);
    d_stroke(l, &a, AX - 9, SY - 12, AX + 9, SY - 12, 2);
    // The pump line gauge and the pump. The gauge's stem stops at the
    // pipe's top wall.
    d_stroke(l, &a, HX, PY - 5, HX, PY - PIPE_W / 2, 2);
    d_circle(l, &a, HX, PY - 13, 8, UI_CARD, 2);
    d_stroke(l, &a, HX, PY - 13, HX + 4, PY - 17, 2);
    d_circle(l, &a, HX, PY - 13, 1, DARK, 0);
    d_circle(l, &a, LX, PY, 15, UI_CARD, 2);
    static const int16_t pump[6] = { LX + 8, PY - 8, LX + 8, PY + 8, LX - 9, PY };
    d_fill_tri(l, &a, pump, DARK);
}

// "1013 mb", "2.00E-2 mb", or "----" in red with no reading.
static void reading(lv_obj_t *l, io_gauge_t g)
{
    char b[24];
    if (gauge_ok(g)) {
        gauge_text(b, sizeof b, gauge_mbar(g));
        lv_strlcpy(b + strlen(b), " mb", sizeof b - strlen(b));
        ui_set_text(l, b);
        ui_set_color(l, UI_TEXT);
    } else {
        ui_set_text(l, "----");
        ui_set_color(l, UI_FAULT);
    }
}

/* Mode, Menu ------------------------------------------------------------- */
static void mode_event(lv_event_t *e)
{
    (void)e;
    ui_open(&ui_scr_mode);
}

static void menu_event(lv_event_t *e)
{
    (void)e;
    ui_open(&ui_scr_menu);
}

void ui_reset_fault_event(lv_event_t *e)
{
    (void)e;
    char t[96];
    if (ui_reset_faults(t, sizeof t))
        ui_msg(t);
}

/* Reset fault, and what came of it: false when every fault was reset, else
 * the text: "F-3 not reset: cause still present". */
bool ui_reset_faults(char *t, size_t n)
{
    char left[40];
    seq_reset(left, sizeof left);
    if (!left[0])
        return false;
    lv_snprintf(t, n, "%s not reset: cause still present", left);
    return true;
}

// The Mode button's tag: a white tick or cross after "Purged".
#define TAG_W 78
#define TAG_X 8    // "Purged" in the tag
static void tag_draw(lv_event_t *e)
{
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_white();
    d.width = 2;
    const int32_t x = a.x1 + TAG_X + 55, y = a.y1 + 8;
    if (hm.purged) {
        d.p1.x = x - 5;
        d.p1.y = y;
        d.p2.x = x - 2;
        d.p2.y = y + 4;
        lv_draw_line(l, &d);
        d.p1 = d.p2;
        d.p2.x = x + 5;
        d.p2.y = y - 5;
        lv_draw_line(l, &d);
    } else {
        d.p1.x = x - 4;
        d.p1.y = y - 4;
        d.p2.x = x + 4;
        d.p2.y = y + 4;
        lv_draw_line(l, &d);
        d.p1.y = y + 4;
        d.p2.y = y - 4;
        lv_draw_line(l, &d);
    }
}

// IP tile: a grey "IP address" over the address and prefix the link uses,
// 192.168.1.101/24, from start-up (a new one waits for a restart), 12 px. A
// tap opens System.
static void ip_event(lv_event_t *e)
{
    (void)e;
    ui_open(&ui_scr_namenet);
}

static void ip_make(lv_obj_t *scr, int32_t y)
{
    lv_obj_t *b = ui_btn(scr, 361, y, 109, 48, UI_SECONDARY, "", ip_event, NULL);
    ui_label(b, 1, 8, 107, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_CENTER, "IP address");
    hm.ip = ui_label(b, 1, 25, 107, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_CENTER, "");
    // As wide as its text and centred on the tile, so 192.168.100.200/24
    // (a pixel wider than the tile's inside) runs to the edges, not wraps.
    lv_obj_set_width(hm.ip, LV_SIZE_CONTENT);
    lv_obj_align(hm.ip, LV_ALIGN_TOP_MID, 0, 25);
}

// Prefix length of a dotted mask: 255.255.255.0 is 24.
static int ip_prefix(const char *m)
{
    int n = 0;
    for (int o = 0; o < 4 && m; o++) {
        int v = 0;
        while (*m >= '0' && *m <= '9')
            v = v * 10 + (*m++ - '0');
        for (int b = 7; b >= 0; b--)
            n += (v >> b) & 1;
        m = *m == '.' ? m + 1 : NULL;
    }
    return n;
}

/* Build and refresh ------------------------------------------------------ */
static void home_build(lv_obj_t *scr)
{
    memset(&hm, 0, sizeof hm);
    hm.sig = UINT32_MAX;
    hm.card = ui_card(scr, 10, 48, 343, 160);
    lv_obj_add_event_cb(hm.card, proc_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_t *c = hm.card;
    hm.he_lbl = ui_label(c, LX - 24, HY + 20, 48, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_CENTER, "Helium");
    hm.he_state = ui_label(c, HX - 35, HY - 30, 70, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_CENTER, "");
    ui_label(c, AX - 116, SY - 19, 100, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_RIGHT, "Pump valve");
    hm.xv_state = ui_label(c, AX - 116, SY - 4, 100, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    ui_label(c, 220, 119, 120, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_CENTER, "Sample space");
    hm.p1 = ui_label(c, 216, 135, 126, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_CENTER, "");
    ui_label(c, LX - 24, PY - 35, 48, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_CENTER, "Pump");
    hm.p2 = ui_label(c, HX - 63, PY + 5, 126, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_CENTER, "");
    ui_label(c, 303, 10, 40, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_CENTER, "mb");
    // Mode, its name over a dark tag: "Purged" and a tick or a cross; an
    // arrow on its right.
    lv_obj_t *mb = ui_btn(scr, 361, 48, 109, 48, UI_PRIMARY, "Mode", mode_event, NULL);
    lv_obj_align(lv_obj_get_child(mb, 0), LV_ALIGN_TOP_MID, -9, 5);
    // A raised edge, as the other buttons, and the arrow of a page to open.
    lv_obj_set_style_border_side(mb, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(mb, 4, 0);
    lv_obj_set_style_border_color(mb, UI_PICK(0x1E3A4F, 0x173A57), 0);
    lv_obj_set_style_border_width(mb, 0, LV_STATE_PRESSED);
    lv_obj_set_style_text_color(ui_chev(mb), lv_color_white(), 0);
    hm.tag = lv_obj_create(mb);
    lv_obj_remove_style_all(hm.tag);
    lv_obj_set_size(hm.tag, TAG_W, 17);
    lv_obj_align(hm.tag, LV_ALIGN_TOP_MID, -9, 24);
    lv_obj_set_style_radius(hm.tag, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(hm.tag, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(hm.tag, LV_OPA_30, 0);
    lv_obj_remove_flag(hm.tag, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(hm.tag, tag_draw, LV_EVENT_DRAW_MAIN_END, NULL);
    ui_label(hm.tag, TAG_X, 1, 46, &ui_font_12, lv_color_white(), LV_TEXT_ALIGN_LEFT, "Purged");
    ip_make(scr, 104);
    ui_btn(scr, 361, 160, 109, 48, UI_NAV, LV_SYMBOL_BARS "  Menu", menu_event, NULL);
}

static int32_t step_target(void);

static void home_refresh(void)
{
    const io_state_t *io = io_state();
    char b[16];
    int16_t h = out_helium_shown();   // a Low temp pulse stays on long enough to be seen
    // The pump valve as the screens show it (out_pump_shown): Open, Shut,
    // Moving (from the command until its switch shows it there), Fault
    // (both switches); as commanded with Disable valve switches On.
    static const char *const pw[4] = { "Moving", "Open", "Shut", "Fault" };
    int r = out_pump_shown();
    ui_set_text(hm.xv_state, io->dio_ok ? pw[r] : "----");
    ui_set_color(hm.xv_state, r == 3 || !io->dio_ok ? UI_FAULT : UI_TEXT);
    ui_set_text(hm.he_state, !io->aio_ok ? "----" : h ? pct(b, sizeof b, h) : "Shut");
    ui_set_color(hm.he_state, io->aio_ok ? UI_TEXT : UI_FAULT);
    reading(hm.p1, IO_PT1);
    reading(hm.p2, IO_PT2);
    if (hm.purged != cfg_purged()) {
        hm.purged = cfg_purged();
        lv_obj_invalidate(hm.tag);
    }
    char ip[16], mask[16], t[24];
    ethlink_boot_addr(ip, mask);
    lv_snprintf(t, sizeof t, "%s/%d", ip, ip_prefix(mask));
    ui_set_text(hm.ip, t);
    // The helium bottle and its name red with no supply (PSL-1 open).
    bool he_red = !io->dio_ok || !io->psl;
    ui_set_color(hm.he_lbl, he_red ? UI_FAULT : UI_MUTED);
    // Helium in the space (the controller keeps it): let in by the helium
    // valve, out by a pump-down under 1 mb. The cryostat's colour only.
    hm.he_in = seq_helium_in();
    // The colour: log10(mb) x 1000 from 0 (1 mb) to 3000 (1000 mb), 16
    // steps, blue for helium and grey for any other gas.
    int32_t lm = gauge_ok(IO_PT1) ? gauge_log_milli(gauge_mbar(IO_PT1)) : 0;
    lm = lm < 0 ? 0 : lm > 3000 ? 3000 : lm;
    hm.blue = (uint8_t)(lm * 16 / 3000);
    hm.he_on = h > 0;
    hm.xv_on = io->dio_ok && r == 1;
    hm.he_red = he_red;
    hm.he_sup = io->dio_ok && io->psl;
    // The pump line by its gauge, helium only while helium in the space
    // goes out through the open pump valve. No reading or a valve's
    // switches not read: red.
    hm.pl_step = gas_step(IO_PT2);
    hm.pl_he = hm.he_in && hm.xv_on;
    hm.ss_none = !gauge_ok(IO_PT1);
    hm.xv_moving = io->dio_ok && r == OUT_POS_MOVING;
    hm.xv_unknown = hm.sup_unknown = !io->dio_ok;
    hm.lvl = gauge_ok(IO_PT1) ? bar_y(gauge_log_milli(gauge_mbar(IO_PT1))) : -1;
    const int32_t to = step_target();
    hm.sp = to >= 0 ? bar_y(gauge_log_milli((float)to / 1000.0f)) : -1;
    uint32_t sig = (uint32_t)hm.he_on | (uint32_t)hm.xv_on << 1 | (uint32_t)hm.he_in << 2 | (uint32_t)hm.he_red << 3 |
                   (uint32_t)(hm.lvl + 1) << 4 | (uint32_t)(hm.sp + 1) << 12 | (uint32_t)hm.blue << 20 |
                   (uint32_t)hm.he_sup << 25 | (uint32_t)hm.ss_none << 26;
    const uint16_t sig2 = (uint16_t)((hm.pl_step + 1) | hm.pl_he << 6 | hm.xv_moving << 7 | hm.xv_unknown << 8);
    if (sig != hm.sig || sig2 != hm.sig2) {
        hm.sig = sig;
        hm.sig2 = sig2;
        lv_obj_invalidate(hm.card);
    }
    ui_status_line();
}

// Ten times a second: the two readings at every third call (each gauge is
// read every 100 ms; faster, the last figure flickers).
static void home_fast(void)
{
    if (++hm.rtick >= 3) {
        hm.rtick = 0;
        reading(hm.p1, IO_PT1);
        reading(hm.p2, IO_PT2);
    }
}

/* The status line ---------------------------------------------------------- */
// The step text ends in this word: "pump", "fill", "hold".
static bool step_is(const char *step, const char *word)
{
    size_t n = strlen(step), w = strlen(word);
    return n >= w && strcmp(step + n - w, word) == 0;
}

const char *ui_step_icon(void)
{
    char t[40];
    seq_mode_t m = seq_mode();
    seq_step_text(t, sizeof t, false);
    if (m == SEQ_IDLE)
        return UI_ICON_PAUSE;
    if (m == SEQ_MANUAL)
        return UI_ICON_VALVE;
    if (step_is(t, "pump"))
        return UI_ICON_PUMP;
    if (step_is(t, "fill"))
        return UI_ICON_FILL;
    if (m == SEQ_SAMPLE)
        return UI_ICON_SAMPLE;
    if (step_is(t, "hold"))
        return UI_ICON_HOLD;
    return UI_ICON_PAUSE;   // shut: both valves shut between steps
}

// The running step's target (0.001 mb), -1 for none: Pump to while Purge
// or Low temp pumps, Fill to while Purge fills, the setpoint all through
// Low temp. High temp has none: it pumps until the mode ends.
static int32_t step_target(void)
{
    char t[40];
    seq_mode_t m = seq_mode();
    if (m != SEQ_PURGE && m != SEQ_LOW)
        return -1;
    seq_step_text(t, sizeof t, false);
    if (step_is(t, "pump"))
        return cfg_get(CFG_PUMP_TO);
    if (m == SEQ_PURGE)
        return step_is(t, "fill") ? cfg_get(CFG_PU_FILL_TO) : -1;
    return cfg_get(CFG_LT_SP);
}

// "Purge 1/3 pump, to 0.020 mb": the step and the level it goes to;
// "Sample change flow, helium 50 %": the step and its opening.
static const char *step_line(char *t, size_t n)
{
    char a[16];
    seq_mode_t m = seq_mode();
    seq_step_text(t, n, false);
    int32_t to = -1;
    if (step_is(t, "pump") && m != SEQ_HIGH)
        to = cfg_get(CFG_PUMP_TO);
    else if (step_is(t, "fill"))
        to = cfg_get(m == SEQ_PURGE ? CFG_PU_FILL_TO : CFG_LT_SP);
    else if (step_is(t, "flow")) {
        size_t l = strlen(t);
        lv_snprintf(t + l, n - l, ", helium %s", pct(a, sizeof a, (int16_t)cfg_get(CFG_SC_OPEN)));
    }
    if (to >= 0) {
        size_t l = strlen(t);
        lv_snprintf(t + l, n - l, ", to %s mb", ui_mbar_text(a, sizeof a, to));
    }
    return t;
}

// Status line for Home and the operator screens; the frame puts faults
// (with Reset fault) and messages over it.
void ui_status_line(void)
{
    char t[96], a[16];
    const char *why;
    seq_mode_t m = seq_mode();
    if (m == SEQ_MANUAL) {
        int16_t h = out_helium_cmd();
        if (out_pilot())
            lv_strlcpy(t, "Manual. Pump valve open: helium locked out", sizeof t);
        else if (h)
            lv_snprintf(t, sizeof t, "Manual. Helium %s: pump valve locked out", pct(a, sizeof a, h));
        else
            lv_strlcpy(t, "Manual. Both valves shut", sizeof t);
        ui_strip_set(UI_STRIP_INFO, UI_ICON_MODE, t);
    } else if (m != SEQ_IDLE) {
        ui_strip_set(UI_STRIP_INFO, UI_ICON_MODE, step_line(t, sizeof t));
    } else if (seq_start_why(SEQ_PURGE, &why) && strcmp(why, "Reset the fault first") != 0) {
        // In Idle, what would refuse a start: no latch.
        if (strcmp(why, "No helium supply") == 0)
            lv_strlcpy(t, "No helium supply: PSL-1 open. Starts refused", sizeof t);
        else if (strcmp(why, "Pump not ready") == 0)
            lv_snprintf(t, sizeof t, "Pump not ready: pump line %s mb", gauge_text(a, sizeof a, gauge_mbar(IO_PT2)));
        else
            lv_snprintf(t, sizeof t, "%s. Starts refused", why);
        ui_strip_set(UI_STRIP_CAUTION, NULL, t);
    } else {
        ui_strip_set(UI_STRIP_INFO, UI_ICON_MODE, seq_valve_shutting() ? "Idle. Pump valve shutting" : "Idle. Both valves shut");
    }
}

const ui_screen_t ui_scr_home = { "Home", home_build, home_refresh, home_fast, NULL };

/* --------------------------------------------------------------------------
 * Mode: the four modes as tiles in the order of the work, left to right in
 * three steps with a chevron between them: Sample change, Purge, then Low
 * temp over High temp (Purge goes on into Low temp; STOP, then High temp). The
 * three steps are columns of one width. The first two are tall tiles, the
 * third step's two share its column. Each tile has its icon, its name and
 * what it does, a bar and the icon in the mode's colour (the header's
 * while it runs). The Sample change tile has its flow (the helium valve's
 * opening) in a box and the Purge tile its cycles: a press on a box opens
 * the keypad, whose Set saves that setting at once; the cycles not while
 * Purge runs, the flow at any time (a new opening is in use at once).
 * The running one is outlined (and says "Running", but for Sample change,
 * whose name and box fill its tile); Low temp and High temp are
 * greyed until the space is purged ("Purge first"). A tap on a greyed tile
 * says why, on the running one that STOP ends it. From Idle a tile starts
 * its mode (Sample change asks first when it clears Purged); while a mode
 * runs a tile asks, then changes to its mode in place of the running one,
 * which ends in the safe state first (seq_change). A start or change goes
 * back to Home.
 * ------------------------------------------------------------------------ */
typedef struct {
    seq_mode_t m;
    const char *name, *icon;
} mode_tile_t;

#define TILES 4
static const mode_tile_t tiles[TILES] = {
    { SEQ_SAMPLE, "Sample change", UI_ICON_SAMPLE },
    { SEQ_PURGE, "Purge", UI_ICON_PURGE },
    { SEQ_LOW, "Low temp", UI_ICON_LOW },
    { SEQ_HIGH, "High temp", UI_ICON_HIGH },
};

// The tiles' places: three columns of one width from 10 to 470, TILE_GAP
// between them, the chevrons' room; 8 px between the third column's two.
#define TILE_W   142
#define TILE_GAP 17
#define TILE_X2  (10 + TILE_W + TILE_GAP)
#define TILE_X3  (TILE_X2 + TILE_W + TILE_GAP)
static const struct {
    int16_t x, y, w, h;
} tile_at[TILES] = {
    { 10, 48, TILE_W, 160 },
    { TILE_X2, 48, TILE_W, 160 },
    { TILE_X3, 48, TILE_W, 76 },
    { TILE_X3, 132, TILE_W, 76 },
};
#define TILE_PAD    12   // a tile's inner padding
#define TILE_TEXT_X 17   // a tile's lettering, level with its icon's left edge
#define TILE_ICON   26   // a tall tile's icon
#define TILE_ICON_S 22   // a short tile's icon, its name beside it
#define TILE_NAME_X 42   // a short tile's name
#define CYC_H       40   // the tiles' boxes: the Purge tile's cycles
#define CYC_W       56

#define GREY_TX UI_PICK(0x8A949E, 0x56626D)

static struct {
    lv_obj_t *b[TILES], *bar[TILES], *icon[TILES], *name[TILES], *sub[TILES];
    int state[TILES];
    lv_obj_t *cycles, *cyc_chev;   // the number in the Purge tile's box and its chevron
    lv_obj_t *flow;                // the opening in the Sample change tile's box
    int32_t cyc, flow_pm;
    bool cyc_on;   // the box is live: Purge is not running
} mp;

static void start(seq_mode_t m)
{
    const char *why;
    if (seq_start(m, "screen", &why)) {
        ui_tell(why);
        return;
    }
    ui_home();
}

static void sample_go(void) { start(SEQ_SAMPLE); }

// The mode the change question is about.
static seq_mode_t change_to;

static void change_go(void)
{
    const char *why;
    if (seq_change(change_to, "screen", &why)) {
        ui_tell(why);
        return;
    }
    ui_home();
}

// Why a start is refused, in full.
static void refused(int err)
{
    char t[120], a[16], b[16];
    switch (err) {
    case SEQ_ERR_PUMP:
        lv_snprintf(t, sizeof t, "Pump not ready. The pump line is %s mb, ready at or below %s mb.",
                    gauge_text(a, sizeof a, gauge_mbar(IO_PT2)), ui_mbar_text(b, sizeof b, cfg_get(CFG_CK_READY)));
        break;
    case SEQ_ERR_HELIUM:
        lv_strlcpy(t, "No helium supply. The supply switch PSL-1 is open.", sizeof t);
        break;
    case SEQ_ERR_VALVE:
        lv_strlcpy(t, "Pump valve not shown shut. Check its switches on Valves control (Open / shut switch), or disable them on Pump settings.",
                   sizeof t);
        break;
    case SEQ_ERR_PRESS:
        lv_strlcpy(t, "No valid pressure. A gauge has no reading.", sizeof t);
        break;
    case SEQ_ERR_FAULT:
        lv_strlcpy(t, "Reset the fault first.", sizeof t);
        break;
    case SEQ_ERR_PURGE:
        lv_strlcpy(t, "Purge first. Low temp and High temp start from a purged sample space.", sizeof t);
        break;
    default:
        lv_strlcpy(t, "Go to Idle first. STOP ends the mode.", sizeof t);
        break;
    }
    ui_tell(t);
}

static void tile_event(lv_event_t *e)
{
    const mode_tile_t *t = lv_event_get_user_data(e);
    const char *why;
    seq_mode_t run = seq_mode();
    char q[96];
    if (t->m == run) {
        lv_snprintf(q, sizeof q, "%s is running. STOP ends it.", seq_mode_name(run));
        ui_tell(q);
        return;
    }
    int err = run == SEQ_IDLE ? seq_start_why(t->m, &why) : seq_change_why(t->m, &why);
    if (err) {
        refused(err);
        return;
    }
    if (run != SEQ_IDLE) {
        static char ask[96];
        change_to = t->m;
        lv_snprintf(ask, sizeof ask, "Change to %s?\n%s ends first.%s", seq_mode_name(t->m), seq_mode_name(run),
                     t->m == SEQ_SAMPLE && cfg_purged() ? " Purge will be cleared." : "");
        ui_ask(ask, "Cancel", NULL, "Change", change_go);
    } else if (t->m == SEQ_SAMPLE && cfg_purged()) {   // asks only when it clears Purged
        ui_ask("Start Sample change?\nPurge will be cleared.", "Cancel", NULL, "Start", sample_go);
    } else {
        start(t->m);
    }
}

// The Purge tile's cycles box: the keypad, its Set saving the setting at
// once, the other settings as last saved. Greyed while Purge runs; a Set
// then is refused.
static bool cycles_set(int32_t n, const char **why)
{
    if (seq_mode() == SEQ_PURGE) {
        *why = "Purge is running";
        return false;
    }
    int32_t saved;
    if (n == cfg_get(CFG_PU_CYCLES) && cfg_value(CFG_FROM_BASE, CFG_PU_CYCLES, &saved) && saved == n)
        return true;   // in use and saved already
    if (!cfg_set_cycles(n, why))
        return false;
    events_add("CFG", "Purge cycles set to %ld (screen), saved", (long)n);
    return true;
}

static void cycles_event(lv_event_t *e)
{
    (void)e;
    int32_t lo, hi;
    if (seq_mode() == SEQ_PURGE)   // greyed
        return;
    static char now[8];
    cfg_range(CFG_PU_CYCLES, &lo, &hi);
    lv_snprintf(now, sizeof now, "%ld", (long)cfg_get(CFG_PU_CYCLES));
    ui_kp_t k = { .title = "Purge cycles", .dec = 0, .min = lo, .max = hi, .side_label = { "In use" },
                  .side_text = { now }, .on_set = cycles_set };
    ui_keypad_ex(&k);
}

// The Sample change tile's flow box: the keypad, its Set saving the
// opening at once, the other settings as last saved. In use at once, also
// while Sample change runs.
static bool flow_set(int32_t pm, const char **why)
{
    int32_t saved;
    char a[16];
    if (pm == cfg_get(CFG_SC_OPEN) && cfg_value(CFG_FROM_BASE, CFG_SC_OPEN, &saved) && saved == pm)
        return true;   // in use and saved already
    if (!cfg_set_sc_open(pm, why))
        return false;
    events_add("CFG", "Sample change opening set to %s (screen), saved", pct(a, sizeof a, (int16_t)pm));
    return true;
}

static void flow_event(lv_event_t *e)
{
    (void)e;
    int32_t lo, hi;
    static char now[16];
    cfg_range(CFG_SC_OPEN, &lo, &hi);
    pct(now, sizeof now, (int16_t)cfg_get(CFG_SC_OPEN));
    ui_kp_t k = { .title = "Sample change flow, %", .dec = 1, .min = lo, .max = hi, .side_label = { "In use" },
                  .side_text = { now }, .on_set = flow_set };
    ui_keypad_ex(&k);
}

// A tile's bottom row: its caption, then a shaded box bw wide at the right
// with the value right-aligned before a chevron 11 px from the box's edge;
// a press on the box runs cb. The value's label.
static lv_obj_t *tile_box(lv_obj_t *b, int32_t h, int32_t tw, const char *cap, int32_t bw, lv_event_cb_t cb,
                          lv_obj_t **chev)
{
    int32_t y = h - TILE_PAD - CYC_H;
    ui_label(b, TILE_TEXT_X, y + (CYC_H - 17) / 2, tw - bw, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, cap);
    lv_obj_t *box = lv_obj_create(b);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(box, TILE_TEXT_X + tw - bw, y);
    lv_obj_set_size(box, bw, CYC_H);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(box, UI_SHADE, 0);
    lv_obj_set_style_radius(box, 4, 0);
    lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *v = ui_label(box, 4, (CYC_H - 17) / 2, bw - 4 - 25, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    lv_obj_t *c = ui_chev(box);
    if (chev)
        *chev = c;
    return v;
}

// The Sample change tile's bottom row: one shaded box the tile's width, its
// caption over its value (as the Pump page's boxes), a chevron 11 px from
// its edge; a press runs cb. "Sample change" takes two lines over it and
// "Flow" beside a box wide enough for "99.9 %" does not fit. The value's
// label.
static lv_obj_t *tile_box_wide(lv_obj_t *b, int32_t h, int32_t tw, const char *cap, lv_event_cb_t cb)
{
    lv_obj_t *box = lv_obj_create(b);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(box, TILE_TEXT_X, h - TILE_PAD - CYC_H);
    lv_obj_set_size(box, tw, CYC_H);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(box, UI_SHADE, 0);
    lv_obj_set_style_radius(box, 4, 0);
    lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, NULL);
    ui_label(box, 9, 2, tw - 30, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, cap);
    lv_obj_t *v = ui_label(box, 9, 18, tw - 34, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
    ui_chev(box);
    return v;
}

// The chevron between two steps, centred in the gap, in a box of its own
// the height of the tiles.
static void step_chevron(lv_obj_t *scr, int32_t gap_x)
{
    lv_obj_t *g = ui_box(scr);
    lv_obj_set_pos(g, gap_x, 48);
    lv_obj_set_size(g, TILE_GAP, 160);
    lv_obj_t *c = lv_label_create(g);
    lv_obj_set_style_text_font(c, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(c, UI_CHEV, 0);
    lv_label_set_text(c, LV_SYMBOL_RIGHT);
    lv_obj_center(c);
}

static void mode_build(lv_obj_t *scr)
{
    memset(&mp, 0, sizeof mp);
    for (int i = 0; i < TILES; i++) {
        int32_t w = tile_at[i].w, h = tile_at[i].h;
        bool tall = h > 76;
        lv_obj_t *b = mp.b[i] = ui_btn(scr, tile_at[i].x, tile_at[i].y, w, h, UI_SECONDARY, "", tile_event,
                                       (void *)&tiles[i]);
        // The mode's colour: a 6 px bar on the tile's left edge, under the
        // press (not clickable itself).
        lv_obj_t *bar = mp.bar[i] = lv_obj_create(b);
        lv_obj_remove_style_all(bar);
        lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(bar, 0, 6);
        lv_obj_set_size(bar, 6, h - 12);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        mp.icon[i] = ui_icon(b, 14, 14, tall ? TILE_ICON : TILE_ICON_S, tiles[i].icon, UI_TEXT);
        // The name: under the icon on up to two lines in a tall tile,
        // beside the icon on its centre line in a short one.
        int32_t tw = w - TILE_TEXT_X - TILE_PAD;
        if (tall) {
            mp.name[i] = ui_label(b, TILE_TEXT_X, 56, tw, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, tiles[i].name);
            lv_label_set_long_mode(mp.name[i], LV_LABEL_LONG_WRAP);
        } else {
            mp.name[i] = ui_label(b, TILE_NAME_X, 14 + (TILE_ICON_S - 17) / 2, w - TILE_NAME_X - TILE_PAD, &ui_font_16,
                                  UI_TEXT, LV_TEXT_ALIGN_LEFT, tiles[i].name);
        }
        // What it does, along the bottom.
        mp.sub[i] = ui_label(b, TILE_TEXT_X, 0, tw, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, "");
        lv_label_set_long_mode(mp.sub[i], LV_LABEL_LONG_WRAP);
        lv_obj_align(mp.sub[i], LV_ALIGN_BOTTOM_LEFT, TILE_TEXT_X, -TILE_PAD - 1);
        if (tiles[i].m == SEQ_PURGE) {
            // The bottom row: "Cycles" and its box; what the tile does
            // ("Running") over it.
            lv_obj_align(mp.sub[i], LV_ALIGN_BOTTOM_LEFT, TILE_TEXT_X, -TILE_PAD - CYC_H - 5);
            mp.cycles = tile_box(b, h, tw, "Cycles", CYC_W, cycles_event, &mp.cyc_chev);
            mp.cyc = -1;
        } else if (tiles[i].m == SEQ_SAMPLE) {
            // The bottom row: the flow's box. The name takes two lines
            // over it: no room for what the tile does; the outline says it
            // runs.
            ui_show(mp.sub[i], false);
            mp.flow = tile_box_wide(b, h, tw, "Flow, %", flow_event);
            mp.flow_pm = -1;
        }
        mp.state[i] = -1;
    }
    step_chevron(scr, 10 + TILE_W);
    step_chevron(scr, TILE_X2 + TILE_W);
}

static void mode_refresh(void)
{
    seq_mode_t run = seq_mode();
    char t[40], a[16];
    for (int i = 0; i < TILES; i++) {
        seq_mode_t m = tiles[i].m;
        bool running = run == m;
        bool purge_first = (m == SEQ_LOW || m == SEQ_HIGH) && !cfg_purged();
        int st = running ? 2 : purge_first ? 1 : 0;
        if (running && m != SEQ_SAMPLE)
            lv_strlcpy(t, "Running", sizeof t);
        else if (purge_first)
            lv_strlcpy(t, "Purge first", sizeof t);
        else if (m == SEQ_SAMPLE || m == SEQ_PURGE)
            t[0] = '\0';
        else if (m == SEQ_LOW)
            lv_snprintf(t, sizeof t, "Hold %s mb", ui_mbar_text(a, sizeof a, cfg_get(CFG_LT_SP)));
        else
            lv_strlcpy(t, "Pump non-stop", sizeof t);
        ui_set_text(mp.sub[i], t);
        if (st == mp.state[i])
            continue;
        mp.state[i] = st;
        lv_obj_t *b = mp.b[i];
        // Greyed as a disabled button, its bar grey; the running one greyed
        // with an outline in the mode's colour and dark lettering. The bar
        // and the icon in the mode's colour otherwise.
        ui_btn_enable(b, st != 1);
        if (st == 2) {
            lv_obj_set_style_bg_color(b, UI_DIS_BG, 0);
            lv_obj_set_style_border_side(b, LV_BORDER_SIDE_FULL, 0);
            lv_obj_set_style_border_width(b, 2, 0);
            lv_obj_set_style_border_color(b, ui_mode_ink(m), 0);
            lv_obj_set_style_pad_all(b, -2, 0);   // children keep their place
        } else {
            lv_obj_remove_local_style_prop(b, LV_STYLE_BG_COLOR, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_BORDER_SIDE, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_BORDER_WIDTH, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_BORDER_COLOR, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_PAD_TOP, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_PAD_BOTTOM, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_PAD_LEFT, 0);
            lv_obj_remove_local_style_prop(b, LV_STYLE_PAD_RIGHT, 0);
        }
        lv_color_t c = st == 1 ? GREY_TX : UI_TEXT;
        ui_set_color(mp.name[i], c);
        ui_set_color(mp.sub[i], st == 1 ? GREY_TX : UI_MUTED);
        lv_obj_set_style_bg_color(mp.bar[i], st == 1 ? UI_TICK : ui_mode_ink(m), 0);
        lv_obj_set_style_text_color(mp.icon[i], st == 1 ? UI_DIS_TX : ui_mode_ink(m), 0);
        lv_obj_invalidate(mp.icon[i]);
    }
    // The cycles in their box; greyed, without the chevron, while Purge
    // runs.
    int32_t n = cfg_get(CFG_PU_CYCLES);
    bool on = run != SEQ_PURGE;
    if (n != mp.cyc || on != mp.cyc_on) {
        mp.cyc = n;
        mp.cyc_on = on;
        lv_snprintf(t, sizeof t, "%ld", (long)n);
        ui_set_text(mp.cycles, t);
        ui_set_color(mp.cycles, on ? UI_TEXT : GREY_TX);
        ui_show(mp.cyc_chev, on);
    }
    // The flow in its box.
    int32_t pm = cfg_get(CFG_SC_OPEN);
    if (pm != mp.flow_pm) {
        mp.flow_pm = pm;
        lv_snprintf(t, sizeof t, "%ld.%ld", (long)(pm / 10), (long)(pm % 10));
        ui_set_text(mp.flow, t);
    }
    ui_status_line();
}

const ui_screen_t ui_scr_mode = { "Mode", mode_build, mode_refresh, NULL, NULL };

/* --------------------------------------------------------------------------
 * Menu: nine tiles, an icon over each name (Factory reset is
 * on System):
 *   Trend          Events       Mode settings
 *   Pump settings  Valves control  Gauges
 *   System         Diagnostics  Dark mode (Light mode while dark)
 * ------------------------------------------------------------------------ */
typedef struct {
    const char *name, *icon;
    const ui_screen_t *scr;
} menu_item_t;

static const menu_item_t menu_items[8] = {
    { "Trend", UI_ICON_TREND, &ui_scr_trend },
    { "Events", LV_SYMBOL_LIST, &ui_scr_faults },
    { "Mode settings", UI_ICON_PID, &ui_scr_modes },
    { "Pump settings", UI_ICON_PUMP_SYM, &ui_scr_pump },
    { "Valves control", UI_ICON_VALVE, &ui_scr_valves },
    { "Gauges", UI_ICON_GAUGE, &ui_scr_gauges },
    { "System", LV_SYMBOL_SETTINGS, &ui_scr_namenet },
    { "Diagnostics", LV_SYMBOL_EYE_OPEN, &ui_scr_diag },
};

static void menu_tile_event(lv_event_t *e)
{
    const menu_item_t *m = lv_event_get_user_data(e);
    ui_open(m->scr);
}

// Dark mode: the other colour set at once, saved with the system
// settings (as Network control), so it stays after a restart. A save that
// fails says so; the colours change anyway.
static void dark_event(lv_event_t *e)
{
    (void)e;
    bool on = !ui_dark;
    cfg_set_dark(on);
    ui_set_dark(on);   // builds Menu again: this tile is gone
    const char *why;
    if (!cfg_save_system(&why)) {
        char t[96];
        lv_snprintf(t, sizeof t, "In use, not saved: %s", why);
        ui_msg(t);
    }
}

static void menu_build(lv_obj_t *scr)
{
    for (int i = 0; i < 9; i++) {
        const menu_item_t *m = i < 8 ? &menu_items[i] : NULL;
        lv_obj_t *b = ui_btn(scr, 10 + (i % 3) * 156, 48 + (i / 3) * 56, 148, 48, UI_SECONDARY,
                             m ? m->name : ui_dark ? "Light mode" : "Dark mode",
                             m ? menu_tile_event : dark_event, (void *)m);
        ui_btn_icon(b, m ? m->icon : ui_dark ? UI_ICON_SUN : UI_ICON_MOON);
    }
}

static void menu_refresh(void)
{
    ui_status_line();
}

const ui_screen_t ui_scr_menu = { "Menu", menu_build, menu_refresh, NULL, NULL };
