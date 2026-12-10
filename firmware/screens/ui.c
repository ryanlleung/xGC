#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "xgc_config.h"
#include "rtclock.h"
#include "tick.h"
#include "events.h"
#include "io.h"
#include "gauges.h"
#include "outputs.h"
#include "seq.h"
#include "fixed.h"
#include "cfg.h"
#include "trendlog.h"
#include "ui.h"
#include "lv_port_indev.h"   // touch_watch: STOP for any finger

int32_t ui_pct_shown(int32_t milli)
{
    int32_t c = milli < 0 ? 0 : (milli + 5) / 10;
    return c > 10000 ? 10000 : c;
}

/* --------------------------------------------------------------------------
 * Frame on lv_layer_top(): header, status strip, STOP
 * ------------------------------------------------------------------------ */
#define HDR_BTN_W 44  // Home (Power on Home) and Back, icons only
#define HDR_TITLE_X (2 * HDR_BTN_W + 8)   // every title starts here (common HMI template)
#define HDR_MODE_X 353   // the mode panel's left edge (the mode word in capitals)
// The header's mode panel: ui_font_16 with the Greek capital delta.
extern const lv_font_t ui_font_hdr_16;

static lv_obj_t *frame, *hdr, *back_btn, *home_btn, *name_lbl, *title_lbl, *mode_lbl, *unsaved_btn, *pwr_btn;
// The header has no remote light: what the network sets shows on the
// strip (net_tick).
static lv_obj_t *strip, *strip_icon, *strip_shape, *strip_text, *strip_ok, *strip_act, *strip_spark;
static lv_obj_t *stop_btn;

static lv_obj_t *home_scr, *cur_scr;
// Screens to go Back to (Home is under them all), e.g. Menu under Events.
static const ui_screen_t *back_stack[4];
static int back_n;
static const ui_screen_t *cur = &ui_scr_home;

static char msg_text[96];
static uint32_t msg_until;
static bool msg_ok;   // the message has its OK (not Restarting)
static bool msg_plain; // a confirmation: the plain line, no triangle, no OK
static bool msg_net;   // what the network set (net_tick): dropped when the operator sets the same thing
static const char *msg_icon;   // its icon: a tick, or the stop square after STOP

static ui_strip_kind_t line_kind;
static const char *line_icon;
static char line_text[96];
static lv_event_cb_t act_cb;
static int32_t strip_w = 343;

static void open_screen(const ui_screen_t *s);


static void back_event(lv_event_t *e)
{
    (void)e;
    ui_back();
}

/* A screen that asks before it is left (Valves with a valve open): where
 * the operator was going, for ui_leave_go. */
static int leave_to;            // 1 Home, 2 Back, 3 another screen
static const ui_screen_t *leave_next;

static bool may_leave(int to, const ui_screen_t *next)
{
    if (!cur->leave)
        return true;
    leave_to = to;
    leave_next = next;
    return cur->leave();
}

void ui_leave_go(void)
{
    int to = leave_to;
    leave_to = 0;
    if (to == 1)
        ui_home();
    else if (to == 2)
        ui_back();
    else if (to == 3 && leave_next)
        ui_open(leave_next);
}

static void home_event(lv_event_t *e)
{
    (void)e;
    if (ui_overlay_open()) {
        ui_overlay_dismiss();   // greyed under a popup: the tap closes the popup, not Home
        return;
    }
    if (may_leave(1, NULL))
        ui_home();
}

void ui_back(void)
{
    if (!ui_overlay_open() && (back_n || cur != &ui_scr_home) && !may_leave(2, NULL))
        return;
    if (ui_overlay_open()) {
        ui_overlay_close();
        ui_frame_refresh();   // the strip and header ungreyed now
    } else if (back_n)
        open_screen(back_stack[--back_n]);
    else if (cur != &ui_scr_home)
        ui_home();
}

// Shut down: the power icon on Home asks first (shut_ask, below).
static void shut_ask(void);
// When Home last opened: the power icon sits where Home is on the other
// pages, so a double tap on Home must not open Power options.
static uint32_t home_at;
#define PWR_GUARD_MS 1000

static void pwr_event(lv_event_t *e)
{
    (void)e;
    if (ui_overlay_open()) {
        ui_overlay_dismiss();   // greyed under a popup, as Home
        return;
    }
    if (lv_tick_elaps(home_at) < PWR_GUARD_MS)
        return;
    if (seq_mode() != SEQ_IDLE) {   // greyed while a mode runs
        ui_tell("Go to Idle first. STOP ends the mode.");
        return;
    }
    shut_ask();
}

static void unsaved_event(lv_event_t *e)
{
    (void)e;
    if (ui_overlay_open()) {
        ui_overlay_dismiss();   // greyed under a popup, as Home
        return;
    }
    ui_unsaved_ask();
}

// The strip under a popup is greyed: a tap on it closes the popup.
static void strip_event(lv_event_t *e)
{
    (void)e;
    // A fault on the strip: its detail; under a popup the greyed strip
    // closes the popup.
    if (!ui_overlay_open() && !msg_until && seq_fault_count()) {
        ui_fault_detail();
        return;
    }
    ui_overlay_dismiss();
}

// STOP says what it did: both valves off, and the mode it ended.
static void stop_do(void)
{
    seq_mode_t m = seq_mode();
    ui_overlay_close();
    seq_stop("screen");
    char t[64];
    if (m != SEQ_IDLE)
        lv_snprintf(t, sizeof t, "Stopped. %s ended", seq_mode_name(m));
    else
        lv_strlcpy(t, "Stopped. Both valves off", sizeof t);
    ui_note_icon(LV_SYMBOL_STOP, t);
    ui_frame_refresh();
}

static void stop_event(lv_event_t *e)
{
    (void)e;
    stop_do();
}

static void ok_event(lv_event_t *e)
{
    (void)e;
    msg_until = 0;
    ui_frame_refresh();   // clear now, not at the next 0.5 s refresh
}

static void act_event(lv_event_t *e)
{
    if (act_cb)
        act_cb(e);
}

// The drawn icons, 16 x 16, in the object's text colour: the status line's
// (the valve, the target) and the Menu's (those and the trend).
// Which one is the object's user data.
typedef enum { SHAPE_VALVE, SHAPE_TARGET, SHAPE_TREND, SHAPE_PID, SHAPE_GAUGE, SHAPE_MOON,
               SHAPE_SUN, SHAPE_PUMP_SYM, SHAPE_PAUSE, SHAPE_PUMP, SHAPE_FILL, SHAPE_HOLD, SHAPE_SAMPLE, SHAPE_PURGE, SHAPE_LOW,
               SHAPE_HIGH, SHAPE_CHECKS } shape_t;
static shape_t shape;          // the strip's, to redraw it only on a change
static lv_color_t shape_col;

/* The icons as strokes: lines, arcs, rings and
 * dots in each icon's viewBox (vb units, x10), scaled to the object, 2 px
 * strokes with round ends. Arcs as LVGL: degrees clockwise from 3 o'clock. */
enum { V_LINE, V_ARC, V_RING, V_DOT, V_BOX };
typedef struct { uint8_t op; int16_t a, b, c, d, e; } vop_t;
typedef struct { uint8_t vb, n; const vop_t *op; } vicon_t;
#define VICON(vb, ops) { vb, (uint8_t)(sizeof ops / sizeof ops[0]), ops }
static const vop_t v_pause[] = { { V_BOX, 50, 40, 30, 120, 10 }, { V_BOX, 120, 40, 30, 120, 10 } };
static const vop_t v_pump[] = { { V_LINE, 100, 30, 100, 140 }, { V_LINE, 50, 90, 100, 140 },
                                { V_LINE, 100, 140, 150, 90 }, { V_LINE, 40, 170, 160, 170 } };
static const vop_t v_fill[] = { { V_LINE, 100, 170, 100, 60 }, { V_LINE, 50, 110, 100, 60 },
                                { V_LINE, 100, 60, 150, 110 }, { V_LINE, 40, 30, 160, 30 } };
static const vop_t v_hold[] = { { V_RING, 100, 100, 70 }, { V_DOT, 100, 100, 25 } };
static const vop_t v_sample[] = {
    { V_LINE, 40, 100, 150, 100 }, { V_LINE, 60, 100, 60, 200 }, { V_ARC, 80, 200, 20, 90, 180 },
    { V_LINE, 80, 220, 130, 220 }, { V_ARC, 130, 200, 20, 0, 90 }, { V_LINE, 150, 200, 150, 100 },
    { V_LINE, 105, 30, 105, 155 }, { V_LINE, 80, 30, 130, 30 }, { V_BOX, 90, 155, 30, 30, 6 },
    { V_LINE, 200, 120, 200, 30 }, { V_LINE, 175, 55, 200, 30 }, { V_LINE, 200, 30, 225, 55 } };
static const vop_t v_purge[] = {
    { V_LINE, 40, 30, 40, 190 }, { V_ARC, 60, 190, 20, 90, 180 }, { V_LINE, 60, 210, 180, 210 },
    { V_ARC, 180, 190, 20, 0, 90 }, { V_LINE, 200, 190, 200, 30 }, { V_LINE, 90, 50, 90, 160 },
    { V_LINE, 65, 135, 90, 160 }, { V_LINE, 90, 160, 115, 135 }, { V_LINE, 150, 160, 150, 50 },
    { V_LINE, 125, 75, 150, 50 }, { V_LINE, 150, 50, 175, 75 } };
