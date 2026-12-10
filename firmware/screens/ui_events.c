#include <string.h>

#include "lvgl.h"
#include "xgc_config.h"
#include "tick.h"
#include "events.h"
#include "io.h"
#include "rpt200.h"
#include "gauges.h"
#include "outputs.h"
#include "seq.h"
#include "link.h"
#if XGC_LINK_ETHERNET
#include "ethlink.h"
#endif
#include "cfg.h"
#include "ui.h"
#include "fixed.h"

/* --------------------------------------------------------------------------
 * Events (with the fault detail) and Diagnostics: the xGC faults and I/O.
 * ------------------------------------------------------------------------ */

static void reset_cb(lv_event_t *e)
{
    (void)e;
    char t[96];
    if (ui_reset_faults(t, sizeof t))
        ui_msg(t);
}

/* --------------------------------------------------------------------------
 * Events
 * ------------------------------------------------------------------------ */
#define LOG_ROWS 40
#define EV_ROWS (LOG_ROWS + 8)   // the latched faults (up to 7) over the events
static struct {
    lv_obj_t *reset, *box, *rows, *page[2];
    int nf;                   // faults shown
    char sig[64];             // their tags, to rebuild on change
    uint32_t log_total;
    int detail;               // fault shown in the detail, -1 none
    lv_obj_t *d_title, *d_when, *d_cap[4], *d_text[4], *d_next, *d_reset;
    char d_msg[96];           // what the detail's Reset did, in its Reset when row
    int pressed;              // the fault row under the finger, -1 none
} fp = { .detail = -1, .pressed = -1, .nf = -1 };

/* The list: one card, a row each, newest first, the
 * latched faults on top in red with a chevron (a tap opens the detail).
 * A row is the time and tag in 12 px over the text in 16 px, wrapped, with
 * a rule under it. Drawn on one object from these copies, not a label per
 * row, to keep the LVGL heap small. */
typedef struct {
    uint64_t at;             // tick_ms() when it happened
    int16_t y, h;
    int8_t fault;            // the fault's index, -1 an event
    char tag[8];
    char text[104];
} ev_row_t;
static ev_row_t ev_rows[EV_ROWS];
static int ev_n;
#define EV_TEXT_W 319
#define EV_FAULT_W 300       // room for the chevron
#define EV_TOP 3             // the time line from the row's top
#define EV_TEXT_Y 18         // the text from the row's top
#define EV_GAP 6             // under the text, then the rule

typedef struct {
    const char *tag, *happened, *controller, *check, *reset;
} fault_help_t;

static const fault_help_t fault_help[] = {
    // xGC faults. The Cause row is the fault's own detail
    // line; these are the rest.
    { "F-1", "An I/O board stopped answering or reported a pump valve output fault.",
      "Both valves off, Idle. A board that stops answering is set up again every 2 s.",
      "Both I/O boards are seated. For an output fault, the 24 V field supply and pilot valve wiring.",
      "Once both boards answer and the output fault has cleared." },
    { "F-2", "A gauge signal is outside 0.5 to 9.5 V for 1 s, or the RPT 200 gave no good reply for 1.75 s: the "
             "gauge is unplugged, off or failed.",
      "Both valves off, Idle.",
      "The gauge, its cable and supply; an RPT 200's address switch at 1. Gauges shows the volts (0.5 to "
      "9.5 V is in range) or its reply.",
      "Once both gauge signals are back in range." },
    { "F-3", "The helium supply switch PSL-1 opened for 2 s while a mode ran.",
      "Both valves off, Idle. The pump valve shuts by its spring.",
      "The helium cylinder, its regulator and the supply switch PSL-1.",
      "Once PSL-1 closes again." },
    { "F-4", "The pump valve's reed switches did not show the position it was sent to.",
      "Both valves off, Idle.",
      "The helium actuation supply, the pilot valve and the reed switches ZSO-1 and ZSC-1 (Valves control, Open / shut switch).",
      "Any time." },
    { "F-5", "One of the three pump alarms, each with its own level and time (Menu, Pump settings): the pump "
             "line above its level with the pump valve shut; a pump-down that stopped falling above the pumping "
             "down level; or, once pumped down, the sample space or the pump line above the pumped down level.",
      "Both valves off, Idle.",
      "That the pump is running, then the pump line, the sample space and their fittings for leaks.",
      "Once the pump line is at or below the pump line alarm level (Menu, Pump settings)." },
};

