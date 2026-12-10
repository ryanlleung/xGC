#include <string.h>

#include "lvgl.h"
#include "io.h"
#include "gauges.h"
#include "outputs.h"
#include "seq.h"
#include "cfg.h"
#include "fixed.h"
#include "ui.h"

/* --------------------------------------------------------------------------
 * Valves (Manual): each valve's card, its state large,
 * its open and shut switches (the pump valve) or its command (the helium
 * valve) and the pressure on its side; four buttons under them.
 *
 *   Pump valve      Shut       Helium valve     Shut
 *   Open / shut switch Off / On  Command, V     0.00
 *   Pump line, mb  1.20E-3     Sample space, mb 1013
 *   Open      Shut             Set %  >         Shut
 *
 * From Idle only: the first change starts Manual (seq_manual_pump,
 * seq_manual_helium), which keeps the interlock: one valve open at a time,
 * the other locked out until its reeds show it shut. With no helium supply
 * (PSL-1 open) Open and Set % are greyed: the helium works the pump valve
 * as well as filling. While another mode runs the page reads only. Leaving with a valve open asks first; leaving
 * by any other way (STOP, the 10 min return to Home) shuts both and goes
 * to Idle, as Manual ends with the page.
 * ------------------------------------------------------------------------ */
static struct {
    lv_obj_t *xv_state, *reeds, *p2, *he_state, *volts, *p1;
    lv_obj_t *open, *shut, *set, *he_shut;
} vp;