static const vop_t v_low[] = {
    { V_LINE, 65, 152, 65, 45 }, { V_ARC, 95, 45, 30, 180, 360 }, { V_LINE, 125, 45, 125, 152 },
    { V_RING, 95, 183, 38 }, { V_LINE, 95, 183, 95, 135 }, { V_DOT, 95, 183, 18 },
    { V_LINE, 190, 40, 190, 150 }, { V_LINE, 160, 120, 190, 150 }, { V_LINE, 190, 150, 220, 120 } };
static const vop_t v_high[] = {
    { V_LINE, 65, 152, 65, 45 }, { V_ARC, 95, 45, 30, 180, 360 }, { V_LINE, 125, 45, 125, 152 },
    { V_RING, 95, 183, 38 }, { V_LINE, 95, 183, 95, 65 }, { V_DOT, 95, 183, 18 },
    { V_LINE, 190, 150, 190, 40 }, { V_LINE, 160, 70, 190, 40 }, { V_LINE, 190, 40, 220, 70 } };
static const vop_t v_checks[] = {
    { V_LINE, 80, 10, 140, 35 }, { V_LINE, 140, 35, 140, 80 }, { V_LINE, 140, 80, 125, 115 },
    { V_LINE, 125, 115, 80, 150 }, { V_LINE, 80, 150, 35, 115 }, { V_LINE, 35, 115, 20, 80 },
    { V_LINE, 20, 80, 20, 35 }, { V_LINE, 20, 35, 80, 10 }, { V_LINE, 50, 80, 70, 100 },
    { V_LINE, 70, 100, 110, 55 } };
static const vicon_t vicons[] = {   // shape_t order from SHAPE_PAUSE
    VICON(20, v_pause), VICON(20, v_pump), VICON(20, v_fill), VICON(20, v_hold), VICON(24, v_sample),
    VICON(24, v_purge), VICON(24, v_low), VICON(24, v_high), VICON(16, v_checks),
};

static void vicon_draw(lv_layer_t *layer, const vicon_t *ic, const lv_area_t *a, lv_color_t col)
{
    const int32_t size = lv_area_get_width(a), d = ic->vb * 10;
#define VX(v) (a->x1 + ((int32_t)(v) * size + d / 2) / d)
#define VY(v) (a->y1 + ((int32_t)(v) * size + d / 2) / d)
#define VR(v) (((int32_t)(v) * size + d / 2) / d)
    for (int i = 0; i < ic->n; i++) {
        const vop_t *o = &ic->op[i];
        if (o->op == V_LINE) {
            lv_draw_line_dsc_t l;
            lv_draw_line_dsc_init(&l);
            l.color = col;
            l.width = 2;
            l.round_start = l.round_end = 1;
            l.p1.x = VX(o->a); l.p1.y = VY(o->b);
            l.p2.x = VX(o->c); l.p2.y = VY(o->d);
            lv_draw_line(layer, &l);
        } else if (o->op == V_ARC) {
            lv_draw_arc_dsc_t c;
            lv_draw_arc_dsc_init(&c);
            c.color = col;
            c.width = 2;
            c.rounded = 1;
            c.center.x = VX(o->a); c.center.y = VY(o->b);
            c.radius = (uint16_t)(VR(o->c) + 1);   // the stroke centred on the radius
            c.start_angle = o->d;
            c.end_angle = o->e;
            lv_draw_arc(layer, &c);
        } else {
            lv_draw_rect_dsc_t r;
            lv_draw_rect_dsc_init(&r);
            lv_area_t b;
            if (o->op == V_BOX) {
                b.x1 = VX(o->a); b.y1 = VY(o->b);
                b.x2 = VX(o->a + o->c) - 1; b.y2 = VY(o->b + o->d) - 1;
                r.radius = VR(o->e);
                r.bg_color = col;
            } else {
                int32_t rad = VR(o->c) + (o->op == V_RING ? 1 : 0);
                b.x1 = VX(o->a) - rad; b.y1 = VY(o->b) - rad;
                b.x2 = VX(o->a) + rad; b.y2 = VY(o->b) + rad;
                r.radius = LV_RADIUS_CIRCLE;
                r.bg_color = col;
                if (o->op == V_RING) {
                    r.bg_opa = LV_OPA_TRANSP;
                    r.border_color = col;
                    r.border_width = 2;
                }
            }
            lv_draw_rect(layer, &r, &b);
        }
    }
#undef VX
#undef VY
#undef VR
}

static void shape_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    int32_t x = a.x1, y = a.y1;
    shape_t which = (shape_t)(intptr_t)lv_obj_get_user_data(obj);
    lv_color_t shape_col = lv_obj_get_style_text_color(obj, LV_PART_MAIN);
    if (which >= SHAPE_PAUSE) {
        vicon_draw(layer, &vicons[which - SHAPE_PAUSE], &a, shape_col);
        return;
    }
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = shape_col;
    if (which == SHAPE_TREND) {
        // A chart: axes along the left and bottom, the pressure line over them.
        // 2 px axes, the weight of the other icons.
        lv_area_t ax = { x, y, x + 1, y + 15 };
        lv_draw_rect(layer, &r, &ax);
        lv_area_t ay = { x, y + 14, x + 15, y + 15 };
        lv_draw_rect(layer, &r, &ay);
        lv_draw_line_dsc_t d;
        lv_draw_line_dsc_init(&d);
        d.color = shape_col;
        d.width = 2;
        d.round_start = d.round_end = 1;
        static const int8_t px[5] = { 3, 6, 9, 11, 15 }, py[5] = { 12, 7, 10, 5, 2 };
        for (int i = 0; i < 4; i++) {
            d.p1.x = x + px[i];     d.p1.y = y + py[i];
            d.p2.x = x + px[i + 1]; d.p2.y = y + py[i + 1];
            lv_draw_line(layer, &d);
        }
    } else if (which == SHAPE_GAUGE) {
        // Gauge: a dial, a needle and its hub.
        lv_draw_arc_dsc_t c;
        lv_draw_arc_dsc_init(&c);
        c.color = shape_col;
        c.width = 2;
        lv_draw_line_dsc_t d;
        lv_draw_line_dsc_init(&d);
        d.color = shape_col;
        d.width = 2;
        c.center.x = x + 8; c.center.y = y + 10; c.radius = 8;
        c.start_angle = 150; c.end_angle = 30;
        c.rounded = 1;
        lv_draw_arc(layer, &c);
        d.round_start = d.round_end = 1;
        d.p1.x = x + 8; d.p1.y = y + 10; d.p2.x = x + 12; d.p2.y = y + 4;
        lv_draw_line(layer, &d);
        r.radius = LV_RADIUS_CIRCLE;
        lv_area_t hub = { x + 6, y + 8, x + 9, y + 11 };
        lv_draw_rect(layer, &r, &hub);
    } else if (which == SHAPE_PID) {
        // Two sliders, the settings symbol.
        lv_area_t l1 = { x, y + 3, x + 15, y + 4 }, l2 = { x, y + 11, x + 15, y + 12 };
        lv_draw_rect(layer, &r, &l1);
        lv_draw_rect(layer, &r, &l2);
        r.radius = LV_RADIUS_CIRCLE;
        lv_area_t k1 = { x + 3, y + 1, x + 7, y + 6 }, k2 = { x + 9, y + 9, x + 13, y + 14 };
        lv_draw_rect(layer, &r, &k1);
        lv_draw_rect(layer, &r, &k2);
    } else if (which == SHAPE_MOON) {
        // Dark mode: a crescent, a disc with a disc in the tile's colour
        // over its top right.
        r.radius = LV_RADIUS_CIRCLE;
        lv_area_t o = { x + 1, y + 1, x + 15, y + 15 };
        lv_draw_rect(layer, &r, &o);
        r.bg_color = lv_obj_get_style_bg_color(lv_obj_get_parent(obj), LV_PART_MAIN);
        lv_area_t c = { x + 6, y - 2, x + 18, y + 10 };
        lv_draw_rect(layer, &r, &c);
    } else if (which == SHAPE_SUN) {
        // Light mode: a disc and eight rays.
        r.radius = LV_RADIUS_CIRCLE;
        lv_area_t o = { x + 4, y + 4, x + 11, y + 11 };
        lv_draw_rect(layer, &r, &o);
        lv_draw_line_dsc_t d;
        lv_draw_line_dsc_init(&d);
        d.color = shape_col;
        d.width = 2;
        d.round_start = d.round_end = 1;
        static const int8_t rx[8][4] = { { 8, 0, 8, 1 }, { 8, 15, 8, 14 }, { 0, 8, 1, 8 }, { 15, 8, 14, 8 },
                                         { 2, 2, 3, 3 }, { 13, 2, 12, 3 }, { 2, 13, 3, 12 }, { 13, 13, 12, 12 } };
        for (int i = 0; i < 8; i++) {
            d.p1.x = x + rx[i][0]; d.p1.y = y + rx[i][1];
            d.p2.x = x + rx[i][2]; d.p2.y = y + rx[i][3];
            lv_draw_line(layer, &d);
        }
    } else if (which == SHAPE_PUMP_SYM) {
        // P&ID pump, as Home's: a ring and a solid triangle pointing the way
        // the gas leaves.
        r.radius = LV_RADIUS_CIRCLE;
        r.bg_opa = LV_OPA_TRANSP;
        r.border_color = shape_col;
        r.border_width = 2;
        lv_area_t o = { x, y, x + 15, y + 15 };
        lv_draw_rect(layer, &r, &o);
        lv_draw_triangle_dsc_t t;
        lv_draw_triangle_dsc_init(&t);
        t.color = shape_col;
        t.p[0].x = x + 11; t.p[0].y = y + 4; t.p[1].x = x + 11; t.p[1].y = y + 12; t.p[2].x = x + 3; t.p[2].y = y + 8;
        lv_draw_triangle(layer, &t);
    } else if (which == SHAPE_VALVE) {
        // P&ID hand valve: two triangles tip to tip, stem and handle.
        lv_draw_triangle_dsc_t t;
        lv_draw_triangle_dsc_init(&t);
        t.color = shape_col;
        t.p[0].x = x + 1;  t.p[0].y = y + 5;  t.p[1].x = x + 1;  t.p[1].y = y + 15; t.p[2].x = x + 8; t.p[2].y = y + 10;
        lv_draw_triangle(layer, &t);
        t.p[0].x = x + 15; t.p[0].y = y + 5;  t.p[1].x = x + 15; t.p[1].y = y + 15; t.p[2].x = x + 8; t.p[2].y = y + 10;
        lv_draw_triangle(layer, &t);
        lv_area_t q = { x + 7, y + 2, x + 8, y + 10 };
        lv_draw_rect(layer, &r, &q);
        lv_area_t h = { x + 4, y + 1, x + 11, y + 2 };
        lv_draw_rect(layer, &r, &h);
    } else {
        // Target: two rings and a centre dot.
        r.radius = LV_RADIUS_CIRCLE;
        r.bg_opa = LV_OPA_TRANSP;
        r.border_color = shape_col;
        r.border_width = 2;
        lv_area_t o = { x, y, x + 15, y + 15 };
        lv_draw_rect(layer, &r, &o);
        lv_area_t i = { x + 4, y + 4, x + 11, y + 11 };
        lv_draw_rect(layer, &r, &i);
        r.bg_opa = LV_OPA_COVER;
        r.border_width = 0;
        lv_area_t d = { x + 7, y + 7, x + 8, y + 8 };
        lv_draw_rect(layer, &r, &d);
    }
}

