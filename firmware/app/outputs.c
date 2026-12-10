#include "lvgl.h"        // lv_tick_get
#include "io.h"
#include "events.h"
#include "cfg.h"
#include "outputs.h"

static bool pilot;
static int16_t he;                     // 0.1 %
static uint32_t he_zero_ms, pilot_off_ms, pilot_on_ms;
static uint32_t he_open_ms;             // when the helium command last went above 0
static bool he_was, pilot_was;          // each has been on since start-up
static int16_t he_last;                // the last opening above 0
static int16_t he_peak;                // the largest command since out_helium_peak last ran

static void write(void) { io_out(pilot, he); }

bool out_pilot(void) { return pilot; }
int16_t out_helium_cmd(void) { return he; }

// Low temp opens the helium valve for pulses of 0.1 s up: shorter than the
// screens' refresh and the trend's second. The screens show an opening for
// OUT_SHOWN_MS from its start at the least, so a pulse is seen and a longer
// opening shows shut as it shuts; the trend takes the largest command in
// its second.
int16_t out_helium_shown(void)
{
    return he ? he : he_last && lv_tick_elaps(he_open_ms) < OUT_SHOWN_MS ? he_last : 0;
}

int16_t out_helium_peak(void)
{
    int16_t p = he_peak > he ? he_peak : he;
    he_peak = he;
    return p;
}

int out_pump_pos(void)
{
    const io_state_t *s = io_state();
    if (cfg_reeds_off()) {
        // As commanded, once the valve switch wait has passed since the
        // change; shut from start-up.
        uint32_t wait = (uint32_t)cfg_get(CFG_CK_WAIT) * 1000u;
        if (pilot)
            return lv_tick_elaps(pilot_on_ms) >= wait ? OUT_POS_OPEN : OUT_POS_MOVING;
        return !pilot_was || lv_tick_elaps(pilot_off_ms) >= wait ? OUT_POS_SHUT : OUT_POS_MOVING;
    }
    return (s->zso ? OUT_POS_OPEN : 0) | (s->zsc ? OUT_POS_SHUT : 0);
}

// The pump valve as the screens show it (outputs.h).
int out_pump_shown(void)
{
    if (cfg_reeds_off())
        return pilot ? OUT_POS_OPEN : OUT_POS_SHUT;
    int r = out_pump_pos();
    uint32_t wait = (uint32_t)cfg_get(CFG_CK_WAIT) * 1000u;
    if (pilot && r == OUT_POS_SHUT && lv_tick_elaps(pilot_on_ms) < wait)
        return OUT_POS_MOVING;
    if (!pilot && pilot_was && r == OUT_POS_OPEN && lv_tick_elaps(pilot_off_ms) < wait)
        return OUT_POS_MOVING;
    return r;
}

bool out_reeds_shut(void) { return out_pump_pos() == OUT_POS_SHUT; }

bool out_reeds_open(void) { return out_pump_pos() == OUT_POS_OPEN; }

const char *out_pump_word(void)
{
    static const char *const w[4] = { "MOVING", "OPEN", "SHUT", "FAULT" };
    if (!io_state()->dio_ok) return "NONE";
    return w[out_pump_pos()];
}

// The time since the helium command went to 0, or since the pilot went
// off: as long as wanted if it never was on.
static bool dead_past(bool was, uint32_t since)
{
    return !was || lv_tick_elaps(since) >= OUT_DEAD_MS;
}

bool out_pump(bool open, const char **why)
{
    if (open == pilot)
        return true;
    if (open) {
        if (he != 0) {
            *why = "Shut the helium valve first";
            return false;
        }
        if (!dead_past(he_was, he_zero_ms)) {
            *why = "Wait for the helium valve to shut";
            return false;
        }
    }
    pilot = open;
    if (open) {
        pilot_was = true;
        pilot_on_ms = lv_tick_get();
    } else {
        pilot_off_ms = lv_tick_get();
    }
    write();
    return true;
}

bool out_helium(int16_t pm, const char **why)
{
    if (pm < 0) pm = 0;
    if (pm > 1000) pm = 1000;
    if (pm == he)
        return true;
    if (pm > 0) {
        if (pilot) {
            *why = "Shut the pump valve first";
            return false;
        }
        if (!dead_past(pilot_was, pilot_off_ms)) {
            *why = "Wait for the pump valve to shut";
            return false;
        }
        if (!out_reeds_shut()) {
            *why = "Pump valve not shown shut";
            return false;
        }
        if (he == 0)
            he_open_ms = lv_tick_get();
        he_was = true;
        he_last = pm;
        if (pm > he_peak)
            he_peak = pm;
    } else {
        he_zero_ms = lv_tick_get();
    }
    he = pm;
    write();
    return true;
}

void out_safe(void)
{
    if (he != 0) {
        he = 0;
        he_zero_ms = lv_tick_get();
    }
    if (pilot) {
        pilot = false;
        pilot_off_ms = lv_tick_get();
    }
    write();
}

void out_task(void)
{
    if (he == 0)
        return;
    // The interlocks hold while the helium valve is open: the command goes
    // to 0 at once when one fails, whatever asked for it.
    const char *cut = NULL;
    if (pilot)
        cut = "pump valve pilot on";   // not reachable through out_pump
    else if (!out_reeds_shut())
        cut = "pump valve no longer shown shut";
    if (!cut)
        return;
    he = 0;
    he_zero_ms = lv_tick_get();
    write();
    events_add("IO", "Helium valve shut: %s", cut);
}