static lv_obj_t *row_value(lv_obj_t *c, int32_t y, const char *cap)
{
    ui_label(c, 12, y + 3, 120, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, cap);
    return ui_label(c, 100, y, 114, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
}

static lv_obj_t *valve_card(lv_obj_t *scr, int32_t x, const char *name, const char *cap1, lv_obj_t **v1,
                            const char *cap2, lv_obj_t **v2)
{
    lv_obj_t *c = ui_card(scr, x, 48, 226, 104);
    ui_label(c, 12, 8, 120, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, name);
    lv_obj_t *st = ui_label(c, 100, 6, 114, &ui_font_26, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    *v1 = row_value(c, 40, cap1);
    lv_obj_t *rule = ui_card(c, 12, 67, 202, 1);
    lv_obj_set_style_radius(rule, 0, 0);
    lv_obj_set_style_bg_color(rule, UI_GRID, 0);
    *v2 = row_value(c, 74, cap2);
    return st;
}

static void act(bool ok, const char *why)
{
    if (!ok)
        ui_tell(why ? why : "Refused");
    ui_refresh_soon();
}

static void open_event(lv_event_t *e)
{
    const char *why = NULL;
    bool open = lv_event_get_user_data(e) != NULL;
    act(seq_manual_pump(open, &why), why);
}

static void he_shut_event(lv_event_t *e)
{
    (void)e;
    const char *why = NULL;
    act(seq_manual_helium(0, &why), why);
}

static bool he_set(int32_t v, const char **why)
{
    return seq_manual_helium((int16_t)v, why);
}

static void he_event(lv_event_t *e)
{
    (void)e;
    const char *why;
    // Refused at the tap, not after the keypad.
    if (seq_mode() != SEQ_IDLE && seq_mode() != SEQ_MANUAL) {
        ui_tell("Go to Idle first. STOP ends the mode.");
        return;
    }
    if (!io_state()->psl) {
        ui_tell("No helium supply");
        return;
    }
    if (out_pilot() || !out_reeds_shut()) {
        why = out_pilot() ? "Shut the pump valve first" : "Wait for the pump valve to shut";
        ui_tell(why);
        return;
    }
    static char now[24];
    int16_t h = out_helium_cmd();
    if (h) fixed_fmt(now, sizeof now, h, 1);
    else   lv_strlcpy(now, "shut", sizeof now);
    ui_kp_t k = { .title = "Helium valve, %", .dec = 1, .min = 0, .max = 1000, .on_set = he_set };
    k.side_label[0] = "Now";
    k.side_text[0] = now;
    ui_keypad_ex(&k);
}

// The page gone by any way: Manual ends with it (both valves shut, Idle).
static void vp_deleted(lv_event_t *e)
{
    (void)e;
    if (seq_mode() == SEQ_MANUAL)
        seq_manual_end();
}

static void vp_build(lv_obj_t *scr)
{
    memset(&vp, 0, sizeof vp);
    vp.xv_state = valve_card(scr, 10, "Pump valve", "Open / shut switch", &vp.reeds, "Pump line, mb", &vp.p2);
    vp.he_state = valve_card(scr, 244, "Helium valve", "Command, V", &vp.volts, "Sample space, mb", &vp.p1);
    vp.open = ui_btn(scr, 10, 160, 109, 48, UI_SECONDARY, "Open", open_event, (void *)1);
    vp.shut = ui_btn(scr, 127, 160, 109, 48, UI_SECONDARY, "Shut", open_event, NULL);
    vp.set = ui_btn(scr, 244, 160, 109, 48, UI_NAV, "Set %", he_event, NULL);
    vp.he_shut = ui_btn(scr, 361, 160, 109, 48, UI_SECONDARY, "Shut", he_shut_event, NULL);
    lv_obj_add_event_cb(scr, vp_deleted, LV_EVENT_DELETE, NULL);
}

static void reading(lv_obj_t *l, io_gauge_t g)
{
    char b[16];
    if (gauge_ok(g)) {
        ui_set_text(l, gauge_text(b, sizeof b, gauge_mbar(g)));
        ui_set_color(l, UI_TEXT);
    } else {
        ui_set_text(l, "----");
        ui_set_color(l, UI_FAULT);
    }
}

static void vp_refresh(void)
{
    const io_state_t *io = io_state();
    char b[24];
    seq_mode_t m = seq_mode();
    bool free = m == SEQ_IDLE || m == SEQ_MANUAL;
    int r = out_pump_shown();
    static const char *const pw[4] = { "Moving", "Open", "Shut", "Fault" };
    // The reed switches ZSO-1 and ZSC-1 as read, open then shut; with
    // Disable valve switches On, not used.
    const char *sw = cfg_reeds_off() ? "Not used" : io->zso ? (io->zsc ? "On / On" : "On / Off")
                                                            : (io->zsc ? "Off / On" : "Off / Off");
    ui_set_text(vp.xv_state, io->dio_ok ? pw[r] : "----");
    // Moving at 26 px runs up to the valve's name: 16 px on the name's line.
    const lv_font_t *sf = io->dio_ok && r == 0 ? &ui_font_16 : &ui_font_26;
    if (lv_obj_get_style_text_font(vp.xv_state, 0) != sf) {
        lv_obj_set_style_text_font(vp.xv_state, sf, 0);
        lv_obj_set_y(vp.xv_state, sf == &ui_font_16 ? 8 : 6);
    }
    ui_set_color(vp.xv_state, r == 3 || !io->dio_ok ? UI_FAULT : UI_TEXT);
    ui_set_text(vp.reeds, io->dio_ok ? sw : "----");
    ui_set_color(vp.reeds, r == 3 || !io->dio_ok ? UI_FAULT : UI_TEXT);
    reading(vp.p2, IO_PT2);
    // The helium valve as Home shows it: a Low temp pulse stays on long
    // enough to be seen. The buttons go by the command.
    int16_t h = out_helium_shown(), cmd = out_helium_cmd();
    if (h) {
        if (h % 10) lv_snprintf(b, sizeof b, "%d.%d %%", h / 10, h % 10);
        else        lv_snprintf(b, sizeof b, "%d %%", h / 10);
        ui_set_text(vp.he_state, b);
    } else {
        ui_set_text(vp.he_state, "Shut");
    }
    ui_set_text(vp.volts, fixed_fmt(b, sizeof b, h, 2));   // 0.1 % of 10 V is 0.01 V
    reading(vp.p1, IO_PT1);
    // One valve at a time: the other's buttons greyed until it shows shut.
    // No helium supply: nothing to open either valve with.
    bool pump_open = out_pilot(), pump_shut = !out_pilot() && out_reeds_shut();
    ui_btn_enable(vp.open, free && io->psl && !pump_open && cmd == 0);
    ui_btn_enable(vp.shut, free && pump_open);
    ui_btn_enable(vp.set, free && io->psl && pump_shut);
    ui_btn_enable(vp.he_shut, free && cmd > 0);
    if (!free) {
        char t[64];
        lv_snprintf(t, sizeof t, "%s runs: valves change only from Idle", seq_mode_name(m));
        ui_strip_set(UI_STRIP_CAUTION, NULL, t);
    } else {
        ui_status_line();
    }
}

// Leaving with a valve open (Manual): ask first.
static void shut_and_leave(void)
{
    seq_manual_end();
    ui_leave_go();
}

static bool vp_leave(void)
{
    if (seq_mode() != SEQ_MANUAL || (!out_pilot() && out_helium_cmd() == 0)) {
        if (seq_mode() == SEQ_MANUAL)
            seq_manual_end();   // both shut already: back to Idle
        return true;
    }
    ui_ask("Leave Valves control? Both valves shut and the controller goes to Idle.", "Stay", NULL, "Shut and leave",
           shut_and_leave);
    return false;
}

// The readings ten times a second; the rest at the 0.5 s refresh.
static void vp_fast(void)
{
    reading(vp.p1, IO_PT1);
    reading(vp.p2, IO_PT2);
}

const ui_screen_t ui_scr_valves = { "Valves control", vp_build, vp_refresh, vp_fast, vp_leave };