// Which drawn icon a UI_ICON_ string names, -1 for a font symbol.
static int shape_of(const char *icon)
{
    return !icon ? -1 : strcmp(icon, UI_ICON_VALVE) == 0 ? SHAPE_VALVE
         : strcmp(icon, UI_ICON_TARGET) == 0 ? SHAPE_TARGET
         : strcmp(icon, UI_ICON_TREND) == 0 ? SHAPE_TREND
         : strcmp(icon, UI_ICON_PID) == 0 ? SHAPE_PID
         : strcmp(icon, UI_ICON_GAUGE) == 0 ? SHAPE_GAUGE
         : strcmp(icon, UI_ICON_MOON) == 0 ? SHAPE_MOON
         : strcmp(icon, UI_ICON_SUN) == 0 ? SHAPE_SUN
         : strcmp(icon, UI_ICON_PUMP_SYM) == 0 ? SHAPE_PUMP_SYM
         : strcmp(icon, UI_ICON_PAUSE) == 0 ? SHAPE_PAUSE
         : strcmp(icon, UI_ICON_PUMP) == 0 ? SHAPE_PUMP
         : strcmp(icon, UI_ICON_FILL) == 0 ? SHAPE_FILL
         : strcmp(icon, UI_ICON_HOLD) == 0 ? SHAPE_HOLD
         : strcmp(icon, UI_ICON_SAMPLE) == 0 ? SHAPE_SAMPLE
         : strcmp(icon, UI_ICON_PURGE) == 0 ? SHAPE_PURGE
         : strcmp(icon, UI_ICON_LOW) == 0 ? SHAPE_LOW
         : strcmp(icon, UI_ICON_HIGH) == 0 ? SHAPE_HIGH
         : strcmp(icon, UI_ICON_CHECKS) == 0 ? SHAPE_CHECKS : -1;
}

lv_obj_t *ui_icon(lv_obj_t *parent, int32_t x, int32_t y, int32_t size, const char *icon, lv_color_t col)
{
    lv_obj_t *i = ui_box(parent);
    lv_obj_set_pos(i, x, y);
    lv_obj_set_size(i, size, size);
    lv_obj_set_user_data(i, (void *)(intptr_t)shape_of(icon));
    lv_obj_set_style_text_color(i, col, 0);
    lv_obj_add_event_cb(i, shape_draw, LV_EVENT_DRAW_MAIN, NULL);
    return i;
}