static const fault_help_t *help_for(const char *tag)
{
    for (size_t i = 0; i < sizeof fault_help / sizeof fault_help[0]; i++)
        if (strcmp(fault_help[i].tag, tag) == 0)
            return &fault_help[i];
    return &fault_help[0];
}

static void detail_fill(void)
{
    seq_fault_t f;
    int n = seq_fault_count();
    if (fp.detail >= n)
        fp.detail = n - 1;
    if (fp.detail < 0 || !seq_fault_get(fp.detail, &f)) {
        ui_overlay_close();
        fp.detail = -1;
        return;
    }
    const fault_help_t *h = help_for(f.tag);
    char buf[160], w[24];
    lv_snprintf(buf, sizeof buf, "%s", ui_when_dated(w, sizeof w, f.age_ms));
    ui_set_text(fp.d_when, buf);
    // The title in the room left of the time: at 16 px, or 12 px on the
    // time's line when it does not fit (a long fault title).
    lv_point_t sw, st;
    lv_text_get_size(&sw, buf, &ui_font_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int32_t room = 270 + 178 - sw.x - 8 - 12;   // from 12 to 8 px before the time (right edge 270 + 178)
    lv_snprintf(buf, sizeof buf, "%s  %s", f.tag, f.name);
    lv_text_get_size(&st, buf, &ui_font_16, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_font_t *tf = st.x <= room ? &ui_font_16 : &ui_font_12;
    if (lv_obj_get_style_width(fp.d_title, 0) != room)
        lv_obj_set_width(fp.d_title, room);
    if (lv_obj_get_style_text_font(fp.d_title, 0) != tf) {
        lv_obj_set_style_text_font(fp.d_title, tf, 0);
        lv_obj_set_y(fp.d_title, tf == &ui_font_16 ? 6 : 8);
    }
    ui_set_text(fp.d_title, buf);
    lv_strlcpy(buf, f.text[0] ? f.text : h->happened, sizeof buf);
    ui_mb(buf);
    ui_set_text(fp.d_text[0], buf);
    ui_set_text(fp.d_text[1], h->controller);
    ui_set_text(fp.d_text[2], h->check);
    // When it can be reset, and whether it can be now. After a Reset that
    // left a fault, what the Reset did, until its cause has gone.
    if (f.can_reset)
        fp.d_msg[0] = '\0';
    if (fp.d_msg[0])
        lv_strlcpy(buf, fp.d_msg, sizeof buf);
    else if (strcmp(h->reset, "Any time.") != 0)
        lv_snprintf(buf, sizeof buf, "%s%s", h->reset, f.can_reset ? " Possible now." : " Not possible yet.");
    else
        lv_strlcpy(buf, h->reset, sizeof buf);
    ui_set_text(fp.d_text[3], buf);
    // The rows under one another, each as high as its text.
    int32_t y = 30;
    for (int k = 0; k < 4; k++) {
        lv_obj_update_layout(fp.d_text[k]);
        if (lv_obj_get_y(fp.d_text[k]) != y) {
            lv_obj_set_y(fp.d_text[k], y);
            lv_obj_set_y(fp.d_cap[k], y);
        }
        y += lv_obj_get_height(fp.d_text[k]) + 4;
    }
    lv_snprintf(buf, sizeof buf, "%d of %d", fp.detail + 1, n);
    ui_btn_text(fp.d_next, "Next fault", buf);
    ui_btn_enable(fp.d_next, n > 1);
    ui_btn_text(fp.d_reset, n > 1 ? "Reset faults" : "Reset fault", NULL);
}

static void d_next_cb(lv_event_t *e)
{
    (void)e;
    int n = seq_fault_count();
    if (n > 1) {
        fp.detail = (fp.detail + 1) % n;
        fp.d_msg[0] = '\0';
        detail_fill();
    }
}

static void d_reset_cb(lv_event_t *e)
{
    (void)e;
    // What stays says so in the detail: "Not reset: the
    // cause is still present.", or with another fault reset "F-3 reset. F-2
    // not reset: cause still present".
    char t[96];
    if (ui_reset_faults(t, sizeof t)) {
        if (strstr(t, " reset. "))
            lv_snprintf(fp.d_msg, sizeof fp.d_msg, "%s.", t);
        else
            lv_strlcpy(fp.d_msg, "Not reset: the cause is still present.", sizeof fp.d_msg);
    }
    if (seq_fault_count())
        detail_fill();
    else {
        ui_overlay_close();
        fp.detail = -1;
    }
}

static void d_close_cb(lv_event_t *e)
{
    (void)e;
    ui_overlay_close();
    fp.detail = -1;
}

// The detail closes in many ways (Close, Reset, Back, Home, or another
// overlay such as a question replacing it): its labels go with it.
static void detail_deleted(lv_event_t *e)
{
    (void)e;
    fp.detail = -1;
}

static void detail_open(int i)
{
    lv_obj_t *o = ui_overlay_full();   // its buttons sit in the strip's row
    fp.detail = i;
    fp.d_msg[0] = '\0';
    lv_obj_add_event_cb(o, detail_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_t *c = ui_card(o, 10, 8, 460, 160);
    fp.d_title = ui_label(c, 12, 6, 258, &ui_font_16, UI_FAULT, LV_TEXT_ALIGN_LEFT, "");
    fp.d_when = ui_label(c, 270, 8, 178, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_RIGHT, "");
    static const char *const caps[4] = { "Cause", "Controller", "Check", "Reset when" };
    for (int k = 0; k < 4; k++) {
        fp.d_cap[k] = ui_label(c, 12, 30 + k * 32, 84, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, caps[k]);
        fp.d_text[k] = ui_label(c, 98, 30 + k * 32, 350, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
        lv_label_set_long_mode(fp.d_text[k], LV_LABEL_LONG_WRAP);
    }
    fp.d_next = ui_btn(o, 10, 176, 109, 48, UI_SECONDARY, "Next fault", d_next_cb, NULL);
    fp.d_reset = ui_btn(o, 127, 176, 109, 48, UI_PRIMARY, "Reset fault", d_reset_cb, NULL);
    ui_btn(o, 244, 176, 109, 48, UI_SECONDARY, "Close", d_close_cb, NULL);
    detail_fill();
}

// From the strip on any screen: a tap on the fault text.
void ui_fault_detail(void)
{
    if (seq_fault_count())
        detail_open(0);
}

// The open detail follows the faults on whatever screen it is over (the
// frame's refresh): Reset when, the faults left, closed once none is.
void ui_fault_detail_refresh(void)
{
    if (fp.detail >= 0)
        detail_fill();
}

// A tap on a fault row opens its detail.
static void rows_click(lv_event_t *e)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(fp.rows, &a);
    int32_t y = p.y - a.y1;
    for (int i = 0; i < ev_n; i++)
        if (y >= ev_rows[i].y && y < ev_rows[i].y + ev_rows[i].h) {
            if (ev_rows[i].fault >= 0)
                detail_open(ev_rows[i].fault);
            return;
        }
    (void)e;
}

// A fault row darkens under the finger.
static void rows_press(lv_event_t *e)
{
    int was = fp.pressed;
    fp.pressed = -1;
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        lv_point_t p;
        lv_indev_get_point(lv_indev_active(), &p);
        lv_area_t a;
        lv_obj_get_coords(fp.rows, &a);
        int32_t y = p.y - a.y1;
        for (int i = 0; i < ev_n; i++)
            if (ev_rows[i].fault >= 0 && y >= ev_rows[i].y && y < ev_rows[i].y + ev_rows[i].h)
                fp.pressed = i;
    }
    if (was != fp.pressed)
        lv_obj_invalidate(fp.rows);
}

static void rows_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(fp.rows, &a);
    uint64_t now = tick_ms();
    for (int i = 0; i < ev_n; i++) {
        const ev_row_t *r = &ev_rows[i];
        int32_t y = a.y1 + r->y;
        char head[48], w[24];
        lv_snprintf(head, sizeof head, "%s   %s", ui_when_dated(w, sizeof w, now - r->at), r->tag);
        if (i == fp.pressed) {
            lv_draw_rect_dsc_t pr;
            lv_draw_rect_dsc_init(&pr);
            pr.bg_color = UI_PRESS;
            lv_area_t pa = { a.x1 - 12, y, a.x1 + EV_TEXT_W + 11, y + r->h - 2 };
            lv_draw_rect(layer, &pr, &pa);
        }
        lv_draw_label_dsc_t d;
        lv_draw_label_dsc_init(&d);
        d.font = &ui_num_12;   // tabular digits: the tags line up
        d.color = UI_MUTED;
        d.text = head;
        d.text_local = 1;
        lv_area_t t = { a.x1, y + EV_TOP, a.x1 + EV_TEXT_W, y + EV_TOP + 15 };
        if (r->tag[0])
            lv_draw_label(layer, &d, &t);
        lv_draw_label_dsc_init(&d);
        d.font = &ui_font_16;
        d.color = r->fault >= 0 ? UI_FAULT : UI_TEXT;
        d.text = r->text;
        d.text_local = 1;
        int32_t tw = r->fault >= 0 ? EV_FAULT_W : EV_TEXT_W;
        lv_area_t x = { a.x1, y + EV_TEXT_Y, a.x1 + tw - 1, y + r->h - EV_GAP };
        lv_draw_label(layer, &d, &x);
        if (r->fault >= 0) {
            lv_draw_label_dsc_init(&d);
            d.font = &lv_font_montserrat_14;
            d.color = UI_CHEV;   // 12 px from the card's edge, as every chevron
            d.text = LV_SYMBOL_RIGHT;
            lv_area_t c = { a.x1 + EV_TEXT_W - 8, y + r->h / 2 - 8, a.x1 + EV_TEXT_W + 4, y + r->h / 2 + 8 };
            lv_draw_label(layer, &d, &c);
        }
        if (i + 1 < ev_n) {
            lv_draw_rect_dsc_t rd;
            lv_draw_rect_dsc_init(&rd);
            rd.bg_color = UI_GRID;
            lv_area_t l = { a.x1, y + r->h - 1, a.x1 + EV_TEXT_W - 1, y + r->h - 1 };
            lv_draw_rect(layer, &rd, &l);
        }
    }
}

static void faults_reset_cb(lv_event_t *e)
{
    if (ui_btn_disabled(e)) {
        ui_msg("No fault to reset");
        return;
    }
    reset_cb(e);
}

// Events Up / Down, as on Help: on press, repeating while held, greyed at
// the ends. The list itself does not drag.
static void log_buttons(void)
{
    lv_obj_update_layout(fp.box);
    ui_btn_enable(fp.page[0], lv_obj_get_scroll_top(fp.box) > 0);
    ui_btn_enable(fp.page[1], lv_obj_get_scroll_bottom(fp.box) > 0);
}

static void log_page(lv_event_t *e)
{
    if (ui_btn_disabled(e))
        return;
    int32_t dir = lv_event_get_user_data(e) ? 1 : -1;
    int32_t room = dir > 0 ? lv_obj_get_scroll_bottom(fp.box) : lv_obj_get_scroll_top(fp.box);
    int32_t d = room < 48 ? room : 48;   // three lines
    if (d > 0)
        lv_obj_scroll_by(fp.box, 0, -dir * d, LV_ANIM_OFF);
    log_buttons();
}

static void faults_build(lv_obj_t *scr)
{
    memset(&fp, 0, sizeof fp);
    fp.detail = -1;
    fp.pressed = -1;
    fp.nf = -1;
    ev_n = 0;
    lv_obj_t *card = ui_card(scr, 10, 48, 343, 160);
    lv_obj_t *box = lv_obj_create(card);
    lv_obj_remove_style_all(box);
    lv_obj_set_pos(box, 12, 2);
    lv_obj_set_size(box, 327, 156);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_MOMENTUM |
                            LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(box, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(box, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(box, UI_IDLE, LV_PART_SCROLLBAR);
    fp.box = box;
    fp.rows = lv_obj_create(box);
    lv_obj_remove_style_all(fp.rows);
    lv_obj_set_pos(fp.rows, 0, 0);
    lv_obj_set_size(fp.rows, EV_TEXT_W, 10);
    lv_obj_add_flag(fp.rows, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(fp.rows, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_event_cb(fp.rows, rows_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(fp.rows, rows_click, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(fp.rows, rows_press, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(fp.rows, rows_press, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(fp.rows, rows_press, LV_EVENT_PRESS_LOST, NULL);
    fp.reset = ui_btn(scr, 361, 48, 109, 48, UI_PRIMARY, "Reset fault", faults_reset_cb, NULL);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = ui_btn(scr, 361, i ? 160 : 104, 109, 48, UI_SECONDARY, "", NULL, NULL);
        ui_btn_arrow(b, !i);
        lv_obj_add_event_cb(b, log_page, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, log_page, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(intptr_t)i);
        fp.page[i] = b;
    }
    fp.log_total = (uint32_t)-1;
}

// One row's place and height: the text wrapped to its width.
static void row_add(int fault, uint64_t age, const char *tag, const char *text, int32_t *y)
{
    if (ev_n >= EV_ROWS)
        return;
    ev_row_t *r = &ev_rows[ev_n++];
    r->fault = (int8_t)fault;
    r->at = tick_ms() - age;
    lv_strlcpy(r->tag, tag, sizeof r->tag);
    lv_strlcpy(r->text, text, sizeof r->text);
    // What only the text port needs is dropped. Lines break between words,
    // a number stays with its unit ("1.00E-3 mb" never split).
    ui_plain(r->text);
    ui_mb(r->text);
    ui_dates(r->text);
    ui_wrap(r->text, &ui_font_16, fault >= 0 ? EV_FAULT_W : EV_TEXT_W);
    lv_point_t sz;
    lv_text_get_size(&sz, r->text, &ui_font_16, 0, 0, fault >= 0 ? EV_FAULT_W : EV_TEXT_W, LV_TEXT_FLAG_NONE);
    r->y = (int16_t)*y;
    r->h = (int16_t)(EV_TEXT_Y + sz.y + EV_GAP);
    *y += r->h;
}

// Rebuilt when a fault latches or clears or an event is logged.
static void faults_list(void)
{
    char sig[64] = "";
    seq_fault_t f;
    int n = seq_fault_count();
    for (int i = 0; i < n && seq_fault_get(i, &f); i++) {
        size_t len = strlen(sig);
        lv_snprintf(sig + len, sizeof sig - len, "%s ", f.tag);
    }
    uint32_t total = events_total();
    if (n == fp.nf && strcmp(sig, fp.sig) == 0 && total == fp.log_total)
        return;
    fp.nf = n;
    fp.log_total = total;
    lv_strlcpy(fp.sig, sig, sizeof fp.sig);
    ev_n = 0;
    int32_t y = 0;
    for (int i = 0; i < n && seq_fault_get(i, &f); i++)
        row_add(i, f.age_ms, f.tag, f.text, &y);
    for (int i = 0; i < LOG_ROWS; i++) {
        uint64_t age;
        const char *tag, *text;
        if (!events_get(i, &age, &tag, &text))
            break;
        row_add(-1, age, tag, text, &y);
    }
    if (!ev_n) {
        row_add(-1, 0, "", "No events yet", &y);
    } else if (events_count() > LOG_ROWS) {
        // The log keeps 100 (lib/events); the page lists the newest
        // LOG_ROWS of them. The rest are read with EVENT? on the text port.
        row_add(-1, 0, "", "More on the text port: EVENT? 100", &y);
    }
    lv_obj_set_height(fp.rows, y > 10 ? y : 10);
    lv_obj_invalidate(fp.rows);
    log_buttons();
}

static void faults_refresh(void)
{
    faults_list();
    lv_obj_invalidate(fp.rows);   // the times move on
    ui_btn_enable(fp.reset, seq_fault_count() > 0);
    int n = seq_fault_count();
    ui_btn_text(fp.reset, n > 1 ? "Reset faults" : "Reset fault", NULL);
    ui_status_line();   // a latched fault takes the strip with its own line
}

const ui_screen_t ui_scr_faults = { "Events", faults_build, faults_refresh, NULL, NULL };

/* --------------------------------------------------------------------------
 * Diagnostics: every I/O channel's volts, by board, and the controller's up
 * time, network and RS-485. A card per board, the two the same width, a
 * row per channel (its letter or number, the tag it is wired to, a symbol
 * for in or out, the volts to two places):
 *   Analog I/O             Digital I/O           Up time
 *   A FV-1  out  0.00 V   1 XV-1  out   24 V
 *   B PT-1   in   2.50 V   2 ZSC-1 in    24 V    Network
 *   C Spare         ----   3 ZSO-1 in     0 V
 *   D PT-3   in   8.50 V   4 PSL-1 in    24 V    RS-485
 * In is the arrow into a tray (LV_SYMBOL_DOWNLOAD), out the arrow out of
 * one (LV_SYMBOL_UPLOAD). With the sample space gauge PT-2, the PCR 280 on
 * the rear DIN socket, C is PT-2, in, with its volts and D is off; with
 * PT-4, the RPT 200 AR on RS-485, D is off.
 * Analog volts as read (B, C, D) or written (A); digital 24 V or 0 V as read
 * (2 to 4) or written (1). A board not answering reads "----" in red and
 * the strip names it.
 * ------------------------------------------------------------------------ */
enum { D_A, D_B, D_C, D_D, D_1, D_2, D_3, D_4, D_UP, D_NET, D_RS, D_N };
static struct {
    lv_obj_t *v[D_N], *c_tag, *c_dir;
} dp;

static const char *const ch_name[8] = { "A", "B", "C", "D", "1", "2", "3", "4" };
static const char *const ch_tag[8] = { "FV-1", "PT-1", "Spare", "PT-3", "XV-1", "ZSC-1", "ZSO-1", "PSL-1" };
#define CH_IN  LV_SYMBOL_DOWNLOAD
#define CH_OUT LV_SYMBOL_UPLOAD
static const char *const ch_dir[8] = { CH_OUT, CH_IN, "", CH_IN, CH_OUT, CH_IN, CH_IN, CH_IN };

// One board's card: its name, then a row per channel under a rule.
static void board_card(lv_obj_t *scr, int32_t x, int32_t w, const char *name, int first)
{
    lv_obj_t *c = ui_card(scr, x, 48, w, 160);
    ui_label(c, 12, 8, w - 24, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, name);
    for (int i = 0; i < 4; i++) {
        int k = first + i;
        int32_t y = 36 + i * 31;
        lv_obj_t *r = ui_card(c, 12, y - 3, w - 24, 1);
        lv_obj_set_style_radius(r, 0, 0);
        lv_obj_set_style_border_width(r, 0, 0);
        lv_obj_set_style_bg_color(r, UI_GRID, 0);
        ui_label(c, 12, y + 5, 16, &ui_font_16, UI_MUTED, LV_TEXT_ALIGN_LEFT, ch_name[k]);
        lv_obj_t *t = ui_label(c, 28, y + 7, 48, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_LEFT, ch_tag[k]);
        lv_obj_t *d = ui_label(c, 78, y + 8, 14, &lv_font_montserrat_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, ch_dir[k]);
        if (k == D_C) {
            dp.c_tag = t;
            dp.c_dir = d;
        }
        dp.v[k] = ui_label(c, w - 90, y + 5, 78, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    }
}

static void diag_build(lv_obj_t *scr)
{
    memset(&dp, 0, sizeof dp);
    board_card(scr, 10, 168, "Analog I/O", D_A);
    board_card(scr, 186, 168, "Digital I/O", D_1);
    dp.v[D_UP] = ui_info(scr, 362, 48, 108, 48, "Up time");
    ui_tabular(dp.v[D_UP]);
    dp.v[D_NET] = ui_info(scr, 362, 104, 108, 48, "Network");
    dp.v[D_RS] = ui_info(scr, 362, 160, 108, 48, "RS-485");
}

static void diag_set(int i, const char *text, lv_color_t c)
{
    ui_set_text(dp.v[i], text);
    ui_set_color(dp.v[i], c);
}

static const char *volts(char *b, size_t n, int32_t mv)
{
    int32_t a = mv < 0 ? -mv : mv;
    int32_t cv = (a + 5) / 10;   // to 0.01 V
    lv_snprintf(b, n, "%s%ld.%02ld V", mv < 0 && cv ? "-" : "", (long)(cv / 100), (long)(cv % 100));
    return b;
}

static void diag_refresh(void)
{
    const io_state_t *io = io_state();
    char buf[24];
    const bool st = io->started, a = st && io->aio_ok, d = st && io->dio_ok;
    // Analog: B, C and D as read, A as written. The sample space gauge is
    // on D (PT-3), on C (PT-2, the PCR 280 on the rear DIN socket; C spare
    // otherwise) or on RS-485 (PT-4); the channel not reading it is off.
    const char *p1 = a ? volts(buf, sizeof buf, io->mv[IO_PT1]) : "----";
    const lv_color_t pc = a ? UI_TEXT : UI_FAULT;
    const bool on_d = !io->pt1_rpt && !io->pt1_d;
    if (on_d)
        diag_set(D_D, p1, pc);
    else
        diag_set(D_D, "Off", UI_IDLE);
    if (io->pt1_d)
        diag_set(D_C, p1, pc);
    else
        diag_set(D_C, "----", UI_IDLE);
    ui_set_text(dp.c_tag, io->pt1_d ? "PT-2" : "Spare");
    ui_set_text(dp.c_dir, io->pt1_d ? CH_IN : "");
    diag_set(D_B, a ? volts(buf, sizeof buf, io->mv[IO_PT2]) : "----", a ? UI_TEXT : UI_FAULT);
    diag_set(D_A, volts(buf, sizeof buf, (int32_t)io->helium_pm * 10), UI_TEXT);   // 0.1 % of 10 V
    // Digital: 24 V or 0 V; both reeds closed in red.
    const bool both = io->zso && io->zsc;
    diag_set(D_1, io->pilot ? "24 V" : "0 V", UI_TEXT);   // as written
    diag_set(D_2, d ? (io->zsc ? "24 V" : "0 V") : "----", d && !both ? UI_TEXT : UI_FAULT);
    diag_set(D_3, d ? (io->zso ? "24 V" : "0 V") : "----", d && !both ? UI_TEXT : UI_FAULT);
    diag_set(D_4, d ? (io->psl ? "24 V" : "0 V") : "----", d ? UI_TEXT : UI_FAULT);
    uint32_t up = ui_uptime_s();
    if (up >= 86400)
        lv_snprintf(buf, sizeof buf, "%lu d %lu h", (unsigned long)(up / 86400), (unsigned long)(up / 3600 % 24));
    else
        lv_snprintf(buf, sizeof buf, "%02lu:%02lu:%02lu", (unsigned long)(up / 3600), (unsigned long)(up / 60 % 60),
                    (unsigned long)(up % 60));
    diag_set(D_UP, buf, UI_TEXT);
#if XGC_LINK_ETHERNET
    bool cable = ethlink_cable();
    bool net = ethlink_client_connected();
#else
    bool cable = true, net = link_client();
#endif
    diag_set(D_NET, !cable ? "No cable" : net ? "Connected" : "No client", cable ? UI_TEXT : UI_FAULT);
    // RS-485: on only with the RPT 200 AR as the sample space gauge.
    const char *why = rpt200_why();
    bool rs_bad = io->pt1_rpt && st && !io->rpt_ok;
    diag_set(D_RS, !io->pt1_rpt ? "Not used" : !st ? "----" : io->rpt_ok ? "OK"
                   : strcmp(why, "no reply") == 0 ? "No reply" : "Bad reply", rs_bad ? UI_FAULT : UI_TEXT);
    if (a && d)
        ui_status_line();   // the boards are named only when one is not answering
    else
        ui_strip_set(UI_STRIP_CAUTION, NULL, !st ? "Connecting to the I/O boards"
                                           : !a && !d ? "Neither I/O board answering"
                                           : !a ? "Analog I/O board not answering" : "Digital I/O board not answering");
}

const ui_screen_t ui_scr_diag = { "Diagnostics", diag_build, diag_refresh, NULL, NULL };
