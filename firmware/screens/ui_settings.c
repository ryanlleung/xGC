#include <stdint.h>
#include <string.h>

#include "lvgl.h"
#include "xgc_config.h"
#include "cfg.h"
#include "netaddr.h"
#include "link.h"
#include "ethlink.h"
#include "sysinfo.h"
#include "rtclock.h"
#include "gauges.h"
#include "io.h"
#include "rpt200.h"
#include "fixed.h"
#include "events.h"
#include "outputs.h"
#include "seq.h"
#include "hours.h"
#include "ui.h"

/* --------------------------------------------------------------------------
 * The settings pages: Mode settings and Pump (tabbed,
 * with Help, Save and Undo), Gauges, System and its IP page; Save and Undo
 * of the settings in use, Factory reset and Restart.
 *
 * An edit is in use at once: the keypad's Set puts the value in use
 * (cfg_apply_with, with the checks of a save). Save writes everything in
 * use to flash; Undo puts the last save back in use. The header's unsaved
 * icon and a dark edge on a card show what is in use and not saved.
 * Pressures, settings and readings alike, to three figures as Home: plain
 * from 1 mb up ("1013", "10.0"), below 1 mb in exponent form ("2.00E-2").
 * The keypad takes them as typed ("0.020").
 * ------------------------------------------------------------------------ */

#define COL_EDGE   UI_TEXT   // a card in use but not saved: a dark left edge
#define TRACK_GREY UI_PICK(0xC3CDD7, 0x4A5560)
#define SEG_TRACK  UI_PICK(0xC3CDD7, 0x0B0F13)   // the tabs' track: in dark, darker than the raised tab

static const int32_t RY[4] = { 48, 104, 160, 216 };
#define RH 48

/* --------------------------------------------------------------------------
 * Settings in use
 * ------------------------------------------------------------------------ */
static int32_t live(cfg_key_t k)
{
    int32_t v = 0;
    cfg_value(CFG_FROM_LIVE, k, &v);
    return v;
}

// Against the last save, or the factory values before the first.
static bool unsaved_key(cfg_key_t k)
{
    int32_t s;
    return cfg_value(CFG_FROM_BASE, k, &s) && s != live(k);
}

// "1 change", "3 changes".
static const char *changes(char *buf, size_t n, int count)
{
    lv_snprintf(buf, n, "%d change%s in use, not saved", count, count == 1 ? "" : "s");
    return buf;
}

// A save is named by when it was made: "16/10/26 14:32", or "date unknown"
// when the clock was not set at the time.
static const char *save_when(char *buf, size_t n, const char *at)
{
    return at[0] ? ui_date(buf, n, at) : "date unknown";
}

/* --------------------------------------------------------------------------
 * Fields: how each setting reads on the screen
 * ------------------------------------------------------------------------ */
typedef enum { K_MBAR, K_PCT, K_S1, K_NUM } kind_t;   // K_S1: 0.1 s

typedef struct {
    const char *name;   // in the events: "Low temp setpoint"
    const char *cap;    // on its card, before the unit: "Setpoint"
    const char *unit;
    uint8_t kind;
    const char *kp;     // the keypad's title, when the card's is too long for it
} field_t;

// In cfg_key_t order.
static const field_t F[CFG_N] = {
    [CFG_PUMP_TO]       = { "Pump to", "Pump to", "mb", K_MBAR },
    [CFG_PU_CYCLES]     = { "Purge cycles", "Cycles", NULL, K_NUM },
    [CFG_PU_FILL_TO]    = { "Purge fill to", "Fill to", "mb", K_MBAR },
    [CFG_PU_FILL_OPEN]  = { "Purge fill opening", "Opening", "%", K_PCT },
    [CFG_PU_SETTLE]     = { "Purge settle time", "Settle", "s", K_NUM },
    [CFG_LT_SP]         = { "Low temp setpoint", "Setpoint", "mb", K_MBAR },
    [CFG_LT_BAND]       = { "Low temp band", "Band", "%", K_PCT },
    [CFG_LT_BAND_MIN]   = { "Low temp band minimum", "Band min", "mb", K_MBAR, "Band minimum" },
    [CFG_LT_FILL_OPEN]  = { "Low temp fill opening", "Opening", "%", K_PCT },
    [CFG_LT_PULSE]      = { "Low temp fill pulse", "Pulse", "s", K_S1 },
    [CFG_LT_SETTLE]     = { "Low temp longest settle", "Settle", "s", K_S1 },
    [CFG_SC_OPEN]       = { "Sample change opening", "Opening", "%", K_PCT },
    [CFG_CK_READY]      = { "Pump ready level", "Ready at or below", "mb", K_MBAR, "Pump ready level" },
    [CFG_CK_FAULT]      = { "Pump line alarm level", "Above", "mb", K_MBAR, "Pump line alarm" },
    [CFG_CK_SETTLE]     = { "Pump line alarm time", "For", "s", K_NUM, "Pump line alarm" },
    [CFG_CK_WAIT]       = { "Slow valve alarm time", "Alarm after", "s", K_NUM, "Slow valve alarm" },
    [CFG_CK_VAC]        = { "Pumped down alarm time", "For", "s", K_NUM, "Pumped down alarm" },
    [CFG_CK_STALL]      = { "Pumping down alarm time", "Stalled", "s", K_NUM, "Pumping down alarm" },
    [CFG_CK_VAC_LVL]    = { "Pumped down alarm level", "Above", "mb", K_MBAR, "Pumped down alarm" },
    [CFG_CK_STALL_LVL]  = { "Pumping down alarm level", "Above", "mb", K_MBAR, "Pumping down alarm" },
};

static const char *value_text(char *buf, size_t n, cfg_key_t k, int32_t v)
{
    switch (F[k].kind) {
    case K_MBAR:
        return ui_mbar_text(buf, n, v);
    case K_PCT:
    case K_S1:
        return fixed_fmt(buf, n, v, 1);   // 0.1 %, 0.1 s
    default:
        lv_snprintf(buf, n, "%ld", (long)v);
        return buf;
    }
}

static const char *caption(char *buf, size_t n, cfg_key_t k)
{
    if (F[k].unit)
        lv_snprintf(buf, n, "%s, %s", F[k].cap, F[k].unit);
    else
        lv_snprintf(buf, n, "%s", F[k].cap);
    return buf;
}

// The keypad's decimals: a pressure as fine as its range goes (0.001 mb
// for Pump to, whole mb for Fill to); the others as they read.
static int kp_dec(cfg_key_t k)
{
    int32_t lo, hi;
    if (F[k].kind == K_PCT || F[k].kind == K_S1) return 1;
    if (F[k].kind == K_NUM) return 0;
    cfg_range(k, &lo, &hi);
    return lo < 100 ? 3 : lo < 1000 ? 2 : lo < 10000 ? 1 : 0;
}

// The keypad's units per setting unit: 10^(3 - dec) for a pressure.
static int32_t kp_scale(cfg_key_t k)
{
    int32_t s = 1;
    if (F[k].kind == K_MBAR)
        for (int i = kp_dec(k); i < 3; i++)
            s *= 10;
    return s;
}

/* Editable card: white, outlined, 12 px caption, 16 px value, chevron; a
 * 3 px dark edge on the left while its value is in use and not saved. */
typedef struct {
    lv_obj_t *card, *edge, *v;
} ecard_t;