void ui_btn_icon(lv_obj_t *b, const char *icon)
{
    // The Menu's tiles: the icon centred along the top, the label along
    // the bottom, so every tile reads the same way.
    int sh = shape_of(icon);
    lv_obj_t *i;
    if (sh >= 0) {
        i = ui_box(b);
        lv_obj_set_size(i, 16, 16);
        lv_obj_set_user_data(i, (void *)(intptr_t)sh);
        lv_obj_set_style_text_color(i, lv_obj_get_style_text_color(lv_obj_get_child(b, 0), 0), 0);
        lv_obj_add_event_cb(i, shape_draw, LV_EVENT_DRAW_MAIN, NULL);
    } else {
        i = lv_label_create(b);
        lv_obj_set_style_text_font(i, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(i, lv_obj_get_style_text_color(lv_obj_get_child(b, 0), 0), 0);
        lv_label_set_text(i, icon);
    }
    ui_btn_top(b, i);
}

// OK and the action: a column wide, the height giving way to a border.
#define STRIP_BTN_W 109
#define SPARK_W 72

// STOP: red with a white word; in LV_STATE_USER_2 the card's colour with
// a red edge and a red word. Set at start-up and on a change of colour set.
static void stop_colors(void)
{
    lv_obj_set_style_bg_color(stop_btn, UI_FAULT, 0);
    lv_obj_set_style_text_color(stop_btn, lv_color_white(), 0);
    lv_obj_set_style_bg_color(stop_btn, UI_PICK(0xAA1E1E, 0xB93A3E), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(stop_btn, UI_CARD, LV_STATE_USER_2);
    lv_obj_set_style_text_color(stop_btn, UI_FAULT, LV_STATE_USER_2);
    lv_obj_set_style_border_color(stop_btn, UI_FAULT, LV_STATE_USER_2);
    lv_obj_set_style_bg_color(stop_btn, UI_PICK(0xF6D5D5, 0x3A1E21), LV_STATE_USER_2 | LV_STATE_PRESSED);
}

static void build_frame(void)
{
    frame = ui_box(lv_layer_top());
    lv_obj_set_size(frame, 480, 272);
    lv_obj_add_flag(frame, LV_OBJ_FLAG_EVENT_BUBBLE);

    hdr = ui_box(frame);
    lv_obj_set_size(hdr, 480, 40);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(hdr, UI_HEAD, 0);
    lv_obj_add_flag(hdr, LV_OBJ_FLAG_CLICKABLE);    // touches on the header stop here
    // One header on every screen (common HMI template): the first slot is
    // Home on every page and Power on Home, Back beside it, icons only,
    // 44 px each, then the title from x 96 on the left, the unsaved icon
    // and the mode panel. Back is hidden on Home (shown there only to close
    // a popup); Home and Power are greyed under a popup.
    home_btn = ui_btn(hdr, 0, 0, HDR_BTN_W, 40, UI_DARK, LV_SYMBOL_HOME, home_event, NULL);
    back_btn = ui_btn(hdr, HDR_BTN_W, 0, HDR_BTN_W, 40, UI_DARK, LV_SYMBOL_LEFT, back_event, NULL);
    // A touch in the 8 px gap under the header is the icon's, not the page's.
    lv_obj_set_ext_click_area(hdr, 8);
    lv_obj_set_ext_click_area(home_btn, 8);
    lv_obj_set_ext_click_area(back_btn, 8);
    // The fault rule runs the full width, over the icons (not clickable,
    // so their touches still reach them).
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = lv_obj_get_child(i ? back_btn : home_btn, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
    }
    name_lbl = ui_label(hdr, HDR_TITLE_X, 11, 280, &ui_font_16, lv_color_white(), LV_TEXT_ALIGN_LEFT,
                       "Exchange gas controller");
    lv_label_set_long_mode(name_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_height(name_lbl, lv_font_get_line_height(&ui_font_16));   // one line, dots if long
    title_lbl = ui_label(hdr, HDR_TITLE_X, 11, 280, &ui_font_16, lv_color_white(), LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(title_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_height(title_lbl, lv_font_get_line_height(&ui_font_16));
    // The mode panel: the mode word on a flat block the header's full
    // height, so it reads as part of the bar and not as a button. The same
    // for every mode: from x 353, the right edge of the third column, to
    // 480, the word centred over the fourth column (2 px right padding).
    // Grey in Idle and Manual, the mode's colour while a mode runs
    // (ui_mode_color), red with a fault; white lettering.
    mode_lbl = ui_label(hdr, HDR_MODE_X, 0, 480 - HDR_MODE_X, &ui_font_hdr_16, lv_color_white(), LV_TEXT_ALIGN_CENTER, "");
    lv_obj_set_style_pad_right(mode_lbl, LV_MAX(0, 480 - HDR_MODE_X - 109 - 2 * (361 - HDR_MODE_X)), 0);
    lv_obj_set_height(mode_lbl, 40);
    lv_obj_set_style_pad_top(mode_lbl, (40 - lv_font_get_line_height(&ui_font_16)) / 2, 0);
    lv_obj_set_style_radius(mode_lbl, 0, 0);
    lv_obj_set_style_bg_opa(mode_lbl, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(mode_lbl, UI_MODE_PANEL, 0);
    // Unsaved settings: the save icon on every screen while a setting in
    // use differs from the newest save (cfg_unsaved), left of the mode, in
    // warning yellow. Opens Review and save.
    unsaved_btn = ui_btn(hdr, 0, 6, 40, 28, UI_DARK, LV_SYMBOL_SAVE, unsaved_event, NULL);
    lv_obj_t *ul = lv_obj_get_child(unsaved_btn, 0);
    lv_obj_set_style_text_align(ul, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(ul);
    lv_obj_set_style_radius(unsaved_btn, 4, 0);
    lv_obj_set_style_border_side(unsaved_btn, LV_BORDER_SIDE_FULL, 0);
    // A 2 px edge in warning yellow.
    lv_obj_set_style_border_width(unsaved_btn, 2, 0);
    lv_obj_set_style_border_color(unsaved_btn, UI_YELLOW, 0);
    lv_obj_set_ext_click_area(unsaved_btn, 6);
    lv_obj_add_flag(unsaved_btn, LV_OBJ_FLAG_HIDDEN);
    // Shut down: the power icon, top left on Home, where Home is on the
    // other pages; it asks first (shut_ask).
    pwr_btn = ui_btn(hdr, 0, 0, HDR_BTN_W, 40, UI_DARK, LV_SYMBOL_POWER, pwr_event, NULL);
    lv_obj_set_ext_click_area(pwr_btn, 8);
    lv_obj_t *pl = lv_obj_get_child(pwr_btn, 0);
    lv_obj_set_style_text_align(pl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(pl);

    strip = ui_box(frame);
    lv_obj_set_pos(strip, 10, 216);
    lv_obj_set_size(strip, 343, 48);
    ui_card_style(strip);
    lv_obj_add_flag(strip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(strip, strip_event, LV_EVENT_CLICKED, NULL);   // greyed under a popup: closes it
    strip_icon = ui_label(strip, 12, 15, 0, &lv_font_montserrat_14, lv_color_white(), LV_TEXT_ALIGN_LEFT,
                          LV_SYMBOL_WARNING);
    // Drawn icons with no font glyph: the valve symbol and the target.
    strip_shape = ui_box(strip);
    lv_obj_set_size(strip_shape, 16, 16);
    lv_obj_set_style_text_color(strip_shape, UI_MUTED, 0);
    lv_obj_add_event_cb(strip_shape, shape_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(strip_shape, LV_OBJ_FLAG_HIDDEN);
    // Centred on the text's middle, not on the strip.
    lv_obj_align(strip_icon, LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_align(strip_shape, LV_ALIGN_LEFT_MID, 12, 0);
    strip_text = ui_label(strip, 28, 0, 303, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(strip_text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(strip_text, 4, 0);
    // The pressure sparkline on the right whenever the strip shows the
    // status line (Home and the operator screens): 72 px wide, so the step
    // line beside it (215 px) keeps to one line, and 36 px high.
    strip_spark = ui_spark(strip, 343 - SPARK_W - 13, 6, SPARK_W, 36, false);
    lv_obj_add_flag(strip_spark, LV_OBJ_FLAG_HIDDEN);
    strip_ok = ui_btn(strip, 343 - STRIP_BTN_W - 4, 4, STRIP_BTN_W, 40, UI_SECONDARY, "OK", ok_event, NULL);   // as wide as the action
    strip_act = ui_btn(strip, 343 - STRIP_BTN_W - 4, 4, STRIP_BTN_W, 40, UI_PRIMARY, "", act_event, NULL);

    stop_btn = ui_btn(frame, 361, 216, 109, 48, UI_SECONDARY, "STOP", NULL, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(stop_btn, 0), &ui_font_26, 0);
    lv_obj_add_event_cb(stop_btn, stop_event, LV_EVENT_PRESSED, NULL);   // on press, not release
    lv_obj_set_style_border_width(stop_btn, 0, 0);
    lv_obj_set_style_border_side(stop_btn, LV_BORDER_SIDE_FULL, LV_STATE_USER_2);
    lv_obj_set_style_border_width(stop_btn, 3, LV_STATE_USER_2);
    lv_obj_set_style_pad_all(stop_btn, -3, LV_STATE_USER_2);      // the word keeps its place
    stop_colors();
}

// No full stop after a single phrase (common HMI template); two sentences
// keep theirs.
static void phrase(char *t)
{
    size_t n = strlen(t);
    if (n > 1 && t[n - 1] == '.' && t[n - 2] != '.' && !strstr(t, ". "))
        t[n - 1] = '\0';
}

lv_color_t ui_mode_color(seq_mode_t m)
{
    switch (m) {
    case SEQ_SAMPLE: return UI_MODE_SAMPLE;
    case SEQ_PURGE:  return UI_MODE_PURGE;
    case SEQ_LOW:    return UI_MODE_LOW;
    case SEQ_HIGH:   return UI_MODE_HIGH;
    default:         return UI_MODE_PANEL;
    }
}

lv_color_t ui_mode_ink(seq_mode_t m)
{
    switch (m) {
    case SEQ_SAMPLE: return UI_PICK(0x22726B, 0x4DB6AC);
    case SEQ_PURGE:  return UI_PICK(0x6B4C9A, 0xA78BDA);
    case SEQ_LOW:    return UI_PICK(0x1F5F99, 0x5AA5E0);
    case SEQ_HIGH:   return UI_PICK(0xA04A1E, 0xE08A5B);
    default:         return UI_TEXT;
    }
}

// "mbar" in a shared text (events, refusals, the network lines) reads "mb"
// on the screen, as the screens' own units.
void ui_mb(char *t)
{
    for (char *p = strstr(t, "mbar"); p; p = strstr(p + 2, "mbar"))
        memmove(p + 2, p + 4, strlen(p + 4) + 1);
}

// A refusal's second part starts in lower case: "Not saved: ..." and
// "Not reset: the cause is still present.", also when the reason is a
// message of its own. A word in capitals (STOP, PT-1, F-1) stays.
static void colon_lower(char *t)
{
    for (char *p = strstr(t, ": "); p; p = strstr(p + 2, ": "))
        if (p[2] >= 'A' && p[2] <= 'Z' && p[3] >= 'a' && p[3] <= 'z')
            p[2] = (char)(p[2] - 'A' + 'a');
}

void ui_plain(char *t)
{
    for (char *p = strstr(t, " ("); p; p = strstr(p, " (")) {
        char *e = strchr(p, ')');
        if (!e)
            break;
        bool drop = strncmp(p + 2, "count ", 6) == 0 || strncmp(p + 2, "slot ", 5) == 0;
        for (char *q = p; !drop && q < e - 6; q++)
            drop = strncmp(q, " count ", 7) == 0;
        if (drop)
            memmove(p, e + 1, strlen(e + 1) + 1);
        else
            p = e;
    }
}

static void msg_set(const char *text, bool refusal)
{
    msg_ok = true;
    msg_plain = false;
    msg_net = false;
    lv_strlcpy(msg_text, text, sizeof msg_text);
    // Refusal reasons shared with the link start in lower case there; on
    // the screen every message starts with a capital.
    if (msg_text[0] >= 'a' && msg_text[0] <= 'z')
        msg_text[0] = (char)(msg_text[0] - 'a' + 'A');
    if (refusal)
        colon_lower(msg_text);
    ui_mb(msg_text);
    phrase(msg_text);
    // With a fault latched the message is brief: the fault text is the one to read.
    msg_until = lv_tick_get() + (seq_fault_count() ? 2000 : 5000);
    if (!msg_until)
        msg_until = 1;
    ui_wake();   // a message or a network set is read at full brightness
}

void ui_msg(const char *text)
{
    msg_set(text, true);
}

void ui_net_note_drop(void)
{
    if (msg_net)
        msg_until = 0;
    msg_net = false;
}

void ui_msg_no_ok(const char *text)
{
    ui_msg(text);
    msg_ok = false;
}

/* A confirmation or a network set: the plain line
 * for 5 s, no triangle and no OK; the dark line is for refusals and
 * warnings (ISA-101). */
void ui_note(const char *text)
{
    ui_note_icon(LV_SYMBOL_OK, text);
}

/* With its own icon: every confirmation has one, the tick unless given. */
void ui_note_icon(const char *icon, const char *text)
{
    msg_set(text, false);
    msg_ok = false;
    msg_plain = true;
    msg_icon = icon;
}

void ui_strip_set(ui_strip_kind_t kind, const char *icon, const char *text)
{
    line_kind = kind;
    line_icon = icon;
    lv_strlcpy(line_text, text, sizeof line_text);
    ui_mb(line_text);
    phrase(line_text);
}

void ui_strip_action(const char *text, const char *small, lv_event_cb_t cb)
{
    act_cb = text ? cb : NULL;
    if (text)
        ui_btn_text(strip_act, text, small);
}

// The strip's action is Reset fault (1) or another (0); -1 after a change
// of colour set (ui_set_dark), so the next draw sets its lettering again.
static int act_fault = -1;

static void strip_draw(ui_strip_kind_t kind, const char *icon, const char *text, bool ok, bool act)
{
    static const uint32_t bg[] = { 0xFFFFFF, 0xE0E0E0, 0xFFFFFF, 0x3F3F3F, 0x000000 };
    static const uint32_t bg_dark[] = { 0x1E252C, 0x2C353E, 0x1E252C, 0x4A5560, 0x000000 };
    // Under a popup: one fixed grey whatever the kind or what is behind it
    // (opacity let the dim of a pick list or confirm tint it blue).
    bool dim = ui_overlay_open();
    lv_color_t dis_bg = UI_DIS_BG, dis_tx = UI_DIS_TX;
    if (dim && lv_obj_get_style_bg_opa(ui_overlay_obj(), 0) < LV_OPA_COVER) {
        // A pick list or confirm dims the page; the strip is above that
        // layer, so it takes the same dim to match the greyed buttons under it.
        lv_color_t sh = lv_obj_get_style_bg_color(ui_overlay_obj(), 0);
        lv_opa_t o = lv_obj_get_style_bg_opa(ui_overlay_obj(), 0);
        dis_bg = lv_color_mix(sh, dis_bg, o);
        dis_tx = lv_color_mix(sh, dis_tx, o);
    }
    lv_color_t b = dim ? dis_bg : lv_color_hex(ui_dark ? bg_dark[kind] : bg[kind]);   // as a greyed button
    // Both colours are read from the strip's own style for their state:
    // lv_obj_get_style_bg_color gives the colour of the state it is in, the
    // pressed one while a finger is on it.
    lv_style_value_t sv;
    if (lv_obj_get_local_style_prop(strip, LV_STYLE_BG_COLOR, &sv, 0) != LV_STYLE_RES_FOUND ||
        !lv_color_eq(sv.color, b))
        lv_obj_set_style_bg_color(strip, b, 0);
    int32_t bw = dim ? 0 : kind == UI_STRIP_FAULT || kind == UI_STRIP_CAUTION ? 3 : kind == UI_STRIP_PROMPT ? 1 : 0;
    lv_color_t bc = kind == UI_STRIP_FAULT ? UI_FAULT : kind == UI_STRIP_CAUTION ? UI_YELLOW : UI_WARN;
    // A line that opens something when tapped (a fault its detail) darkens
    // while pressed.
    bool tap = !dim && !msg_until && kind == UI_STRIP_FAULT;
    lv_color_t pc = !tap ? b : kind == UI_STRIP_FAULT ? UI_PICK(0x3A3A3A, 0x2A333C) : UI_PICK(0x6A6A6A, 0x5A6672);
    if (lv_obj_get_local_style_prop(strip, LV_STYLE_BG_COLOR, &sv, LV_STATE_PRESSED) != LV_STYLE_RES_FOUND ||
        !lv_color_eq(sv.color, pc))
        lv_obj_set_style_bg_color(strip, pc, LV_STATE_PRESSED);
    if (lv_obj_get_style_border_width(strip, 0) != bw || !lv_color_eq(lv_obj_get_style_border_color(strip, 0), bc)) {
        lv_obj_set_style_border_width(strip, bw, 0);
        lv_obj_set_style_pad_all(strip, -bw, 0);    // children keep their place
        lv_obj_set_style_border_color(strip, bc, 0);
    }
    // By content: a literal from a file built at -O0 is not merged with
    // this file's, so == on the pointers can miss.
    bool is_mode = icon && strcmp(icon, UI_ICON_MODE) == 0;
    // The status line's icon, grey as the text: the loop while a mode
    // runs, the valve symbol in Idle.
    if (kind >= UI_STRIP_CAUTION)
        icon = LV_SYMBOL_WARNING;
    else if (is_mode)
        icon = ui_step_icon();
    int sh = shape_of(icon);
    const char *glyph = icon && sh < 0 ? icon : LV_SYMBOL_WARNING;
    lv_color_t ic = dim ? dis_tx : kind == UI_STRIP_FAULT ? UI_FAULT
                  : kind >= UI_STRIP_WARN ? lv_color_white() : kind == UI_STRIP_CAUTION ? UI_TEXT : UI_MUTED;
    ui_show(strip_icon, icon && sh < 0);
    ui_show(strip_shape, sh >= 0);
    if (sh >= 0 && (sh != (int)shape || !lv_color_eq(ic, shape_col))) {
        shape = (shape_t)sh;
        shape_col = ic;
        lv_obj_set_user_data(strip_shape, (void *)(intptr_t)sh);
        lv_obj_set_style_text_color(strip_shape, ic, 0);
        lv_obj_invalidate(strip_shape);
    }
    ui_set_text(strip_icon, glyph);
    ui_set_color(strip_icon, ic);
    // The font's symbols sit 1 px above the text's middle; the triangle
    // (beside two lines) and the drawn icons do not.
    int32_t dy = strcmp(glyph, LV_SYMBOL_WARNING) != 0 ? 1 : 0;
    static int32_t dy_set;
    if (dy != dy_set) {
        dy_set = dy;
        lv_obj_align(strip_icon, LV_ALIGN_LEFT_MID, 12, dy);
    }

    ui_set_color(strip_text, dim ? dis_tx : kind >= UI_STRIP_WARN ? lv_color_white()
                             : kind == UI_STRIP_PROMPT ? UI_PICK(0x000000, 0xE3E8ED) : UI_TEXT);
    // No sparkline in Manual (the Valves page shows both pressures): the
    // line keeps to one line there.
    bool spark = kind == UI_STRIP_INFO && is_mode && !dim && !ok && !act && strip_w >= 300 &&
                 seq_mode() != SEQ_MANUAL;
    int32_t x = icon ? 36 : 12;
    // The text to 7 px from the sparkline (215 px on Home), 7 from a
    // button, 8 from the edge.
    int32_t w = (spark ? strip_w - SPARK_W - 13 - 3 : act || ok ? strip_w - STRIP_BTN_W - 7 - bw : strip_w - 4) - x - 4;
    if (lv_obj_get_width(strip) != strip_w) {
        lv_obj_set_width(strip, strip_w);
        lv_obj_set_x(strip_spark, strip_w - SPARK_W - 13);
    }
    // OK and the action keep 4 px from the edge inside a border.
    static int32_t geo_w = -1, geo_b = -1;
    if (geo_w != strip_w || geo_b != bw) {
        geo_w = strip_w;
        geo_b = bw;
        // One width for OK and every action, border or not; only the
        // height gives way to a border.
        lv_obj_set_pos(strip_ok, strip_w - STRIP_BTN_W - 4 - bw, 4 + bw);
        lv_obj_set_size(strip_ok, STRIP_BTN_W, 40 - 2 * bw);
        lv_obj_set_pos(strip_act, strip_w - STRIP_BTN_W - 4 - bw, 4 + bw);
        lv_obj_set_size(strip_act, STRIP_BTN_W, 40 - 2 * bw);
    }
    // Reset fault white with red lettering on the fault's black, not the
    // blue of the other actions.
    if (act_fault != (kind == UI_STRIP_FAULT)) {
        act_fault = kind == UI_STRIP_FAULT;
        if (act_fault) {
            ui_btn_blue(strip_act, false);
            lv_obj_set_style_text_color(strip_act, UI_FAULT, 0);
        } else {
            lv_obj_remove_local_style_prop(strip_act, LV_STYLE_TEXT_COLOR, 0);
            ui_btn_blue(strip_act, true);
        }
    }
    lv_obj_t *act_small = ui_btn_small(strip_act);   // "2 faults" under Reset fault
    if (act_small && act_fault)
        ui_set_color(act_small, UI_FAULT);
    else if (act_small)
        lv_obj_remove_local_style_prop(act_small, LV_STYLE_TEXT_COLOR, 0);
    ui_show(strip_spark, spark);
    static uint32_t seen = UINT32_MAX;
    if (spark && trend_seconds() != seen) {   // a new sample: redraw it
        seen = trend_seconds();
        lv_obj_invalidate(strip_spark);
    }
    // Aligned only when it moves: aligning on every refresh would redraw
    // the text twice a refresh for nothing.
    static int32_t text_x = -1;
    if (text_x != x || lv_obj_get_width(strip_text) != w) {
        text_x = x;
        lv_obj_set_width(strip_text, w);
        lv_obj_align(strip_text, LV_ALIGN_LEFT_MID, x, 0);
    }
    char wr[128];
    lv_strlcpy(wr, text, sizeof wr);
    ui_wrap(wr, &ui_font_12, w);
    ui_set_text(strip_text, wr);
    // Under a popup the strip stays, updating, greyed and without its buttons.
    ui_show(strip_ok, ok && !ui_overlay_open());
    ui_show(strip_act, act && !ui_overlay_open());

}

// What the header shows, to set its colours only on a change; reset after
// a change of colour set (ui_set_dark), so the next refresh sets them.
static int slot_dim = -1, badge_kind = -2, uns_dim = -1;

lv_obj_t *ui_frame_screen(void) { return cur_scr; }

void ui_frame_refresh(void)
{
    int nf = seq_fault_count();
    seq_mode_t m = seq_mode();

    // Header: the same places on every screen (common HMI template): Power
    // on Home and Home elsewhere in the first slot, Back hidden on Home, the
    // first slot greyed under a popup.
    bool home = cur == &ui_scr_home;
    ui_show(pwr_btn, home);
    ui_show(home_btn, !home);
    ui_show(back_btn, !home || ui_overlay_open());
    int sd = (ui_overlay_open()) | (m != SEQ_IDLE ? 2 : 0);   // the power icon greyed while a mode runs
    if (slot_dim != sd) {
        slot_dim = sd;
        lv_obj_set_style_text_color(lv_obj_get_child(pwr_btn, 0), slot_dim ? UI_IDLE : lv_color_white(), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(home_btn, 0), (slot_dim & 1) ? UI_IDLE : lv_color_white(), 0);
    }
    // Home's title stays under a question, so Home's header is never
    // blank; a keypad's heading is its own title.
    ui_show(name_lbl, home && !ui_keypad_open());
    const char *ttl = ui_keypad_open() ? ui_keypad_head() : cur->title;
    ui_show(title_lbl, !home || ui_keypad_open());
    // The mode word in capitals: IDLE, PURGE, LOW TEMP,
    // HIGH TEMP, SAMPLE with a capital delta after it (Sample change), MANUAL, FAULT.
    const char *mode_txt = nf ? "FAULT" : m == SEQ_SAMPLE ? "SAMPLE \xCE\x94" : seq_mode_word(m);
    // The panel's colour: the mode's, red with a fault.
    int kind = nf ? -1 : (int)m;
    if (kind != badge_kind) {
        badge_kind = kind;
        lv_obj_set_style_bg_color(mode_lbl, nf ? UI_FAULT : ui_mode_color(m), 0);
        ui_set_color(mode_lbl, lv_color_white());
    }
    const int32_t mx = HDR_MODE_X;
    // Left of the mode panel: the unsaved icon.
    bool uns = cfg_unsaved() > 0;
    int32_t ux = mx - 48;
    ui_show(unsaved_btn, uns);
    if (uns) {
        if (lv_obj_get_x(unsaved_btn) != ux)
            lv_obj_set_x(unsaved_btn, ux);
        if (uns_dim != (ui_overlay_open())) {
            uns_dim = ui_overlay_open();
            ui_set_color(lv_obj_get_child(unsaved_btn, 0), uns_dim ? UI_IDLE : UI_YELLOW);
            lv_obj_set_style_border_color(unsaved_btn, uns_dim ? UI_IDLE : UI_YELLOW, 0);
        }
    }
    int32_t right = uns ? ux - 8 : mx - 8;
    static int32_t fit_right;
    static const char *fit_mode;
    static char fit_title[40];
    // Home's title: "Exchange gas controller" under the factory name (xGC),
    // else the name kept in the settings.
    static char named[CFG_NAME_LEN + 1] = "\x01";
    bool renamed = strcmp(named, cfg_name()) != 0;
    if (renamed) {
        char t[CFG_NAME_LEN + 16];
        lv_strlcpy(named, cfg_name(), sizeof named);
        lv_strlcpy(t, strcmp(named, cfg_factory_name()) == 0 ? "Exchange gas controller" : named, sizeof t);
        ui_set_text(name_lbl, t);
    }
    ui_set_text(mode_lbl, mode_txt);
    if (renamed || mode_txt != fit_mode || ((!home || ui_keypad_open()) && strcmp(ttl, fit_title) != 0) || right != fit_right) {
        fit_mode = mode_txt;
        fit_right = right;
        if (!home || ui_keypad_open()) {
            lv_strlcpy(fit_title, ttl, sizeof fit_title);
            ui_set_text(title_lbl, ttl);
            lv_obj_set_width(title_lbl, right - HDR_TITLE_X);
        }
        lv_obj_set_width(name_lbl, right - HDR_TITLE_X);
    }
    // STOP outlined in Idle (nothing to stop), red while a mode runs.
    bool op = m == SEQ_IDLE;
    if (op != lv_obj_has_state(stop_btn, LV_STATE_USER_2)) {
        if (op) lv_obj_add_state(stop_btn, LV_STATE_USER_2);
        else    lv_obj_remove_state(stop_btn, LV_STATE_USER_2);
    }

    // The screen's own line and Home's action, then the frame's priorities.
    act_cb = NULL;
    if (cur->refresh)
        cur->refresh();
    ui_fault_detail_refresh();   // over any screen, not only Events
    if (msg_until && (int32_t)(lv_tick_get() - msg_until) >= 0)
        msg_until = 0;
    // A new fault takes the strip at once: it ends a message, and closes the
    // keypad (which hides the strip); the entry is lost, the fault is seen.
    static int nf_seen;
    if (nf > nf_seen) {
        msg_until = 0;
        if (ui_keypad_open())
            ui_overlay_close();
        ui_wake();   // a new fault lights a dimmed screen
    }
    nf_seen = nf;
    // W-1, a gauge over range: under a fault and a message, over the
    // screen's own line, on every screen. It comes on as a fault does, but
    // leaves an entry in the keypad.
    const char *ovr = seq_over_range();
    static bool ovr_seen;
    if (ovr && !ovr_seen)
        ui_wake();
    ovr_seen = ovr != NULL;
    // The keypad uses the strip's row; an empty line (Home, idle) hides it.
    bool quiet = !msg_until && !nf && !ovr && !line_text[0];
    ui_show(strip, !(ui_overlay_open() && (ui_keypad_open() || ui_overlay_is_full())) && !quiet);
    char buf[96];
    seq_fault_t f;
    if (msg_until) {
        if (msg_plain)
            strip_draw(UI_STRIP_INFO, msg_icon, msg_text, false, false);
        else
            strip_draw(UI_STRIP_WARN, NULL, msg_text, msg_ok, false);
    } else if (seq_fault_get(0, &f)) {
        if (nf > 1)
            lv_snprintf(buf, sizeof buf, "%s %s (+%d)", f.tag, f.name, nf - 1);
        else
            lv_snprintf(buf, sizeof buf, "%s %s", f.tag, f.name);   // the detail on Events
        // Reset fault on every screen, not only where the status line is.
        // "Reset faults" with more than one: it resets every one it can.
        ui_strip_action(nf > 1 ? "Reset faults" : "Reset fault", NULL, ui_reset_fault_event);
        strip_draw(UI_STRIP_FAULT, NULL, buf, false, true);
    } else if (ovr) {
        // "W-1 PT-2 over range: above 1500 mb" ("PT-4 ... above 1200 mb");
        // with both gauges over, their names alone.
        if (strstr(ovr, " and "))
            lv_snprintf(buf, sizeof buf, "W-1 %s over range", ovr);
        else
            lv_snprintf(buf, sizeof buf, "W-1 %s over range: above %d mb", ovr, seq_over_range_top());
        strip_draw(UI_STRIP_CAUTION, NULL, buf, false, false);
    } else {
        strip_draw(line_kind, line_icon, line_text, false, act_cb != NULL);
    }
}

// Set when a popup closes: the fast timer redraws the frame within 0.1 s,
// so the strip and header lose their grey at once, not at the next 0.5 s
// refresh (Back from a pick list included).
static bool frame_due;

void ui_refresh_soon(void) { frame_due = true; }

/* What the network set: a set taken from the text port is a
 * NET event "Text port: ..."; the newest new one shows as a plain line for
 * 5 s, "Network: setpoint 15.0 mb". */
static void net_tick(void)
{
    static uint32_t seen;
    static bool started;
    uint32_t total = events_total();
    if (!started) {   // what was logged before the screens came up is not news
        started = true;
        seen = total;
        return;
    }
    if (total == seen)
        return;
    uint32_t d = total - seen;
    seen = total;
    for (uint32_t i = 0; i < d && i < 16; i++) {
        uint64_t age;
        const char *tag, *text;
        if (!events_get((int)i, &age, &tag, &text))
            break;
        if (strcmp(tag, "NET") != 0 || strncmp(text, "Text port: ", 11) != 0)
            continue;
        const char *what = strstr(text, ": ");
        if (strstr(text, " refused")) continue;   // nothing changed
        if (!what)
            continue;
        char t[96];
        lv_snprintf(t, sizeof t, "Network: %s", what + 2);
        ui_plain(t);
        ui_note(t);
        msg_net = true;
        return;   // the newest
    }
}

// A new fault, mode or step redraws the strip at the next 100 ms tick, not
// the 0.5 s refresh.
// The valves, the switches and the boards as the screens show them, and
// the event count: a change redraws the frame and the page at the next
// 100 ms tick, not at the 500 ms refresh.
static uint32_t io_sig(void)
{
    const io_state_t *io = io_state();
    return (uint32_t)out_pump_shown() | (uint32_t)out_pilot() << 2 | (uint32_t)io->dio_ok << 3 |
           (uint32_t)io->aio_ok << 4 | (uint32_t)io->psl << 5 | (uint32_t)io->zso << 6 | (uint32_t)io->zsc << 7 |
           (uint32_t)(uint16_t)out_helium_shown() << 8 | (events_total() & 0xFFu) << 24;
}

static void seq_watch(void)
{
    static int nf = -1, mode = -1;
    static char st[40], ovr[16];
    static uint32_t sig;
    char now[40];
    int f = seq_fault_count(), m = (int)seq_mode();
    const char *o = seq_over_range();
    const uint32_t g = io_sig();
    seq_step_text(now, sizeof now, false);
    if (f != nf || m != mode || g != sig || strcmp(o ? o : "", ovr) || strcmp(now, st)) {
        nf = f;
        mode = m;
        sig = g;
        lv_strlcpy(ovr, o ? o : "", sizeof ovr);
        lv_strlcpy(st, now, sizeof st);
        frame_due = true;
    }
}

static int off_kind;   // the OFF screen: 0 none, 2 off, 3 turning on (below)

static void fast_timer(lv_timer_t *t)
{
    (void)t;
    ui_clock_poll();
    net_tick();
    seq_watch();
    // STOP for any finger: a tap on STOP that LVGL does not follow (another
    // contact on the glass) stops as the button does.
    lv_area_t sa;
    lv_obj_get_coords(stop_btn, &sa);
    touch_watch(sa.x1, sa.y1, sa.x2, sa.y2);
    if (touch_watch_take() && !off_kind && !lv_obj_has_state(stop_btn, LV_STATE_PRESSED))
        stop_do();
    if (frame_due && !ui_overlay_open()) {
        frame_due = false;
        ui_frame_refresh();
    }
    if (cur->fast)
        cur->fast();
    if (ui_keypad_open())
        ui_keypad_tick();             // the keypad's present value follows the reading
}

/* Untouched: a keypad or question closes after
 * 60 s, as Cancel (not a question that needs an answer); a page goes back to Home after 10 min, except Trend (watched
 * from across the room). */
#define IDLE_POPUP_MS 60000u
#define IDLE_PAGE_MS  600000u

static void idle_check(void)
{
    uint32_t idle = lv_display_get_inactive_time(NULL);
    if (ui_overlay_open() && !ui_overlay_kept() && idle >= IDLE_POPUP_MS) {
        ui_overlay_close();
        return;
    }
    if (!ui_overlay_open() && cur != &ui_scr_home && cur != &ui_scr_trend && idle >= IDLE_PAGE_MS)
        ui_home();
}

// Seconds since power-up, past the 49.7 day wrap of lv_tick_get (the Up
// time card; from tick_ms, which does that).
uint32_t ui_uptime_s(void)
{
    return (uint32_t)(tick_ms() / 1000);
}

static void refresh_timer(lv_timer_t *t)
{
    (void)t;
    (void)ui_uptime_s();
    idle_check();
    ui_frame_refresh();
}

/* --------------------------------------------------------------------------
 * Screens
 * ------------------------------------------------------------------------ */

void ui_open(const ui_screen_t *s)
{
    if (cur == s)   // e.g. the strip's sparkline tapped on Trend
        return;
    if (!may_leave(3, s))
        return;
    if (cur != &ui_scr_home && cur != s && back_n < (int)(sizeof back_stack / sizeof back_stack[0]))
        back_stack[back_n++] = cur;
    open_screen(s);
}

static void open_screen(const ui_screen_t *s)
{
    ui_overlay_close();
    lv_obj_t *old = cur_scr;
    lv_obj_t *scr = ui_screen_new();
    cur = s;
    cur_scr = scr;
    strip_w = 343;
    s->build(scr);
    lv_screen_load(scr);
    if (old != home_scr)
        lv_obj_delete(old);
    msg_until = 0;
    ui_frame_refresh();
}

void ui_home(void)
{
    if (cur != &ui_scr_home)
        home_at = lv_tick_get();
    back_n = 0;
    ui_overlay_close();
    lv_obj_t *old = cur_scr;
    cur = &ui_scr_home;
    cur_scr = home_scr;
    strip_w = 343;
    lv_screen_load(home_scr);
    if (old != home_scr) {
        lv_obj_delete(old);
    }
    ui_frame_refresh();
}

bool ui_showing(const ui_screen_t *s) { return cur == s; }
const char *ui_screen_title(void) { return cur->title; }

/* The Power options question: Cancel, Restart, Shut down. Restart starts
 * the controller again (OFF, as every start); Shut down turns it off now,
 * both valves already shut in Idle. Greyed while a mode runs. */
static void shut_go(void)
{
    const char *why;
    if (!seq_shut_down("screen", &why))
        ui_msg(why);
}

static void shut_ask(void)
{
    ui_ask3("Power options\nBoth valves stay shut while the controller is off.", "Cancel", NULL, "Restart",
            ui_restart_now, "Shut down", shut_go);
}

void ui_shutdown_ask(void)
{
    if (seq_mode() != SEQ_IDLE) {
        ui_tell("Go to Idle first. STOP ends the mode.");
        return;
    }
    shut_ask();
}

/* --------------------------------------------------------------------------
 * Start-up, Shut down and OFF
 * ------------------------------------------------------------------------ */
/* Every start is OFF: from the first frame the OFF screen, black with a
 * grey power symbol and "Double tap to turn on" (ui_splash draws it until
 * ui_init puts the real one up). Turning on (the double tap, or TURN ON
 * from the text port) shows the logo on white (ui_img_logo.c, 314 x 160)
 * with the rounded bar, which stutters on purpose, then Home. Turned on in
 * the I/O boards' start-up wait (io.c, at most 10 s from power-up), the bar
 * stops at SPL_WAIT_PCT with "Connecting to the I/O boards" under it until
 * the wait is over. */
#define SPL_BAR_X 130
#define SPL_BAR_W 220
#define SPL_WAIT_PCT 90
#define OFF_TAP_MS 600
// Light enough to see on black, still grey.
#define OFF_GREY   lv_color_hex(0xA9B4C0)
#define OFF_TEXT   lv_color_hex(0xD3D9E0)

static lv_obj_t *splash_scr;

const char *ui_fw_text(void)
{
    // "<version>, built 17/11/26" from the compiler's "Nov 17 2026" (DD/MM/YY).
    static char t[32];
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *d = __DATE__;
    int mon = 0;
    for (int i = 0; i < 12; i++)
        if (strncmp(d, months + 3 * i, 3) == 0)
            mon = i + 1;
    lv_snprintf(t, sizeof t, "%s, built %02d/%02d/%.2s", XGC_FW_VERSION, atoi(d + 4), mon, d + 9);
    return t;
}

// The start-up bar at y: a track with a thin blue-grey edge and a fill
// from light to deep blue. Returns the fill.
static lv_obj_t *bar_new(lv_obj_t *s, int32_t y, lv_color_t track)
{
    lv_obj_t *t = ui_box(s);
    lv_obj_set_pos(t, SPL_BAR_X, y);
    lv_obj_set_size(t, SPL_BAR_W, 14);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(t, track, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, lv_color_hex(0x8C9CB8), 0);
    lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);
    lv_obj_t *f = ui_box(t);
    lv_obj_set_pos(f, 0, 0);   // children start inside the edge
    lv_obj_set_height(f, 12);
    lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(f, lv_color_hex(0x8FD8FF), 0);
    lv_obj_set_style_bg_grad_color(f, lv_color_hex(0x0B5BC4), 0);
    lv_obj_set_style_bg_grad_dir(f, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_radius(f, LV_RADIUS_CIRCLE, 0);
    return f;
}

static void bar_set(lv_obj_t *f, int pct)
{
    int32_t w = (SPL_BAR_W - 2) * pct / 100;   // inside the 1 px edge
    lv_obj_set_width(f, w < 12 ? 12 : w);
    lv_obj_set_style_opa(f, pct > 0 ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}

// The power symbol, drawn: an arc open at the top, a bar through the gap.
static void power_icon(lv_obj_t *s, int32_t cx, int32_t cy, int32_t d, lv_color_t c)
{
    lv_obj_t *a = lv_arc_create(s);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(a, d, d);
    lv_obj_set_pos(a, cx - d / 2, cy - d / 2);
    lv_arc_set_bg_angles(a, 305, 235);
    lv_arc_set_angles(a, 0, 0);
    lv_obj_set_style_arc_width(a, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, c, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(a, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_pad_all(a, 0, LV_PART_KNOB);
    lv_obj_set_style_bg_opa(a, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(a, 0, 0);
    lv_obj_t *l = ui_box(s);
    lv_obj_set_size(l, 6, d / 2 + 4);
    lv_obj_set_pos(l, cx - 3, cy - d / 2 - 6);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(l, c, 0);
    lv_obj_set_style_radius(l, 3, 0);
}

// The OFF look on s: black, the power symbol, the double tap line.
static void off_draw(lv_obj_t *s)
{
    lv_obj_set_style_bg_color(s, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    power_icon(s, 240, 112, 64, OFF_GREY);
    ui_label(s, 0, 176, 480, &ui_font_16, OFF_TEXT, LV_TEXT_ALIGN_CENTER, "Double tap to turn on");
}

// From the first frame until ui_init: the OFF screen.
void ui_splash(void)
{
    lv_obj_t *s = splash_scr = lv_screen_active();
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    off_draw(s);
    lv_refr_now(NULL);
}

/* OFF: the screen looks switched off and is the power button. Two taps
 * anywhere within OFF_TAP_MS turn it on (double tap), the logo and the
 * stuttering bar, then Home; TURN ON from the text port shows the same.
 * On lv_layer_sys, over the frame and any popup; follows seq_off(). While
 * OFF the backlight goes dark 30 s after the last touch (bl_apply). */
static lv_obj_t *off_scr, *off_fill, *off_step;
static lv_timer_t *on_tmr;    // turning on: the bar, every 30 ms
static int on_pct, on_hold;   // turning on: the bar, ticks left to pause
static uint32_t on_seed;
static uint32_t off_tap_ms;   // OFF: the first tap, 0 none

static void off_close(void)
{
    if (on_tmr) {
        lv_timer_delete(on_tmr);
        on_tmr = NULL;
    }
    if (off_scr)
        lv_obj_delete(off_scr);
    off_scr = off_fill = off_step = NULL;
    off_kind = 0;
    off_tap_ms = 0;
    frame_due = true;
}

static lv_obj_t *off_layer(lv_color_t bg, int kind)
{
    if (off_scr)
        lv_obj_delete(off_scr);
    off_fill = off_step = NULL;
    off_kind = kind;
    lv_obj_t *o = ui_box(lv_layer_sys());
    lv_obj_set_pos(o, 0, 0);
    lv_obj_set_size(o, 480, 272);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);   // nothing under it is touched
    return off_scr = o;
}

// Turning on, every 30 ms: a tick pauses 90 to 360 ms (1 in 10), jumps 8 to
// 17 % (2 in 10) or creeps 2 to 6 %; full, a 300 ms beat, then Home. About
// 1.3 s, at most about 2.5 s, longer while the I/O boards start.
static void on_tick(lv_timer_t *t)
{
    (void)t;
    const bool wait = !io_state()->started;
    if (off_step && lv_obj_has_flag(off_step, LV_OBJ_FLAG_HIDDEN) == wait)
        ui_show(off_step, wait);
    if (wait && on_pct >= SPL_WAIT_PCT)
        return;
    if (on_hold > 0) {
        on_hold--;
        if (on_pct >= 100 && on_hold == 0) {
            off_close();
            // Disable valve switches, saved On: said once on the strip.
            if (cfg_reeds_off())
                ui_msg("Valve switches disabled");
        }
        return;
    }
    uint32_t r = on_seed;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    on_seed = r;
    switch (r % 10) {
    case 0: on_hold = 3 + (int)((r >> 8) % 10); return;
    case 1:
    case 2: on_pct += 8 + (int)((r >> 8) % 10); break;
    default: on_pct += 2 + (int)((r >> 8) % 5); break;
    }
    if (wait && on_pct > SPL_WAIT_PCT)
        on_pct = SPL_WAIT_PCT;
    if (on_pct >= 100) {
        on_pct = 100;
        on_hold = 10;
    }
    bar_set(off_fill, on_pct);
}

static void off_show_on(void)
{
    lv_obj_t *s = off_layer(lv_color_white(), 3);
    LV_IMAGE_DECLARE(ui_img_logo);
    lv_obj_t *img = lv_image_create(s);
    lv_image_set_src(img, &ui_img_logo);
    lv_obj_align(img, LV_ALIGN_TOP_MID, 0, 30);
    off_fill = bar_new(s, 206, lv_color_hex(0xE6E8EC));
    on_pct = on_hold = 0;
    bar_set(off_fill, 0);
    // Seeded from the clock so each turn-on looks different.
    on_seed = lv_tick_get() | 1;
    for (const char *c = rtclock_iso(); *c; c++)
        on_seed = on_seed * 31 + (uint8_t)*c;
    if (!on_seed)
        on_seed = 1;
    ui_label(s, 0, 252, 470, &ui_font_12, lv_color_hex(0x9AA6B4), LV_TEXT_ALIGN_RIGHT, ui_fw_text());
    off_step = ui_label(s, 0, 226, 480, &ui_font_16, lv_color_hex(0x5A6878), LV_TEXT_ALIGN_CENTER,
                        "Connecting to the I/O boards");
    ui_show(off_step, !io_state()->started);
    if (!on_tmr)
        on_tmr = lv_timer_create(on_tick, 30, NULL);
}

// A tap on the OFF screen: the second within OFF_TAP_MS turns it on.
static void off_tap(lv_event_t *e)
{
    (void)e;
    uint32_t now = lv_tick_get();
    if (!off_tap_ms || lv_tick_diff(now, off_tap_ms) > OFF_TAP_MS) {
        off_tap_ms = now ? now : 1;
        return;
    }
    off_tap_ms = 0;
    if (seq_turn_on("screen"))
        off_show_on();
}

static void off_show_off(void)
{
    lv_obj_t *s = off_layer(lv_color_black(), 2);
    lv_obj_add_event_cb(s, off_tap, LV_EVENT_PRESSED, NULL);
    off_draw(s);
    off_tap_ms = 0;
}

/* Backlight, rated 20,000 to 40,000 h, kept dim when nobody looks:
 * - 10 % after 10 min with no touch. The touch that brightens it does
 *   nothing else (it reaches no button) until the finger lifts, except on
 *   STOP, which always stops. A new fault and any message or network set
 *   brighten it too.
 * - Off while OFF, 30 s after the last touch (or the power-up). A tap lights
 *   it and counts as the first tap of the double tap.
 * Full again on every touch. The level is the SSD1963's PWM. */
#define BL_FULL    255
#define BL_DIM     26                       // 10 %
#define BL_IDLE_MS (10u * 60u * 1000u)      // no touch for 10 min: dim
#define BL_OFF_MS  30000u                   // OFF: dark 30 s after the last touch
void lv_port_disp_backlight(uint8_t level);   // lib/board/display_lvgl.c
static uint8_t bl_level = BL_FULL;          // the board lights it at full (lv_port_disp_light)
static bool bl_swallow;                     // the touch that brightened it: not passed on until lifted
static lv_indev_read_cb_t bl_read_prev;

static void bl_apply(void)
{
    uint32_t idle = lv_display_get_inactive_time(NULL);
    uint8_t want = off_kind == 2 ? (idle < BL_OFF_MS ? BL_FULL : 0) : idle < BL_IDLE_MS ? BL_FULL : BL_DIM;
    if (want != bl_level) {
        bl_level = want;
        lv_port_disp_backlight(want);
    }
}

void ui_wake(void)
{
    if (off_kind == 2)
        return;   // OFF: only a touch lights it
    lv_display_trigger_activity(NULL);
    bl_apply();
}

// Every touch reading: a press on the dimmed screen brightens it and is
// held back from LVGL until the finger lifts, except on STOP.
static void bl_read(lv_indev_t *in, lv_indev_data_t *d)
{
    bl_read_prev(in, d);
    if (d->state != LV_INDEV_STATE_PRESSED) {
        bl_swallow = false;
        return;
    }
    bool stop = d->point.x >= 361 && d->point.x < 470 && d->point.y >= 216 && d->point.y < 264;
    if (bl_level == BL_DIM && off_kind != 2 && !stop)
        bl_swallow = true;
    lv_display_trigger_activity(NULL);
    bl_apply();
    if (bl_swallow)
        d->state = LV_INDEV_STATE_RELEASED;
}

// Every 100 ms: the OFF screen follows seq_off().
static void off_timer(lv_timer_t *t)
{
    (void)t;
    if (off_kind == 3)
        return;   // turning on: on_tick closes it
    int want = seq_off() ? 2 : 0;
    if (want != off_kind) {
        if (want == 2) {
            // Popups close and the screens go back to Home under it, where
            // they come back on.
            if (cur != &ui_scr_home)
                ui_home();
            ui_overlay_close();
            off_show_off();
        } else if (seq_turned_on_net()) {
            // Turned on over the text port: the logo and bar, as after the
            // double tap, at full light.
            off_show_on();
            ui_wake();
        } else
            off_close();
    }
    bl_apply();   // every 100 ms: dim, or dark while OFF
}

void ui_set_dark(bool on)
{
    if (on == ui_dark)
        return;
    ui_dark = on;
    if (!home_scr)   // before ui_init: the saved setting at start-up
        return;
    ui_overlay_close();
    uikit_restyle();
    lv_obj_report_style_change(NULL);
    lv_obj_set_style_bg_color(hdr, UI_HEAD, 0);
    stop_colors();
    slot_dim = uns_dim = act_fault = -1;
    badge_kind = -2;
    shape_col = lv_color_hex(0x123456);   // the strip's drawn icon: set again
    // Home (kept) and the page up are built again, new before old as
    // open_screen does. Only Menu calls this, so a page that does
    // something when deleted (Valves ends Manual) is never up here.
    lv_obj_t *old_home = home_scr, *old = cur_scr;
    home_scr = ui_screen_new();
    ui_scr_home.build(home_scr);
    lv_obj_t *scr = home_scr;
    if (cur != &ui_scr_home) {
        scr = ui_screen_new();
        cur->build(scr);
    }
    cur_scr = scr;
    lv_screen_load(scr);
    lv_obj_delete(old_home);
    if (old != old_home)
        lv_obj_delete(old);
    ui_frame_refresh();
}

/* Pressures in exponent form ("2.00E-2"): the E a size smaller than the
 * digits. The number fonts, and ui_set_16 for settings, give no E, so it
 * comes from the next font down (their fallback), set on the digits'
 * baseline. */
typedef bool (*glyph_dsc_fn)(const lv_font_t *, lv_font_glyph_dsc_t *, uint32_t, uint32_t);
static glyph_dsc_fn num_dsc, set_dsc;
lv_font_t ui_set_16;

static bool read_glyph_dsc(const lv_font_t *f, lv_font_glyph_dsc_t *d, uint32_t letter, uint32_t next)
{
    return letter != 'E' && num_dsc(f, d, letter, next);
}

static bool set_glyph_dsc(const lv_font_t *f, lv_font_glyph_dsc_t *d, uint32_t letter, uint32_t next)
{
    return letter != 'E' && set_dsc(f, d, letter, next);
}

static void small_e(void)
{
    static const struct { lv_font_t *num; const lv_font_t *small; } e[] = {
        { &ui_num_16, &ui_font_12 }, { &ui_num_26, &ui_font_16 }, { &ui_num_40, &ui_font_26 },
    };
    num_dsc = ui_num_16.get_glyph_dsc;
    for (unsigned i = 0; i < sizeof e / sizeof e[0]; i++) {
        e[i].num->get_glyph_dsc = read_glyph_dsc;
        e[i].num->fallback = e[i].small;
    }
    ui_set_16 = ui_font_16;
    set_dsc = ui_font_16.get_glyph_dsc;
    ui_set_16.get_glyph_dsc = set_glyph_dsc;
    ui_set_16.fallback = &ui_font_12;
}

void ui_init(void)
{
    ui_dark = cfg_dark();   // the saved colours (cfg_init loads them)
    uikit_init();
    small_e();
    home_scr = ui_screen_new();
    cur_scr = home_scr;
    ui_scr_home.build(home_scr);
    build_frame();
    lv_screen_load(home_scr);
    if (splash_scr) {
        lv_obj_delete(splash_scr);
        splash_scr = NULL;
    }
    ui_frame_refresh();
    off_timer(NULL);   // OFF at start: its screen before Home is drawn
    lv_timer_create(refresh_timer, 500, NULL);
    lv_timer_create(fast_timer, 100, NULL);
    lv_timer_create(off_timer, 100, NULL);
    // Drags start after 3 px, not LVGL's 10, so Help follows the finger sooner.
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        lv_indev_set_scroll_limit(in, 3);
        if (!bl_read_prev && lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) {   // the touch screen
            bl_read_prev = lv_indev_get_read_cb(in);
            lv_indev_set_read_cb(in, bl_read);
        }
    }
}