static void ecard_make(ecard_t *e, lv_obj_t *p, int32_t x, int32_t y, int32_t w, const char *cap,
                       lv_event_cb_t cb, void *user)
{
    e->card = ui_card(p, x, y, w, RH);
    lv_obj_add_flag(e->card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(e->card, 1, 0);
    lv_obj_set_style_border_color(e->card, UI_TICK, 0);
    lv_obj_set_style_bg_color(e->card, UI_PRESS, LV_STATE_PRESSED);
    lv_obj_add_event_cb(e->card, cb, LV_EVENT_CLICKED, user);
    ui_label(e->card, 11, 5, w - 34, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, cap);
    e->v = ui_label(e->card, 11, 22, w - 34, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(e->v, LV_LABEL_LONG_DOT);
    ui_chev(e->card);
    e->edge = ui_card(e->card, -1, 5, 3, 36);
    lv_obj_set_style_radius(e->edge, 0, 0);
    lv_obj_set_style_border_width(e->edge, 0, 0);
    lv_obj_set_style_bg_color(e->edge, COL_EDGE, 0);
    lv_obj_set_style_bg_opa(e->edge, LV_OPA_TRANSP, 0);
}

static void ecard_state(ecard_t *e, const char *text, bool edge)
{
    ui_set_text(e->v, text);
    lv_opa_t opa = edge ? LV_OPA_COVER : LV_OPA_TRANSP;
    if (lv_obj_get_style_bg_opa(e->edge, 0) != opa)
        lv_obj_set_style_bg_opa(e->edge, opa, 0);
}

static void field_update(ecard_t *e, cfg_key_t k)
{
    char buf[24];
    ecard_state(e, value_text(buf, sizeof buf, k, live(k)), unsaved_key(k));
}

/* --------------------------------------------------------------------------
 * Editing: the value goes in use at once
 * ------------------------------------------------------------------------ */
static cfg_key_t ed_key;

static bool set_now(cfg_key_t k, int32_t v, const char **why)
{
    int32_t vals[CFG_N];
    bool set[CFG_N];
    char b[16];
    if (v == live(k))
        return true;
    memset(set, 0, sizeof set);
    memset(vals, 0, sizeof vals);
    vals[k] = v;
    set[k] = true;
    if (!cfg_apply_with(vals, set, why))
        return false;
    events_add("CFG", "%s set to %s%s%s (screen), in use, not saved", F[k].name, value_text(b, sizeof b, k, v),
               F[k].unit ? " " : "", F[k].unit ? (strcmp(F[k].unit, "mb") ? F[k].unit : "mbar") : "");
    ui_refresh_soon();
    return true;
}

static bool ed_set(int32_t v, const char **why)
{
    return set_now(ed_key, v * kp_scale(ed_key), why);
}

// The keypad's side rows: Now, and Saved when it differs.
static void kp_rows(ui_kp_t *k, cfg_key_t key, char *now, char *sv, size_t n)
{
    int32_t s;
    bool have = cfg_value(CFG_FROM_SAVED, key, &s);
    k->side_label[0] = "Now";
    k->side_text[0] = value_text(now, n, key, live(key));
    if (have && s != live(key)) {
        k->side_label[1] = "Saved";
        k->side_text[1] = value_text(sv, n, key, s);
    }
}

static void edit(cfg_key_t k)
{
    static char cap[48], now[24], sv[24];
    int32_t lo, hi, sc = kp_scale(k);
    ed_key = k;
    cfg_range(k, &lo, &hi);
    if (F[k].kp)
        lv_snprintf(cap, sizeof cap, "%s, %s", F[k].kp, F[k].unit);
    else
        caption(cap, sizeof cap, k);
    ui_kp_t kp = { .title = cap, .dec = kp_dec(k), .min = (lo + sc - 1) / sc, .max = hi / sc,
                   .on_set = ed_set };
    kp_rows(&kp, k, now, sv, sizeof now);
    ui_keypad_ex(&kp);
}

static void field_event(lv_event_t *e)
{
    edit((cfg_key_t)(intptr_t)lv_event_get_user_data(e));
}

/* --------------------------------------------------------------------------
 * Save, Undo and the side column (Help, Save, Undo)
 * ------------------------------------------------------------------------ */
static void save_now(void)
{
    static int32_t none_v[CFG_N];
    static bool none[CFG_N];
    const char *why;
    char t[96];
    uint32_t rev;
    const char *at;
    if (!cfg_unsaved()) {
        ui_note("Nothing to save");
        return;
    }
    if (!cfg_save_with(none_v, none, &why)) {
        lv_snprintf(t, sizeof t, "Not saved: %s", why);
        ui_msg(t);
        return;
    }
    if (cfg_rev(CFG_FROM_SAVED, &rev, &at)) {
        char w[24];
        if (at[0])
            lv_snprintf(t, sizeof t, "All settings saved %s", save_when(w, sizeof w, at));
        else
            lv_strlcpy(t, "All settings saved (clock not set)", sizeof t);
        ui_note(t);
    }
}

static void undo_now(void)
{
    const char *why;
    char t[64];
    if (!cfg_undo(&why)) {
        lv_snprintf(t, sizeof t, "Not undone: %s", why);
        ui_msg(t);
        return;
    }
    ui_note("Changes undone.");
}

static void undo_ask(void)
{
    static char t[96];
    const int n = cfg_unsaved();
    if (!n) {
        ui_note("Nothing to undo");
        return;
    }
    const char *why = cfg_undo_why();
    if (why) {
        lv_snprintf(t, sizeof t, "Not undone: %s", why);
        ui_msg(t);
        return;
    }
    lv_snprintf(t, sizeof t, "Undo %d change%s? The saved settings go back in use.", n, n == 1 ? "" : "s");
    ui_confirm(t, "Undo", undo_now);
}

static void save_cb(lv_event_t *e) { (void)e; save_now(); }
static void undo_cb(lv_event_t *e) { (void)e; undo_ask(); }

// The header's unsaved icon (ui.c): Save is one tap from here.
void ui_unsaved_ask(void)
{
    static char t[80];
    char c[48];
    lv_snprintf(t, sizeof t, "%s: lost at a restart. Save?", changes(c, sizeof c, cfg_unsaved()));
    ui_ask(t, "Cancel", NULL, "Save", save_now);
}

// Factory reset (System): Idle only (cfg.c refuses otherwise).
static void reset_now(void)
{
    const char *why;
    char t[64];
    if (!cfg_reset_factory(&why)) {
        lv_snprintf(t, sizeof t, "Not reset: %s", why);
        ui_msg(t);
        return;
    }
    ui_note("Factory settings restored.");
}

void ui_factory_reset_ask(void)
{
    if (seq_mode() != SEQ_IDLE) {
        ui_tell("Go to Idle first. STOP ends the mode.");
        return;
    }
    ui_confirm("Reset the mode and pump settings to factory and turn Disable valve switches Off? IP address, Network control and the gauge stay.", "Reset",
               reset_now);
}

static const char *help_title, *help_text;
static void help_cb(lv_event_t *e)
{
    (void)e;
    ui_text_view(help_title, help_text);
}

static struct {
    lv_obj_t *save, *undo;
} side;

// Help in row 0, Save in row 1, Undo in row 2.
static void side_make(lv_obj_t *scr)
{
    ui_btn(scr, 361, RY[0], 109, RH, UI_NAV, "Help", help_cb, NULL);
    side.save = ui_btn(scr, 361, RY[1], 109, RH, UI_PRIMARY, "Save", save_cb, NULL);
    side.undo = ui_btn(scr, 361, RY[2], 109, RH, UI_SECONDARY, "Undo", undo_cb, NULL);
}

// The strip: "1 change in use, not saved" while there are any, else the
// status line.
static void save_strip(void)
{
    char t[64];
    int n = cfg_unsaved();
    if (!n) {
        ui_status_line();
        return;
    }
    changes(t, sizeof t, n);
    ui_strip_set(UI_STRIP_INFO, LV_SYMBOL_SAVE, t);
}

// Save and Undo lit while something is in use and not saved; the strip.
static void side_refresh(void)
{
    int n = cfg_unsaved();
    ui_btn_enable(side.save, n > 0);
    ui_btn_enable(side.undo, n > 0);
    save_strip();
}

/* --------------------------------------------------------------------------
 * Restart (the Power question): the mode ends, both valves go off, then
 * the controller restarts 1 s later, after the note has shown. It starts
 * in Idle with both valves off.
 * ------------------------------------------------------------------------ */
static void restart_now(lv_timer_t *t)
{
    (void)t;
    out_safe();   // whatever the network did meanwhile
    sysinfo_restart();
}

void ui_restart_now(void)
{
    if (seq_mode() != SEQ_IDLE)
        seq_stop("screen");
    out_safe();
    events_add("SYS", "Restart from the screen");
    ui_note("Restarting.");
    lv_timer_t *t = lv_timer_create(restart_now, 1000, NULL);
    lv_timer_set_repeat_count(t, 1);
}

/* --------------------------------------------------------------------------
 * Tabbed pages: Mode settings and Pump
 * ------------------------------------------------------------------------ */
typedef struct {
    const char *label;
    void (*make)(lv_obj_t *body);   // the tab's cards, rows 1 and 2
    void (*refresh)(void);          // its own readings
    const char *title, *help;       // Help on this tab: its title and text
} tab_t;

static struct {
    const tab_t *tabs;
    int ntabs, tab;
    lv_obj_t *scr, *body, *segb[4];
    ecard_t f[6];
    cfg_key_t fk[6];
    int nf;
} pg;

// A setting card on the tab, w wide, its caption from the field table.
static void fcard(lv_obj_t *b, int32_t x, int32_t y, int32_t w, cfg_key_t k)
{
    char cap[48];
    ecard_make(&pg.f[pg.nf], b, x, y, w, caption(cap, sizeof cap, k), field_event, (void *)(intptr_t)k);
    if (F[k].kind == K_MBAR)
        lv_obj_set_style_text_font(pg.f[pg.nf].v, &ui_set_16, 0);   // "2.00E-2" with the small E
    pg.fk[pg.nf++] = k;
}

// A grey track of n equal segments; the one picked raised white.
static void segs_make(lv_obj_t *p, int n, const char *const *labels, lv_obj_t **b, lv_event_cb_t cb,
                      const lv_font_t *font)
{
    const int32_t w = 343;
    lv_obj_t *track = ui_card(p, 10, RY[0], w, RH);
    lv_obj_set_style_bg_color(track, SEG_TRACK, 0);
    lv_obj_set_style_border_width(track, 0, 0);
    lv_obj_set_style_radius(track, 6, 0);
    // The segments fill the track to 4 px from each end: 84 + 84 + 84 + 83
    // of 335, 168 + 167.
    const int32_t base = (w - 8) / n, extra = (w - 8) % n;
    int32_t x = 4;
    for (int i = 0; i < n; i++) {
        const int32_t sw = base + (i < extra);
        b[i] = ui_card(track, x, 4, sw, RH - 8);
        x += sw;
        lv_obj_add_flag(b[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(b[i], 4, 0);
        lv_obj_set_style_border_width(b[i], 0, 0);
        lv_obj_set_style_bg_color(b[i], UI_PRESS, LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(b[i], LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_event_cb(b[i], cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = ui_label(b[i], 0, 0, sw, font, UI_TEXT, LV_TEXT_ALIGN_CENTER, labels[i]);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, 0);
    }
}

static void segs_draw(lv_obj_t *const *b, int n, int on)
{
    for (int i = 0; i < n; i++) {
        lv_opa_t o = i == on ? LV_OPA_COVER : LV_OPA_TRANSP;
        if (lv_obj_get_style_bg_opa(b[i], 0) != o)
            lv_obj_set_style_bg_opa(b[i], o, 0);
        ui_set_color(lv_obj_get_child(b[i], 0), i == on ? UI_TEXT : UI_MUTED);
    }
}

static void pg_refresh(void);

static void pg_show(int i)
{
    if (pg.body)
        lv_obj_delete(pg.body);
    pg.tab = i;
    help_title = pg.tabs[i].title;   // Help shows the open tab's text
    help_text = pg.tabs[i].help;
    pg.nf = 0;
    memset(pg.f, 0, sizeof pg.f);
    lv_obj_t *b = pg.body = lv_obj_create(pg.scr);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(b, 0, 0);
    lv_obj_set_size(b, 353, 216);
    if (pg.ntabs > 1)
        segs_draw(pg.segb, pg.ntabs, pg.tab);
    pg.tabs[i].make(b);
    pg_refresh();
}

static void tab_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i != pg.tab)
        pg_show(i);
}

static void pg_build(lv_obj_t *scr, const tab_t *tabs, int n, const lv_font_t *font)
{
    memset(&pg, 0, sizeof pg);
    pg.scr = scr;
    pg.tabs = tabs;
    pg.ntabs = n;
    // One tab: its cards and no tabs.
    const char *labels[4];
    for (int i = 0; i < n; i++)
        labels[i] = tabs[i].label;
    if (n > 1)
        segs_make(scr, n, labels, pg.segb, tab_cb, font);
    side_make(scr);
    pg_show(0);
}

static void pg_refresh(void)
{
    for (int i = 0; i < pg.nf; i++)
        field_update(&pg.f[i], pg.fk[i]);
    if (pg.tabs[pg.tab].refresh)
        pg.tabs[pg.tab].refresh();
    side_refresh();
}

/* Mode settings: two tabs, Purge and Low temp, in the Mode page's order.
 * Sample change's one setting, its opening, is in the box on the Mode
 * page's Sample change tile, and Purge's cycles in the box on its Purge
 * tile. High temp has no setting. */
static void t_purge(lv_obj_t *b)
{
    fcard(b, 10, RY[1], 167, CFG_PUMP_TO);
    fcard(b, 185, RY[1], 168, CFG_PU_FILL_TO);
    fcard(b, 10, RY[2], 167, CFG_PU_FILL_OPEN);
    fcard(b, 185, RY[2], 168, CFG_PU_SETTLE);
}

static void t_low(lv_obj_t *b)
{
    // Each card as wide as its caption needs, clear of the chevron:
    // "Setpoint, mb" is 78 px, "Band min, mb" 86.
    fcard(b, 10, RY[1], 116, CFG_LT_SP);
    fcard(b, 134, RY[1], 87, CFG_LT_BAND);
    fcard(b, 229, RY[1], 124, CFG_LT_BAND_MIN);
    // The second row in the first row's columns.
    fcard(b, 10, RY[2], 116, CFG_LT_FILL_OPEN);
    fcard(b, 134, RY[2], 87, CFG_LT_PULSE);
    fcard(b, 229, RY[2], 124, CFG_LT_SETTLE);
}

/* Help on each tab: what the mode does, then each setting by its card's
 * name. */
static const char purge_help[] =
    "Pumps the sample space out, then fills it with helium, as many times as the cycles on the Mode page's "
    "Purge tile. Then it pumps out once more, sets Purged and starts Low temp.\n\n"
    "Pump to: each pump down ends at this pressure. Low temp uses the same value. High temp has no target: "
    "it pumps until the mode ends.\n\n"
    "Fill to: each helium fill stops at this pressure.\n\n"
    "Opening: how far the helium valve opens while filling (100 % is fully open).\n\n"
    "Settle: how long both valves stay shut after each pump down, before the fill.\n\n"
    "Each step waits until its pressure is reached, however long it takes. STOP ends the mode.";

static const char low_help[] =
    "Holds the sample space at Setpoint by adding helium. It cannot lower the pressure while holding. If the "
    "pressure at the start is more than the band above Setpoint, it first pumps down to Pump to.\n\n"
    "Setpoint: the pressure to hold.\n\n"
    "Band: how far the pressure may fall below Setpoint before helium is added again, as a percent of "
    "Setpoint. Each refill goes back up to Setpoint.\n\n"
    "Band min: the smallest band, in mb. The band is Band % of Setpoint or Band min, whichever is bigger. With "
    "Setpoint 10 mb, Band 10 % and Band min 5 mb, it adds helium below 5 mb; with Setpoint 100 mb, below "
    "90 mb. Band min must be below Setpoint.\n\n"
    "Opening: how far the helium valve opens while filling. Below half of Setpoint it stays open; from there "
    "to Setpoint it opens in pulses. If cooling gas takes the pressure back under where it stopped, it stays "
    "open again, each time to half way from there to Setpoint.\n\n"
    "Pulse: how long the helium valve opens for each pulse.\n\n"
    "Settle: after each pulse both valves stay shut until the reading stops changing, for at most this "
    "long.\n\n"
    "If one pulse takes the pressure well above Setpoint, shorten Pulse or lower Opening.";

static const tab_t modes_tabs[2] = {
    { "Purge", t_purge, NULL, "Purge", purge_help },
    { "Low temp", t_low, NULL, "Low temp", low_help },
};

static void modes_build(lv_obj_t *scr)
{
    pg_build(scr, modes_tabs, 2, &ui_font_16);
}

const ui_screen_t ui_scr_modes = { "Mode settings", modes_build, pg_refresh, NULL, NULL };

/* Pump: three tabs, by the pump valve's state. Each alarm (F-5) has a
 * card: on the left its name and what it does now, on the right its level
 * and its time in shaded boxes; the start check's card has the pump line
 * now and the ready level:
 *   Valve shut   Pump line now, mb       Ready at or below, mb      >
 *                Pump line alarm         Above, mb  >   For, s      >
 *   Valve open   Pumping down alarm      Above, mb  >   Stalled, s  >
 *                Pumped down alarm       Above, mb  >   For, s      >
 *   Switches     Valve last open / shut, s   Alarm after, s         >
 *                Disable valve switches                    [switch]
 * An alarm's value reads Off in Idle, Watching while it is the check in
 * force (seq_f5_watch), Not now otherwise; while it counts, its card takes
 * the caution edge (the status line's yellow) and reads the time left to
 * F-5: "F-5 in 41 s". A tap on a box opens its keypad; a tap on the
 * switch's card turns it On or Off, saved at once (System's Network
 * control). */
#define PB_W 136   // a single box
#define LB_W 102   // an alarm's level box
#define TB_W 84    // an alarm's time box: "Stalled, s" is 62 px at 12 px
#define LB_X (343 - 4 - TB_W - 4 - LB_W)
#define TB_X (343 - 4 - TB_W)
#define CK_EDGE 3  // the caution edge
enum { AL_LINE, AL_STALL, AL_VAC, AL_N };   // the alarms' cards
static struct {
    lv_obj_t *line, *took, *rsw, *rtext;
    lv_obj_t *al[AL_N], *al_card[AL_N];
    int al_on[AL_N];   // the caution edge shown: 1, 0, -1 not set yet
} pp;

static void system_save(void);
static lv_obj_t *card_switch(lv_obj_t *c, int32_t w, int32_t h);
static void switch_show(lv_obj_t *sw, bool on);

// A setting in a shaded box in a row card: its caption over its value, a
// chevron, the dark unsaved edge; a press opens the keypad.
static void bcard_at(lv_obj_t *row, cfg_key_t k, int32_t x, int32_t w)
{
    char cap[48];
    ecard_t *e = &pg.f[pg.nf];
    e->card = ui_card(row, x, 4, w, RH - 8);
    lv_obj_add_flag(e->card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(e->card, 0, 0);
    lv_obj_set_style_radius(e->card, 4, 0);
    lv_obj_set_style_bg_color(e->card, UI_SHADE, 0);
    lv_obj_set_style_bg_color(e->card, UI_PRESS, LV_STATE_PRESSED);
    lv_obj_add_event_cb(e->card, field_event, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    ui_label(e->card, 9, 2, w - 20, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, caption(cap, sizeof cap, k));
    e->v = ui_label(e->card, 9, 18, w - 34, F[k].kind == K_MBAR ? &ui_set_16 : &ui_font_16, UI_TEXT,
                    LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(e->v, LV_LABEL_LONG_DOT);
    ui_chev(e->card);
    e->edge = ui_card(e->card, -1, 4, 3, 32);
    lv_obj_set_style_radius(e->edge, 0, 0);
    lv_obj_set_style_border_width(e->edge, 0, 0);
    lv_obj_set_style_bg_color(e->edge, COL_EDGE, 0);
    lv_obj_set_style_bg_opa(e->edge, LV_OPA_TRANSP, 0);
    pg.fk[pg.nf++] = k;
}

static void bcard(lv_obj_t *row, cfg_key_t k) { bcard_at(row, k, 343 - 4 - PB_W, PB_W); }

// A row: the reading's caption and value, w wide (the card and the
// caption's label in *card and *cap when wanted), then the setting's box.
static lv_obj_t *prow_w(lv_obj_t *b, int i, const char *cap, int32_t w, lv_obj_t **card, lv_obj_t **cap_lbl)
{
    lv_obj_t *c = ui_card(b, 10, RY[i], 343, RH);
    lv_obj_t *l = ui_label(c, 11, 5, w, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, cap);
    if (card)
        *card = c;
    if (cap_lbl)
        *cap_lbl = l;
    return ui_label(c, 11, 22, w, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
}

static lv_obj_t *prow(lv_obj_t *b, int i, const char *cap, cfg_key_t k)
{
    lv_obj_t *c, *v = prow_w(b, i, cap, 180, &c, NULL);
    bcard(c, k);
    return v;
}

// An alarm's card on row i: its name, what it does now, its level and time.
static void alarm_row(lv_obj_t *b, int i, int a, const char *name, cfg_key_t lvl, cfg_key_t tm)
{
    pp.al[a] = prow_w(b, i, name, LB_X - 11 - 4, &pp.al_card[a], NULL);
    pp.al_on[a] = -1;
    bcard_at(pp.al_card[a], lvl, LB_X, LB_W);
    bcard_at(pp.al_card[a], tm, TB_X, TB_W);
}

// With the pump valve shut: the start check (the pump line beside the ready
// level a mode starts at) and the pump line alarm.
static void t_shut(lv_obj_t *b)
{
    memset(&pp, 0, sizeof pp);
    lv_obj_t *c;
    pp.line = prow_w(b, 1, "Pump line now, mb", LB_X - 11 - 4, &c, NULL);
    ui_tabular(pp.line);
    bcard_at(c, CFG_CK_READY, LB_X, LB_W + 4 + TB_W);
    alarm_row(b, 2, AL_LINE, "Pump line alarm", CFG_CK_FAULT, CFG_CK_SETTLE);
}

// With the pump valve open: the pumping down and pumped down alarms.
static void t_open(lv_obj_t *b)
{
    memset(&pp, 0, sizeof pp);
    alarm_row(b, 1, AL_STALL, "Pumping down alarm", CFG_CK_STALL_LVL, CFG_CK_STALL);
    alarm_row(b, 2, AL_VAC, "Pumped down alarm", CFG_CK_VAC_LVL, CFG_CK_VAC);
}

static void reeds_cb(lv_event_t *e)
{
    (void)e;
    const char *why;
    if (seq_mode() != SEQ_IDLE) {
        ui_tell("Go to Idle first. STOP ends the mode.");
        return;
    }
    if (!cfg_set_reeds_off(!cfg_reeds_off(), &why)) {
        ui_tell(why);
        return;
    }
    switch_show(pp.rsw, cfg_reeds_off());
    system_save();
    pg_refresh();
}

static void t_valve(lv_obj_t *b)
{
    memset(&pp, 0, sizeof pp);
    pp.took = prow(b, 1, "Valve last open / shut, s", CFG_CK_WAIT);
    lv_obj_t *c = ui_card(b, 10, RY[2], 343, RH);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, reeds_cb, LV_EVENT_PRESSED, NULL);
    ui_label(c, 11, 5, 260, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "Disable valve switches");
    pp.rtext = ui_label(c, 11, 27, 260, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, "");
    pp.rsw = card_switch(c, 52, 26);
}

static void secs(char *b, size_t n, int32_t ms)
{
    if (ms < 0)
        lv_snprintf(b, n, "--");
    else
        lv_snprintf(b, n, "%ld.%ld", (long)(ms / 1000), (long)(ms % 1000 / 100));
}

// Each alarm on this tab: Off in Idle, Watching while it is the check in
// force, the time left to F-5 with the caution edge while it counts.
static void alarms_refresh(void)
{
    static const seq_f5_t which[AL_N] = { SEQ_F5_LINE, SEQ_F5_PUMPDOWN, SEQ_F5_VACUUM };
    seq_f5_t w;
    uint32_t left;
    int32_t v;
    char t[32];
    const bool counting = seq_f5_watch(&w, &left, &v);
    for (int a = 0; a < AL_N; a++) {
        if (!pp.al[a])
            continue;
        const bool mine = w == which[a], count = mine && counting;
        if (count)
            lv_snprintf(t, sizeof t, "F-5 in %lu s", (unsigned long)((left + 999) / 1000));
        else
            lv_strlcpy(t, mine ? "Watching" : seq_mode() == SEQ_IDLE ? "Off in Idle" : "Not now", sizeof t);
        ui_set_text(pp.al[a], t);
        if (pp.al_on[a] != count) {
            pp.al_on[a] = count;
            // The caution edge, the children kept in their place.
            lv_obj_set_style_border_width(pp.al_card[a], count ? CK_EDGE : 0, 0);
            lv_obj_set_style_border_color(pp.al_card[a], UI_YELLOW, 0);
            lv_obj_set_style_pad_all(pp.al_card[a], count ? -CK_EDGE : 0, 0);
        }
    }
}

static void shut_refresh(void)
{
    char t[32];
    int32_t p2 = gauge_mmbar(IO_PT2);
    if (p2 == INT32_MIN)
        lv_snprintf(t, sizeof t, "----");
    else
        gauge_text(t, sizeof t, p2 / 1000.0f);
    ui_set_text(pp.line, t);
    alarms_refresh();
}

static void valve_refresh(void)
{
    char t[48], o[12], c[12];
    bool off = cfg_reeds_off();
    if (off) {
        lv_snprintf(t, sizeof t, "Not timed");
    } else {
        secs(o, sizeof o, seq_valve_took_ms(true));
        secs(c, sizeof c, seq_valve_took_ms(false));
        lv_snprintf(t, sizeof t, "%s / %s", o, c);
    }
    ui_set_text(pp.took, t);
    switch_show(pp.rsw, off);
    if (off)
        lv_snprintf(t, sizeof t, "On: taken as moved %ld s after a command", (long)cfg_get(CFG_CK_WAIT));
    else
        lv_snprintf(t, sizeof t, "Off: its switches show the position");
    ui_set_text(pp.rtext, t);
}

static const char shut_help[] =
    "With the pump valve shut. Tap a shaded box to change it.\n\n"
    "Ready at or below: the pump counts as ready with the pump line at or below this. A mode starts only "
    "then.\n\n"
    "Pump line alarm: while a mode runs with the pump valve shut, the Pump not ready alarm (F-5) comes when "
    "the pump line stays above its level for its time. Its level is not below the ready level.\n\n"
    "Each alarm's card reads Off in Idle, Watching while it is the check in force and Not now otherwise. "
    "While it counts it has a yellow edge and shows the time left to the alarm.";

static const char open_help[] =
    "With the pump valve open. Tap a shaded box to change it.\n\n"
    "Pumping down alarm: before the sample space reaches Pump to (in High temp the pumped down level), with "
    "the helium valve shut, the alarm (F-5) comes when the sample space is above its level and falls less "
    "than 10 % in its time: a pump-down that has stopped. Below its level nothing watches the pump-down.\n\n"
    "Pumped down alarm: once the sample space has reached Pump to (in High temp its own level), the alarm "
    "comes when the sample space or the pump line stays above its level (or Pump to, if higher) for its "
    "time.\n\n"
    "Each alarm's card reads Off in Idle, Watching while it is the check in force and Not now otherwise. "
    "While it counts it has a yellow edge and shows the time left to the alarm.";

static const char valve_help[] =
    "Valve last open / shut: how long the pump valve took to open, then to shut, the last time a step of a "
    "mode or Valves control moved it, by its open and shut switches. The shut as a mode ends (STOP, a fault, "
    "leaving Valves control) is not timed. Kept over a restart.\n\n"
    "Alarm after: the Pump valve did not follow alarm comes when the pump valve takes longer than this to "
    "open or shut. Tap the box to change it.\n\n"
    "Disable valve switches: for a pump valve whose open and shut switches are missing or faulty. On: there "
    "is no Pump valve did not follow alarm; after each open or shut the controller waits the Alarm after "
    "time, then takes the valve as moved. Home and Valves control show the position commanded. It changes only in "
    "Idle, is saved at once and kept over a restart. Factory reset turns it Off.";

static const tab_t pump_tabs[3] = {
    { "Valve shut", t_shut, shut_refresh, "Pump valve shut", shut_help },
    { "Valve open", t_open, alarms_refresh, "Pump valve open", open_help },
    { "Switches", t_valve, valve_refresh, "Pump valve switches", valve_help },
};

static void pump_build(lv_obj_t *scr)
{
    pg_build(scr, pump_tabs, 3, &ui_font_16);
}

const ui_screen_t ui_scr_pump = { "Pump settings", pump_build, pg_refresh, NULL, NULL };

/* --------------------------------------------------------------------------
 * Gauges: each gauge as a log bar, a tick and a label each decade from 1E-3
 * to 1k mb, the bar going on past each end tick as far as the 1E-3 label
 * reaches past its tick (about 6E-4 to 1800 mb in all), the reading on the
 * right; beside it a card with
 * how the gauge is connected, its model and its signal: the volts for a
 * PCR 280, the last reply's data for the RPT 200 AR ("100023", red with no
 * good reply). The sample space gauge's card opens a list to pick it (Idle
 * only), saved at once: a PCR 280 straight into the rear DIN socket, a
 * PCR 280 through the OmniControl, or the RPT 200 AR on RS-485.
 * ------------------------------------------------------------------------ */
#define G_X0 12    // the bar's left edge in its card
#define G_X1 331   // and its right edge (the last column 330)
#define G_LO (-3)  // the end ticks: 1E-3 mb
#define G_HI 3     // and 1k mb
#define G_DEC 49   // px a decade
#define G_PAD 12   // the bar past each end tick: the 1E-3 label's ink left of its tick

static struct {
    lv_obj_t *card[2], *volts[2], *p[2], *model, *via;
    int32_t fill[2];   // bar fill to this x in the card, -1 none
} gp;

// The list, the PCR 280 direct first: the cfg_pt1_t of each row; the
// card's caption and model for each cfg_pt1_t.
static const cfg_pt1_t pt1_row[CFG_PT1_N] = { CFG_PT1_PCR280_D, CFG_PT1_PCR280, CFG_PT1_RPT200 };
static const char *const pt1_models[CFG_PT1_N] = { "PCR 280 direct", "PCR 280 via OmniControl",
                                                   "RPT 200 AR on RS-485" };
static const char *const pt1_via[CFG_PT1_N] = { "OmniControl", "RS-485", "Direct" };
static const char *const pt1_card[CFG_PT1_N] = { "PCR 280", "RPT 200", "PCR 280" };

static void g_refresh(void);

static void model_pick(int i)
{
    const char *why;
    if (i < 0 || i >= CFG_PT1_N)
        return;
    if (!cfg_set_pt1_model(pt1_row[i], &why)) {
        ui_tell(why);
        return;
    }
    system_save();
    g_refresh();
}

static void model_cb(lv_event_t *e)
{
    (void)e;
    if (seq_mode() != SEQ_IDLE) {
        ui_tell("Go to Idle first. STOP ends the mode.");
        return;
    }
    int sel = 0;
    while (sel < CFG_PT1_N - 1 && pt1_row[sel] != cfg_pt1_model())
        sel++;
    ui_pick("Sample space gauge", pt1_models, CFG_PT1_N, sel, model_pick);
}

// The x in the card for a pressure, log10(mb) x 1000: 1E-3 mb at 24 and
// 1k mb at 318, 12 px of bar outside each (12 to 23 and 319 to 330), so the
// 1E-3 label's ink starts at the bar's left edge.
static int32_t g_x(int32_t log_milli)
{
    int32_t x = G_X0 + ((log_milli - G_LO * 1000) * G_DEC + G_PAD * 1000) / 1000;
    return x < G_X0 ? G_X0 : x > G_X1 ? G_X1 : x;
}

static void g_draw(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(gp.card[i], &a);
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.radius = 2;
    r.bg_color = UI_TRACK;
    const int32_t y = a.y1 + 34;
    lv_area_t bar = { a.x1 + G_X0, y, a.x1 + G_X1 - 1, y + 9 };
    lv_draw_rect(layer, &r, &bar);
    if (gp.fill[i] > G_X0) {
        bar.x2 = a.x1 + gp.fill[i] - 1;
        r.bg_color = UI_FILL;
        lv_draw_rect(layer, &r, &bar);
    }
    lv_draw_label_dsc_t t;
    lv_draw_label_dsc_init(&t);
    t.font = &ui_font_12;
    t.color = UI_MUTED;
    r.radius = 0;
    t.align = LV_TEXT_ALIGN_CENTER;
    for (int d = G_LO; d <= G_HI; d++) {
        int32_t tx = g_x(d * 1000);
        r.bg_color = gp.fill[i] > tx ? UI_CARD : UI_TICK;
        lv_area_t tick = { a.x1 + tx, y, a.x1 + tx, y + 9 };
        lv_draw_rect(layer, &r, &tick);
        char s[8];
        if (d == 3)
            lv_strlcpy(s, "1k", sizeof s);
        else
            gauge_decade(s, sizeof s, d);
        lv_area_t l = { a.x1 + tx - 30, y + 14, a.x1 + tx + 30, y + 28 };
        t.text = s;
        t.text_local = 1;
        lv_draw_label(layer, &t, &l);
    }
}

static void g_card(lv_obj_t *scr, int i, int32_t y, const char *name)
{
    lv_obj_t *c = gp.card[i] = ui_card(scr, 10, y, 343, 76);
    lv_obj_add_event_cb(c, g_draw, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)i);
    ui_label(c, 12, 6, 120, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, name);
    gp.p[i] = ui_label(c, 200, 6, 131, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    gp.fill[i] = -2;
    // How it is connected over the model over its signal: the three lines
    // 4 px lower than an info card's two, so the ink has 13 px over and
    // under it. The sample space gauge's card outlined, with a chevron: a
    // press picks the gauge. "RPT 200 AR" is 96 px,
    // over the card's 85: the card says "RPT 200" (the gauge's RS-485 side
    // is the same with or without AR's analogue and relay connector).
    lv_obj_t *m = ui_info(scr, 361, y, 109, 76, i == 0 ? pt1_via[0] : "Direct");
    ui_set_text(m, "PCR 280");
    lv_obj_t *mc = lv_obj_get_parent(m);
    lv_obj_set_y(lv_obj_get_child(mc, 0), 11);
    lv_obj_set_y(m, 28);
    gp.volts[i] = ui_label(mc, 12, 49, 85, &ui_num_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
    if (i == 0) {
        gp.model = m;
        gp.via = lv_obj_get_child(mc, 0);
        lv_obj_add_flag(mc, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_border_width(mc, 1, 0);
        lv_obj_set_style_border_color(mc, UI_TICK, 0);
        lv_obj_set_style_bg_color(mc, UI_PRESS, LV_STATE_PRESSED);
        lv_obj_add_event_cb(mc, model_cb, LV_EVENT_CLICKED, NULL);
        ui_chev(mc);   // at the middle, beside the model: the caption takes the width
    }
}

static void g_build(lv_obj_t *scr)
{
    memset(&gp, 0, sizeof gp);
    g_card(scr, 0, 48, "Sample space");
    g_card(scr, 1, 132, "Pump line");
}

// The readings, volts and bars, ten times a second (the screen's fast
// call); the strip with the rest at the 0.5 s refresh.
static void g_readings(void)
{
    const io_state_t *io = io_state();
    char b[24];
    static const io_gauge_t g[2] = { IO_PT1, IO_PT2 };
    bool a = io->started && io->aio_ok;
    ui_set_text(gp.via, pt1_via[cfg_pt1_model()]);
    ui_set_text(gp.model, pt1_card[cfg_pt1_model()]);
    for (int i = 0; i < 2; i++) {
        int32_t mv = io->mv[g[i]], am = mv < 0 ? -mv : mv;
        bool bad = false;
        if (i == 0 && io->pt1_rpt) {
            const char *raw = rpt200_raw();
            lv_strlcpy(b, raw[0] ? raw : "----", sizeof b);
            bad = !io->rpt_ok;
        } else if (a) {
            lv_snprintf(b, sizeof b, "%s%ld.%03ld V", mv < 0 ? "-" : "", (long)(am / 1000), (long)(am % 1000));
        } else {
            lv_strlcpy(b, "---- V", sizeof b);
        }
        ui_set_text(gp.volts[i], b);
        ui_set_color(gp.volts[i], bad ? UI_FAULT : UI_TEXT);
        bool ok = gauge_ok(g[i]);
        if (ok) {
            gauge_text(b, sizeof b, gauge_mbar(g[i]));
            lv_strlcpy(b + strlen(b), " mb", sizeof b - strlen(b));
        }
        ui_set_text(gp.p[i], ok ? b : "----");
        ui_set_color(gp.p[i], ok ? UI_TEXT : UI_FAULT);
        int32_t f = ok ? g_x(gauge_log_milli(gauge_mbar(g[i]))) : -1;
        if (f != gp.fill[i]) {
            gp.fill[i] = f;
            lv_obj_invalidate(gp.card[i]);
        }
    }
}

static void g_refresh(void)
{
    g_readings();
    bool s = gauge_ok(IO_PT1), p = gauge_ok(IO_PT2);
    char t[64];
    if (!s && p && io_state()->pt1_rpt && io_state()->started)
        lv_snprintf(t, sizeof t, "Sample space gauge: RPT 200 %s", rpt200_why());
    else
        lv_strlcpy(t, "Sample space gauge: no reading", sizeof t);
    if (s && p)
        ui_status_line();   // a gauge is named only when it is not reading
    else
        ui_strip_set(UI_STRIP_CAUTION, NULL, !s && !p ? "Neither gauge reading: no signal from either"
                                           : !s ? t : "Pump line gauge: no reading");
}

const ui_screen_t ui_scr_gauges = { "Gauges", g_build, g_refresh, g_readings, NULL };

/* --------------------------------------------------------------------------
 * System:
 *   IP address & mask (its page)  MAC address
 *   Date and time                 Network control (toggle)
 *   Firmware      Run time, h     Factory reset   Power
 * ------------------------------------------------------------------------ */
// A key grid in the card style, keys raised as the buttons.
static lv_obj_t *key_grid(lv_obj_t *scr, int32_t w, const char *const *map, lv_event_cb_t cb)
{
    lv_obj_t *kb = lv_buttonmatrix_create(scr);
    lv_obj_set_pos(kb, 10, RY[0]);
    lv_obj_set_size(kb, w, 160);
    lv_buttonmatrix_set_map(kb, map);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(kb, UI_CARD, 0);
    lv_obj_set_style_border_width(kb, 0, 0);
    lv_obj_set_style_radius(kb, 8, 0);
    lv_obj_set_style_pad_all(kb, 8, 0);
    lv_obj_set_style_pad_gap(kb, 6, 0);
    lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, UI_BG, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(kb, UI_PRESS, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_radius(kb, 6, LV_PART_ITEMS);
    lv_obj_set_style_border_side(kb, LV_BORDER_SIDE_BOTTOM, LV_PART_ITEMS);
    lv_obj_set_style_border_width(kb, 2, LV_PART_ITEMS);
    lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_border_color(kb, UI_PICK(0xAEB9C4, 0x0B0F13), LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
    lv_obj_set_style_text_font(kb, &ui_font_16, LV_PART_ITEMS);
    lv_obj_set_style_text_color(kb, UI_TEXT, LV_PART_ITEMS);
    lv_obj_add_event_cb(kb, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return kb;
}

// The address and mask are saved as they are set, as is Network control.
// A save that fails says so; the header's unsaved icon then shows.
static void system_save(void)
{
    const char *why;
    char t[96];
    if (!cfg_save_system(&why)) {
        lv_snprintf(t, sizeof t, "In use, not saved: %s", why);
        ui_msg(t);
    }
}

// A switch on a card that takes the press (Network control).
static lv_obj_t *card_switch(lv_obj_t *c, int32_t w, int32_t h)
{
    lv_obj_t *sw = lv_switch_create(c);
    lv_obj_set_size(sw, w, h);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -12, 0);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);   // the card takes the press
    lv_obj_set_style_bg_color(sw, TRACK_GREY, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, UI_BLUE, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_anim_duration(sw, 0, 0);
    return sw;
}

static void switch_show(lv_obj_t *sw, bool on)
{
    if (lv_obj_has_state(sw, LV_STATE_CHECKED) != on)
        lv_obj_set_state(sw, LV_STATE_CHECKED, on);
}

static struct { ecard_t net; lv_obj_t *mac, *fw, *hrs, *rsw, *rtext, *clock; } nn;

static void nn_go(lv_event_t *e) { ui_open((const ui_screen_t *)lv_event_get_user_data(e)); }

static void remote_cb(lv_event_t *e)
{
    (void)e;
    cfg_set_remote(!cfg_remote());
    switch_show(nn.rsw, cfg_remote());
    system_save();
}

static void power_cb(lv_event_t *e)
{
    (void)e;
    ui_shutdown_ask();   // the power icon's question
}

static void reset_cb(lv_event_t *e)
{
    (void)e;
    ui_factory_reset_ask();
}

static void nn_build(lv_obj_t *scr)
{
    memset(&nn, 0, sizeof nn);
    ecard_make(&nn.net, scr, 10, RY[0], 226, "IP address & mask", nn_go, (void *)&ui_scr_netaddr);
    nn.mac = ui_info(scr, 244, RY[0], 226, RH, "MAC address");
    nn.clock = ui_info(scr, 10, RY[1], 226, RH, "Date and time");
    lv_obj_t *c = ui_card(scr, 244, RY[1], 226, RH);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, remote_cb, LV_EVENT_PRESSED, NULL);
    ui_label(c, 12, 5, 150, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "Network control");
    nn.rtext = ui_label(c, 12, 27, 150, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, "");
    nn.rsw = card_switch(c, 52, 26);
    ui_tabular(nn.clock);   // it ticks
    // The version (the build date is on the turning-on screen) and the run
    // time over the controller's life.
    nn.fw = ui_info(scr, 10, RY[2], 109, RH, "Firmware");
    nn.hrs = ui_info(scr, 127, RY[2], 109, RH, "Run time, h");
    lv_obj_t *r = ui_btn(scr, 244, RY[2], 109, RH, UI_SECONDARY, "Factory reset", reset_cb, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(r, 0), &lv_font_montserrat_14, 0);
    lv_obj_t *p = ui_btn(scr, 361, RY[2], 109, RH, UI_DARK, LV_SYMBOL_POWER "  Power", power_cb, NULL);
    lv_obj_set_style_radius(p, 6, 0);
    lv_obj_set_style_text_align(lv_obj_get_child(p, 0), LV_TEXT_ALIGN_CENTER, 0);
}

// "192.168.1.101/24" from the address and mask in use (boot: the ones the
// link started with) or the ones saved for the next restart.
static const char *net_short(char *t, size_t n, bool boot)
{
    uint32_t ip, mask, m;
    char a[48];
    if (boot) {
        char bi[16], bm[16];
        ethlink_boot_addr(bi, bm);
        lv_snprintf(a, sizeof a, "%s %s", bi, bm);
    } else {
        cfg_net(&ip, &mask);
        netaddr_text(a, sizeof a, ip, mask);   // "a.b.c.d m.m.m.m[ (build default)]"
    }
    char *sp = strchr(a, ' ');
    if (!sp) {
        lv_strlcpy(t, a, n);
        return t;
    }
    *sp = '\0';
    char *end = strchr(sp + 1, ' ');
    if (end)
        *end = '\0';
    int bits = 0;
    if (netaddr_parse(sp + 1, &m))
        for (; m & 0x80000000u; m <<= 1)
            bits++;
    lv_snprintf(t, n, "%s/%d", a, bits);
    return t;
}

// The run time in 0.1 h; whole hours from 10,000,000 h, so the card holds
// the largest count (hours.h).
static const char *run_time_text(char *t, size_t n)
{
    uint32_t tenths = hours_minutes() / 6;
    if (tenths < 100000000u)
        return fixed_fmt(t, n, (int64_t)tenths, 1);
    lv_snprintf(t, n, "%lu", (unsigned long)(tenths / 10));
    return t;
}

static void nn_refresh(void)
{
    char t[64], n2[32];
    ui_set_text(nn.net.v, net_short(t, sizeof t, true));
#if XGC_LINK_ETHERNET
    ui_set_text(nn.mac, ethlink_mac()[0] ? ethlink_mac() : "Not read");
#else
    ui_set_text(nn.mac, "None (host build)");
#endif
    ui_set_text(nn.fw, XGC_FW_VERSION);
    ui_set_text(nn.hrs, run_time_text(n2, sizeof n2));
    switch_show(nn.rsw, cfg_remote());
    ui_set_text(nn.rtext, cfg_remote() ? "On: network can set" : "Off: network read only");
    // "14/11/26 13:29:34" (DD/MM/YY); the clock is set by TIME SET.
    const char *iso = rtclock_iso();
    if (iso[0] && strlen(iso) >= 19)
        lv_snprintf(t, sizeof t, "%.2s/%.2s/%.2s %.8s", iso + 8, iso + 5, iso + 2, iso + 11);
    else
        lv_strlcpy(t, "Not set", sizeof t);
    ui_set_text(nn.clock, t);
    // A new address waiting for the restart, else the status line as on
    // the other pages (the address is always static, so the page
    // does not say so).
    if (cfg_net_restart_due()) {
        lv_snprintf(t, sizeof t, "After restart: %s", net_short(n2, sizeof n2, false));
        ui_strip_set(UI_STRIP_INFO, LV_SYMBOL_SETTINGS, t);
    } else {
        ui_status_line();
    }
}

const ui_screen_t ui_scr_namenet = { "System", nn_build, nn_refresh, NULL, NULL };

/* IP address & mask: digits and dots for the address and the mask; Use
 * saves them for the next restart. */
static struct {
    lv_obj_t *kb, *box[2], *val[2];
    char buf[2][16];
    int sel;
} na;

static const char *const na_map[] = {
    "1", "2", "3", "\n",
    "4", "5", "6", "\n",
    "7", "8", "9", "\n",
    ".", "0", LV_SYMBOL_BACKSPACE, ""
};

static void na_show(void)
{
    for (int i = 0; i < 2; i++) {
        ui_set_text(na.val[i], na.buf[i][0] ? na.buf[i] : "None");
        ui_set_color(na.val[i], na.buf[i][0] ? UI_TEXT : UI_MUTED);
        lv_obj_set_style_border_opa(na.box[i], i == na.sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }
}

static void na_key(lv_event_t *e)
{
    (void)e;
    const char *k = lv_buttonmatrix_get_button_text(na.kb, lv_buttonmatrix_get_selected_button(na.kb));
    char *b = na.buf[na.sel];
    size_t n = strlen(b);
    if (!k)
        return;
    if (!strcmp(k, LV_SYMBOL_BACKSPACE)) {
        if (n)
            b[n - 1] = '\0';
    } else if (n < 15) {
        b[n] = k[0];
        b[n + 1] = '\0';
    }
    na_show();
}

static void na_pick(lv_event_t *e)
{
    na.sel = (int)(intptr_t)lv_event_get_user_data(e);
    na_show();
}

static void na_use(lv_event_t *e)
{
    (void)e;
    uint32_t ip, mask;
    const char *why;
    char t[48];
    if (!netaddr_parse(na.buf[0], &ip) || !netaddr_parse(na.buf[1], &mask)) {
        ui_msg("Enter both as four numbers with dots, e.g. 192.168.1.50");
        return;
    }
    uint32_t dip, dmask;
    if (netaddr_parse(XGC_IP, &dip) && netaddr_parse(XGC_MASK, &dmask) && ip == dip && mask == dmask)
        ip = mask = 0;   // the build default
    if (!cfg_set_net(ip, mask, &why)) {
        ui_msg(strncmp(why, "mask", 4) == 0 ? "Mask not valid. Example: 255.255.255.0" : why);
        return;
    }
    netaddr_text(t, sizeof t, ip, mask);
    events_add("CFG", "IP address set to %s (screen)", t);
    ui_back();
    system_save();
}

// Default fills the two fields; Use keeps them.
static void na_default(lv_event_t *e)
{
    (void)e;
    lv_strlcpy(na.buf[0], XGC_IP, sizeof na.buf[0]);
    lv_strlcpy(na.buf[1], XGC_MASK, sizeof na.buf[1]);
    na.sel = 0;
    na_show();
}

static void na_build(lv_obj_t *scr)
{
    uint32_t ip, mask;
    char t[48];
    cfg_net(&ip, &mask);
    netaddr_text(t, sizeof t, ip, mask);   // "a.b.c.d m.m.m.m[ (build default)]"
    char *sp = strchr(t, ' ');
    if (sp)
        *sp = '\0';
    lv_strlcpy(na.buf[0], t, sizeof na.buf[0]);
    na.buf[1][0] = '\0';
    if (sp) {
        char *end = strchr(sp + 1, ' ');
        if (end)
            *end = '\0';
        lv_strlcpy(na.buf[1], sp + 1, sizeof na.buf[1]);
    }
    na.sel = 0;
    na.kb = key_grid(scr, 226, na_map, na_key);
    static const char *const cap[2] = { "Address", "Mask" };
    for (int i = 0; i < 2; i++) {
        na.val[i] = ui_info(scr, 244, RY[i], 226, RH, cap[i]);
        na.box[i] = lv_obj_get_parent(na.val[i]);
        // Selected for typing: a blue edge, as the keypad's entry field.
        lv_obj_set_style_border_color(na.box[i], UI_BLUE, 0);
        lv_obj_set_style_border_width(na.box[i], 2, 0);
        lv_obj_set_style_pad_all(na.box[i], -2, 0);   // children keep their place
        lv_obj_set_style_bg_color(na.box[i], UI_PRESS, LV_STATE_PRESSED);
        lv_obj_add_flag(na.box[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(na.box[i], na_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    ui_btn(scr, 244, RY[2], 109, RH, UI_PRIMARY, "Use", na_use, NULL);
    ui_btn(scr, 361, RY[2], 109, RH, UI_SECONDARY, "Default", na_default, NULL);
    na_show();
}

static void na_refresh(void)
{
    ui_strip_set(UI_STRIP_INFO, LV_SYMBOL_SETTINGS, "Use saves it. A restart puts it in use.");
}

const ui_screen_t ui_scr_netaddr = { "IP address & mask", na_build, na_refresh, NULL, NULL };
