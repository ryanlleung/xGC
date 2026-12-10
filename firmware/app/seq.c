#include <stdarg.h>
#include <string.h>

#include "lvgl.h"        // lv_tick_get, lv_snprintf
#include "tick.h"
#include "spi1.h"       // SPI1_AIO_BUS, SPI1_DIO_BUS
#include "io.h"
#include "rpt200.h"     // rpt200_why, for F-2
#include "gauges.h"
#include "outputs.h"
#include "cfg.h"
#include "events.h"
#include "valvelog.h"
#include "seq.h"

#define TICK_MS        100     // the sequences act every 100 ms; the checks every pass
#define F2_CONFIRM_MS  1000    // a gauge signal out of range this long: F-2
#define F3_CONFIRM_MS  2000    // PSL-1 open this long: F-3 (fixed constant)
#define F4_CONFIRM_MS  1000    // the valve off its proven position this long: F-4
#define REACH_MS       300     // a pump-down ends once the sample space gauge has read at or under its level this long
/* F-5 with the pump valve open: a pump-down counts as stalled above the
 * pumping down alarm level when the sample space gauge has not fallen 10 %
 * in the pumping down alarm time; the Pump page shows that count from
 * STALL_SHOW_MS on, as a pump-down that keeps falling starts it again every
 * few seconds. The vacuum, once Pump to is reached (the pumped down alarm
 * level in High temp), counts as lost above the pumped down alarm level (or
 * Pump to, if higher; not in High temp) for the pumped down alarm time. */
#define STALL_SHOW_MS  30000
enum { RUNNING, DONE };

typedef enum { STEP_NONE, STEP_PUMP, STEP_SHUT, STEP_SETTLE, STEP_FILL, STEP_HOLD, STEP_FLOW, STEP_FINAL } step_t;
static const char *const step_word[] = { "", "pump", "shut", "settle", "fill", "hold", "flow", "final pump" };

/* Low temp's fill, in phases: what to do next (GO), the fill opening
 * without a break under half the setpoint (FEED), one pulse of the fill
 * opening (PULSE), both valves shut until the reading is steady (WAIT). */
enum { LT_GO, LT_FEED, LT_PULSE, LT_WAIT };

/* Low temp's wait for a steady reading, after the gas let in and in its
 * settle step: the gauge catches up, slower the larger the sample space.
 * Steady: the sample space gauge moved by less than STEADY_PCT % over the last STEADY_MS,
 * WAIT_MIN_MS at the least; the wait ends at the Settle setting
 * (LT_SETTLE, 0.1 s) whatever the reading does, so a Settle under
 * WAIT_MIN_MS is the whole wait. Fixed constants. */
#define STEADY_MS    3000
#define STEADY_PCT   2
#define WAIT_MIN_MS  5000
#define STEADY_N     (STEADY_MS / TICK_MS + 1)   // readings, one a tick, spanning STEADY_MS

static const char *const mode_name[SEQ_N] = { "Idle", "Purge", "Low temp", "High temp", "Sample change", "Manual" };
static const char *const mode_word[SEQ_N] = { "IDLE", "PURGE", "LOW TEMP", "HIGH TEMP", "SAMPLE CHANGE", "MANUAL" };

static struct {
    seq_mode_t mode;
    step_t step;
    int cycle;               // Purge, 1 to the cycles setting
    uint32_t tick_ms;        // the last sequence tick
    uint32_t step_ms;        // when the step started
    uint32_t reach_ms;       // a pump-down: since when the sample space gauge has read at or under its level, 0 = not
    // Low temp fill: the phase (LT_), since when (a pulse: since out_helium
    // took its opening), and the wait's readings, mbar.
    uint8_t ph;
    bool he_took;
    bool at_sp;              // a pulse reached the setpoint: hold after its wait
    bool fed;                // the fill has had a feed
    int32_t feed_to;         // where the next feed stops, 0.001 mbar (0: half the setpoint)
    uint32_t ph_ms;
    float hist[STEADY_N];
    uint8_t hist_n, hist_i;
} s;

// OFF: every start, and Shut down from Idle.
#define OFF_WHY "Controller is off: turn it on first"
static struct {
    bool off;
    bool on_net;             // the last turn on was from the network
} pw;

// The pump valve: the position commanded and whether the reeds proved it;
// how long its last moves took (the Pump page).
static struct {
    bool open;               // commanded
    bool cmd;                // the pilot took the command
    uint32_t cmd_ms;
    bool proven;
    bool timing;             // valve_to sent the command: time the move
    int32_t took_ms[2];      // the last shut [0] and open [1], ms; -1 none yet; kept in flash (valvelog.h)
    bool shut_check;         // shut by to_idle and not shown shut yet: proven in Idle (seq_task)
} v;

/* --------------------------------------------------------------------------
 * Faults
 * ------------------------------------------------------------------------ */
/* In the order the controller depends on them: the I/O boards, the gauges,
 * then along the gas path from the helium supply through the pump valve to
 * the pump. */
enum { F1, F2, F3, F4, F5, F_N };
static const char *const f_tag[F_N] = { "F-1", "F-2", "F-3", "F-4", "F-5" };
static const char *const f_name[F_N] = {
    "I/O board fault", "Pressure signal lost", "Helium supply lost", "Pump valve did not follow", "Pump not ready",
};
static struct {
    bool on;
    uint32_t order;          // latch order
    uint64_t at_ms;
    char text[80];
} faults[F_N];
static uint32_t fault_order;

// Helium let into the sample space since it was last pumped under 1 mb.
// Only a pump-down clears it: gas leaves the space only through the pump
// valve, and a gauge plug coming out or going in gives one low reading.
static bool he_in;

// Condition timers for the checks: since when each has held, 0 = not.
// f5: the pump line with the pump valve shut; f5_open: the vacuum with it
// open; f5_stall: a pump-down not falling.
static struct {
    uint32_t f2[2], f3, f4_both, f4_left, f5, f5_open, f5_stall;
} since;

/* W-1, a warning: a gauge above the top of its measuring range with its
 * reading good (gauge_over: a PCR 280 above 1500 mbar, under 9.5 V, else
 * F-2; the RPT 200 AR above 1200 mbar). On after W1_CONFIRM_MS over, off
 * after as long back in range; each gauge on its own. tag and top: the
 * gauge's name and range top as it came on. */
#define W1_CONFIRM_MS 1000
static struct {
    bool on[2];
    uint32_t up[2], down[2];
    const char *tag[2];
    int top[2];
} w1;

/* F-5 with the pump valve open and proven: armed once the sample space gauge has read at or
 * under Pump to (the pumped down alarm level in High temp) for REACH_MS, each time the
 * valve opens. */
static struct {
    uint32_t reach_ms;       // since when the sample space gauge has read at or under that level, 0 = not
    bool armed;              // that level reached since the valve proved open
} vac;

static void to_idle(void);
static int start_checks(seq_mode_t m, const char **why, bool change);

static void vac_clear(void)
{
    vac.reach_ms = 0;
    vac.armed = false;
}

// The checks that run only outside Idle start again.
static void since_running_clear(void)
{
    since.f4_both = since.f4_left = since.f3 = since.f5 = since.f5_open = since.f5_stall = 0;
    vac_clear();
}

static uint32_t now_ms(void) { return lv_tick_get(); }

// Starts or clears a condition timer; true once it has held for ms.
static bool held(uint32_t *t, bool cond, uint32_t ms)
{
    if (!cond) {
        *t = 0;
        return false;
    }
    if (*t == 0)
        *t = now_ms() | 1;   // 0 means not timing
    // | 1 can put the start 1 ms ahead of now: that reads as a wrapped
    // (huge) time, so a time past half the range counts as not yet.
    uint32_t e = lv_tick_elaps(*t);
    return e < 0x80000000u && e >= ms;
}

static const char *mbar(char *b, size_t n, int32_t mmbar)
{
    if (mmbar == INT32_MIN) {
        lv_snprintf(b, n, "no reading");
        return b;
    }
    char t[16];
    lv_snprintf(b, n, "%s mbar", gauge_text(t, sizeof t, (float)mmbar / 1000.0f));
    return b;
}

static void fault(int f, const char *fmt, ...)
{
    if (faults[f].on)
        return;
    va_list ap;
    va_start(ap, fmt);
    lv_vsnprintf(faults[f].text, sizeof faults[f].text, fmt, ap);
    va_end(ap);
    faults[f].on = true;
    faults[f].order = ++fault_order;
    faults[f].at_ms = tick_ms();
    events_add(f_tag[f], "%s", faults[f].text);
    if (s.mode != SEQ_IDLE)
        events_add("MODE", "%s ended by %s: both valves off, Idle", mode_name[s.mode], f_tag[f]);
    to_idle();
    if (f == F4)
        v.shut_check = false;   // said once: a Reset does not bring it back
}

static bool can_reset(int f)
{
    const io_state_t *io = io_state();
    int32_t p;
    switch (f) {
    case F1: return io->aio_ok && io->dio_ok && io->dio_fault == 0;
    case F2: return gauge_ok(IO_PT1) && gauge_ok(IO_PT2);
    case F3: return io->psl;
    case F5: p = gauge_mmbar(IO_PT2); return p != INT32_MIN && p <= cfg_get(CFG_CK_FAULT);
    default: return true;   // F-4
    }
}

const char *seq_over_range(void)
{
    static char t[16];
    const bool s1 = w1.on[IO_PT1], s2 = w1.on[IO_PT2];
    if (!s1 && !s2)
        return NULL;
    if (s1 && s2)
        lv_snprintf(t, sizeof t, "%s and %s", w1.tag[IO_PT1], w1.tag[IO_PT2]);
    else
        lv_strlcpy(t, s1 ? w1.tag[IO_PT1] : w1.tag[IO_PT2], sizeof t);
    return t;
}

int seq_over_range_top(void)
{
    const bool s1 = w1.on[IO_PT1], s2 = w1.on[IO_PT2];
    return s1 == s2 ? 0 : s1 ? w1.top[IO_PT1] : w1.top[IO_PT2];
}

int seq_fault_count(void)
{
    int n = 0;
    for (int f = 0; f < F_N; f++)
        n += faults[f].on;
    return n;
}

bool seq_fault_get(int i, seq_fault_t *o)
{
    // The i-th latched, oldest first.
    uint32_t after = 0;
    for (int k = 0; k <= i; k++) {
        int best = -1;
        for (int f = 0; f < F_N; f++)
            if (faults[f].on && faults[f].order > after && (best < 0 || faults[f].order < faults[best].order))
                best = f;
        if (best < 0)
            return false;
        after = faults[best].order;
        if (k == i) {
            o->tag = f_tag[best];
            o->name = f_name[best];
            o->text = faults[best].text;
            o->age_ms = tick_ms() - faults[best].at_ms;
            o->can_reset = can_reset(best);
            return true;
        }
    }
    return false;
}

void seq_reset(char *left, size_t n)
{
    size_t k = 0;
    left[0] = '\0';
    for (int f = 0; f < F_N; f++) {
        if (!faults[f].on)
            continue;
        if (can_reset(f)) {
            faults[f].on = false;
            events_add("OK", "%s reset", f_tag[f]);
        } else if (k < n) {
            k += (size_t)lv_snprintf(left + k, n - k, "%s%s", k ? ", " : "", f_tag[f]);
        }
    }
    // A cause that cleared and came back starts its timer again.
    memset(&since, 0, sizeof since);
}

/* --------------------------------------------------------------------------
 * The pump valve
 * ------------------------------------------------------------------------ */
static const char *reeds_text(void)
{
    static const char *const t[4] = { "neither reed closed", "only the open reed closed",
                                       "only the shut reed closed", "both reeds closed" };
    const io_state_t *io = io_state();
    return t[(io->zso ? 1 : 0) | (io->zsc ? 2 : 0)];
}

// True once out_helium took the command; refused in the dead time, it is
// tried again next tick.
static bool helium(int32_t pm)
{
    const char *why;
    if (pm < 0) pm = 0;
    if (pm > 1000) pm = 1000;
    return out_helium((int16_t)pm, &why);
}

// Commands the pump valve and proves it by the reeds within the valve
// switch wait (F-4). True once proven. With Disable valve switches On the
// wait itself proves it (out_pump_pos): no F-4, and the move is not timed.
static bool valve_to(bool open)
{
    if (open != v.open) {
        v.open = open;
        v.cmd = false;
        v.proven = false;
    }
    if (!v.cmd) {
        const char *why;
        if (open)
            helium(0);
        if (!out_pump(open, &why))
            return false;   // the dead time after the helium valve: next tick
        v.cmd = true;
        v.cmd_ms = now_ms();
        v.timing = !cfg_reeds_off();
    }
    if (v.proven)
        return true;
    if (open ? out_reeds_open() : out_reeds_shut()) {
        v.proven = true;
        if (v.timing) {
            v.took_ms[open] = (int32_t)lv_tick_elaps(v.cmd_ms);
            valvelog_save(v.took_ms);
        }
        v.timing = false;
        return true;
    }
    int32_t wait = cfg_get(CFG_CK_WAIT);
    if (!cfg_reeds_off() && lv_tick_elaps(v.cmd_ms) >= (uint32_t)wait * 1000u)
        fault(F4, "Pump valve did not %s within %ld s: %s", open ? "open" : "shut", (long)wait, reeds_text());
    return false;
}

// The safe state: both outputs off, Idle. A shut the reeds have not shown
// yet (the valve open, or shutting in the mode that ends) goes on being
// proven in Idle (seq_task), as valve_to does in a mode.
static void to_idle(void)
{
    if (v.open || !v.cmd || (s.mode != SEQ_IDLE && !v.proven))
        v.shut_check = true;
    v.timing = false;   // shut by out_safe: no reeds read here to time it
    out_safe();
    s.mode = SEQ_IDLE;
    s.step = STEP_NONE;
    if (v.open || !v.cmd) {
        v.open = false;
        v.cmd = true;
        v.cmd_ms = now_ms();
    }
    v.proven = false;
}

/* --------------------------------------------------------------------------
 * Steps
 * ------------------------------------------------------------------------ */
// Low temp's band, 0.001 mbar: its percent of the setpoint, or the band
// minimum if that is bigger.
static int32_t lt_band(int32_t sp)
{
    int32_t pct = (int32_t)((int64_t)sp * cfg_get(CFG_LT_BAND) / 1000);
    int32_t min = cfg_get(CFG_LT_BAND_MIN);
    return pct > min ? pct : min;
}

static void set_step(step_t st)
{
    char a[24], b[24];
    s.step = st;
    s.step_ms = now_ms();
    s.reach_ms = 0;
    s.ph = LT_GO;
    s.he_took = false;
    s.at_sp = false;
    s.fed = false;
    s.feed_to = 0;
    s.ph_ms = s.step_ms;
    s.hist_n = 0;
    switch (s.mode) {
    case SEQ_PURGE:
        if (st == STEP_PUMP)
            events_add("STEP", "Purge %d/%ld pump down to %s", s.cycle, (long)cfg_get(CFG_PU_CYCLES),
                       mbar(a, sizeof a, cfg_get(CFG_PUMP_TO)));
        else if (st == STEP_SETTLE)
            events_add("STEP", "Purge %d/%ld settle %ld s, both valves shut", s.cycle, (long)cfg_get(CFG_PU_CYCLES),
                       (long)cfg_get(CFG_PU_SETTLE));
        else if (st == STEP_FILL)
            events_add("STEP", "Purge %d/%ld fill to %s", s.cycle, (long)cfg_get(CFG_PU_CYCLES),
                       mbar(a, sizeof a, cfg_get(CFG_PU_FILL_TO)));
        else if (st == STEP_FINAL)
            events_add("STEP", "Purge final pump down to %s", mbar(a, sizeof a, cfg_get(CFG_PUMP_TO)));
        break;
    case SEQ_LOW:
        if (st == STEP_PUMP)
            events_add("STEP", "Low temp pump down to %s first", mbar(a, sizeof a, cfg_get(CFG_PUMP_TO)));
        else if (st == STEP_SETTLE)
            events_add("STEP", "Low temp settle: both valves shut until the reading is steady");
        else if (st == STEP_FILL)
            events_add("STEP", "Low temp fill to %s from %s", mbar(a, sizeof a, cfg_get(CFG_LT_SP)),
                       mbar(b, sizeof b, gauge_mmbar(IO_PT1)));
        else if (st == STEP_HOLD)
            events_add("STEP", "Low temp hold at %s", mbar(a, sizeof a, gauge_mmbar(IO_PT1)));
        break;
    case SEQ_HIGH:
        if (st == STEP_PUMP)
            events_add("STEP", "High temp pump: pump valve open until the mode ends");
        break;
    case SEQ_SAMPLE:
        if (st == STEP_FLOW)
            events_add("STEP", "Sample change flow: helium valve %ld.%ld %%", (long)(cfg_get(CFG_SC_OPEN) / 10),
                       (long)(cfg_get(CFG_SC_OPEN) % 10));
        break;
    default:
        break;
    }
}

// A pump-down and a fill run until the sample space gauge reaches the target, however long
// that takes: STOP or a fault ends them otherwise. A pump-down ends once
// the sample space gauge has read at or under its level for REACH_MS: a gauge plug coming out
// or going in gives one reading on the way to or from 0 V, low and still in
// range, and that one reading must not end the step (nor set Purged).
static int pump_down(int32_t target)
{
    if (!valve_to(true))
        return RUNNING;
    int32_t p = gauge_mmbar(IO_PT1);
    return held(&s.reach_ms, p != INT32_MIN && p <= target, REACH_MS) ? DONE : RUNNING;
}

static int fill_to(int32_t target, int32_t pm)
{
    if (!valve_to(false))
        return RUNNING;
    int32_t p = gauge_mmbar(IO_PT1);
    if (p == INT32_MIN) {
        helium(0);   // F-2 follows
        return RUNNING;
    }
    if (p >= target) {
        helium(0);
        return DONE;
    }
    helium(pm);
    return RUNNING;
}

static void enter(seq_mode_t m, const char *how)
{
    s.mode = m;
    s.cycle = 1;
    v.shut_check = false;   // the mode's own steps prove the valve (valve_to)
    events_add("MODE", "%s started (%s)", mode_name[m], how);
    int32_t p = gauge_mmbar(IO_PT1);
    switch (m) {
    case SEQ_PURGE:
        cfg_set_purged(false);
        set_step(STEP_PUMP);
        break;
    case SEQ_LOW:
        set_step(p != INT32_MIN && p > cfg_get(CFG_LT_SP) + lt_band(cfg_get(CFG_LT_SP)) ? STEP_PUMP : STEP_SHUT);
        break;
    case SEQ_HIGH:
        set_step(STEP_PUMP);
        break;
    case SEQ_SAMPLE:
        cfg_set_purged(false);
        set_step(STEP_SHUT);
        break;
    default:
        set_step(STEP_NONE);
        break;
    }
}

static void run_purge(void)
{
    int32_t cycles = cfg_get(CFG_PU_CYCLES);
    switch (s.step) {
    case STEP_PUMP:
        if (pump_down(cfg_get(CFG_PUMP_TO)) == DONE)
            set_step(STEP_SHUT);
        break;
    case STEP_SHUT:
        if (valve_to(false))
            set_step(STEP_SETTLE);
        break;
    case STEP_SETTLE:
        // Both valves shut for the settle time before the fill.
        valve_to(false);
        helium(0);
        if (lv_tick_elaps(s.step_ms) >= (uint32_t)cfg_get(CFG_PU_SETTLE) * 1000u)
            set_step(STEP_FILL);
        break;
    case STEP_FILL:
        if (fill_to(cfg_get(CFG_PU_FILL_TO), cfg_get(CFG_PU_FILL_OPEN)) != DONE)
            break;
        if (s.cycle < cycles) {
            s.cycle++;
            set_step(STEP_PUMP);
        } else {
            set_step(STEP_FINAL);
        }
        break;
    case STEP_FINAL:
        if (pump_down(cfg_get(CFG_PUMP_TO)) != DONE)
            break;
        // Purged set, then Low temp from the pumped space, the next step of
        // the work; it starts as a change does: the safe state first, then
        // its own steps. A start check that refuses ends in Idle.
        cfg_set_purged(true);
        {
            const char *why;
            if (start_checks(SEQ_LOW, &why, true)) {
                events_add("MODE", "Purge complete: Purged set, both valves off, Idle. Low temp refused: %s", why);
                to_idle();
                break;
            }
            events_add("MODE", "Purge complete: Purged set, Low temp starts");
            to_idle();
            since_running_clear();
            enter(SEQ_LOW, "after Purge");
        }
        break;
    default:
        break;
    }
}

static void wait_begin(void)
{
    s.ph = LT_WAIT;
    s.ph_ms = now_ms();
    s.hist_n = 0;
}

// Low temp's wait (from ph_ms): true once the reading is steady, or at the
// longest wait. No reading starts the window again (F-2 follows).
static bool wait_done(void)
{
    uint32_t e = lv_tick_elaps(s.ph_ms);
    if (e >= (uint32_t)cfg_get(CFG_LT_SETTLE) * 100u)   // 0.1 s
        return true;
    float p = gauge_mbar(IO_PT1);
    if (!(p > 0.0f)) {
        s.hist_n = 0;
        return false;
    }
    s.hist[s.hist_i] = p;
    s.hist_i = (uint8_t)((s.hist_i + 1) % STEADY_N);
    if (s.hist_n < STEADY_N)
        s.hist_n++;
    if (e < WAIT_MIN_MS || s.hist_n < STEADY_N)
        return false;
    float lo = p, hi = p;
    for (int i = 0; i < STEADY_N; i++) {
        if (s.hist[i] < lo) lo = s.hist[i];
        if (s.hist[i] > hi) hi = s.hist[i];
    }
    return (hi - lo) * 100.0f < (float)STEADY_PCT * p;
}

/* Low temp holds the setpoint from below: the helium valve can only add
 * gas, and its command is only ever 0 or the fill opening (LT_FILL_OPEN).
 * The settings are read every tick. */
static void run_low(void)
{
    int32_t sp = cfg_get(CFG_LT_SP), band = lt_band(sp), p = gauge_mmbar(IO_PT1);
    int32_t open = cfg_get(CFG_LT_FILL_OPEN);
    switch (s.step) {
    case STEP_PUMP:
        if (pump_down(cfg_get(CFG_PUMP_TO)) == DONE)
            set_step(STEP_SHUT);
        break;
    case STEP_SHUT:
        if (valve_to(false))
            set_step(STEP_SETTLE);
        break;
    case STEP_SETTLE:
        // Both valves shut until the reading is steady, then fill or hold.
        valve_to(false);
        helium(0);
        if (wait_done())
            set_step(p != INT32_MIN && p < sp - band ? STEP_FILL : STEP_HOLD);
        break;
    case STEP_FILL:
        if (!valve_to(false)) {
            helium(0);
            break;
        }
        if (p == INT32_MIN) {
            // A pulse is dropped; the reading back, it waits to be steady.
            helium(0);
            if (s.ph != LT_WAIT)
                wait_begin();
            break;
        }
        if (s.ph == LT_WAIT) {
            helium(0);
            if (!wait_done())
                break;
            s.ph = LT_GO;
        }
        if (s.ph == LT_GO) {
            // At the setpoint, or a pulse reached it (gas cooling can take
            // the reading under it again during the wait): hold, which
            // fills again under the setpoint less the band.
            if (p >= sp || s.at_sp) {
                helium(0);
                set_step(STEP_HOLD);
                break;
            }
            // A feed stops at half the setpoint. Gas cooling during the
            // wait can take the reading back under where the last feed
            // stopped: the next feed then stops half way from there to the
            // setpoint, so the fill gets on towards it.
            if (!s.feed_to || s.feed_to >= sp)   // a new fill, or the setpoint lowered
                s.feed_to = sp / 2;
            if (s.fed && p < s.feed_to)
                s.feed_to += (sp - s.feed_to) / 2;
            s.ph = p < s.feed_to ? LT_FEED : LT_PULSE;
            s.he_took = false;
        }
        if (s.ph == LT_FEED) {
            // Under the feed's level: the fill opening without a break.
            if (p >= s.feed_to) {
                helium(0);
                s.fed = true;
                wait_begin();
            } else {
                helium(open);
            }
            break;
        }
        // One pulse: the fill opening for LT_PULSE from when out_helium took
        // it, cut short at the setpoint.
        if (p >= sp || (s.he_took && lv_tick_elaps(s.ph_ms) >= (uint32_t)cfg_get(CFG_LT_PULSE) * 100u)) {
            s.at_sp = p >= sp;
            helium(0);
            wait_begin();
            break;
        }
        if (helium(open) && !s.he_took) {
            s.he_took = true;
            s.ph_ms = now_ms();
        }
        break;
    case STEP_HOLD:
        valve_to(false);
        helium(0);
        if (p != INT32_MIN && p < sp - band)
            set_step(STEP_FILL);
        break;
    default:
        break;
    }
}

// High temp: one step, the pump valve open until the mode ends. No target:
// it pumps on whatever the pressure.
static void run_high(void)
{
    if (s.step == STEP_PUMP)
        valve_to(true);
}

// Sample change: the pump valve shut, then the helium valve at its opening
// until the mode ends (an outflow while the stick is out). The relief valve
// on the sample line limits the pressure.
static void run_sample(void)
{
    switch (s.step) {
    case STEP_SHUT:
        if (valve_to(false))
            set_step(STEP_FLOW);
        break;
    case STEP_FLOW:
        if (valve_to(false))
            helium(cfg_get(CFG_SC_OPEN));
        break;
    default:
        break;
    }
}

/* --------------------------------------------------------------------------
 * Checks (every pass)
 * ------------------------------------------------------------------------ */
static const char *dio_fault_text(uint8_t f)
{
    if (f & IO_DIO_SHORT_VDD) return "output shorted to 24 V";
    if (f & IO_DIO_OVERLOAD) return "output overload";
    if (f & IO_DIO_SUPPLY) return "24 V field supply low or missing";
    if (f & IO_DIO_THERMAL) return "thermal shutdown";
    if (f & IO_DIO_WATCHDOG) return "its watchdog switched the output off";
    return "fault";
}

/* F-5 with the pump valve open and proven (High temp, every pump-down,
 * Manual): once the sample space has reached its arming level (vac_reach),
 * the higher of the two gauges, pv, above the pumped down alarm level, or
 * above Pump to if that is the higher (a space held at Pump to is no lost
 * vacuum). A pump-down that has not reached it raises nothing here (there
 * is no time limit on it); each new pump-down arms it again. High temp has
 * no Pump to: the pumped down alarm level alone. A gauge with no reading is
 * F-2's. */
// The sample space level that arms the vacuum check, mmbar: Pump to, the
// pumped down alarm level in High temp.
static int32_t vac_reach(void)
{
    return cfg_get(s.mode == SEQ_HIGH ? CFG_CK_VAC_LVL : CFG_PUMP_TO);
}

// The level the vacuum check acts above, mmbar: the pumped down alarm
// level, or Pump to if higher (not in High temp).
static int32_t vac_above(void)
{
    int32_t f = cfg_get(CFG_CK_VAC_LVL), p = cfg_get(CFG_PUMP_TO);
    return s.mode == SEQ_HIGH || f > p ? f : p;
}

static bool vac_lost(int32_t *pv)
{
    if (!(v.open && v.proven)) {
        vac_clear();
        return false;
    }
    int32_t p1 = gauge_mmbar(IO_PT1), p2 = gauge_mmbar(IO_PT2);
    if (p1 == INT32_MIN || p2 == INT32_MIN) {
        vac.reach_ms = 0;
        return false;
    }
    if (!vac.armed && held(&vac.reach_ms, p1 <= vac_reach(), REACH_MS))
        vac.armed = true;
    *pv = p1 > p2 ? p1 : p2;
    return vac.armed && *pv > vac_above();
}

/* F-5 in a pump-down that has stopped falling (the pump stopped, or the
 * space open to air): the pump valve open and proven, the helium valve shut,
 * the sample space not yet at its arming level (vac_reach) and the sample
 * space gauge above the pumping down alarm level, and not 10 % under its reading when the count
 * started. Each 10 % fall starts the count again, so a pump-down that keeps
 * falling raises nothing, however slow. */
static int32_t stall_ref;   // the sample space gauge when the count started, mmbar

// The level the stall check acts above, mmbar: the pumping down alarm level.
static int32_t stall_above(void)
{
    return cfg_get(CFG_CK_STALL_LVL);
}

// The pump-down check in force: the pump valve open and proven, the arming
// level not reached since, the helium valve shut and the sample space gauge above stall_above().
static bool stall_watch(int32_t p1)
{
    return v.open && v.proven && !vac.armed && out_helium_cmd() == 0 && p1 != INT32_MIN && p1 > stall_above();
}

static bool pump_stalled(int32_t *p1)
{
    *p1 = gauge_mmbar(IO_PT1);
    if (!stall_watch(*p1))
        return false;
    if (since.f5_stall == 0 || *p1 <= stall_ref - stall_ref / 10) {
        stall_ref = *p1;
        since.f5_stall = 0;   // held() starts the count now
    }
    return true;
}

static void checks(void)
{
    const io_state_t *io = io_state();
    if (!io->started)
        return;
    const bool running = s.mode != SEQ_IDLE;
    char a[24];

    // F-1, every mode.
    if (!io->aio_ok)
        fault(F1, "Analog I/O board (" SPI1_AIO_BUS ") not answering");
    else if (!io->dio_ok)
        fault(F1, "Digital I/O board (" SPI1_DIO_BUS ") not answering");
    else if (io->dio_fault)
        fault(F1, "Pump valve pilot: %s", dio_fault_text(io->dio_fault));

    // F-2, every mode (with the AD-SWIO answering: else F-1 says it). PT-4,
    // the RPT 200 AR: no good reply for 750 ms (rpt200.h), then this 1 s.
    for (int g = 0; g < 2; g++) {
        int32_t mv = io->mv[g];
        if (g == IO_PT1 && io->pt1_rpt) {
            if (held(&since.f2[g], !io->rpt_ok, F2_CONFIRM_MS))
                fault(F2, "PT-4 signal lost: RPT 200 %s", rpt200_why());
        } else if (held(&since.f2[g], io->aio_ok && !gauge_mv_valid(mv), F2_CONFIRM_MS))
            fault(F2, "%s signal lost: %ld.%02ld V", gauge_name((io_gauge_t)g), (long)(mv / 1000),
                  (long)((mv < 0 ? -mv : mv) % 1000 / 10));
    }

    // W-1, every mode: a gauge over range. Nothing stops: the mode carries
    // on. The RPT 200 AR's reading is held at its top, so its event gives
    // no reading.
    for (int g = 0; g < 2; g++) {
        const io_gauge_t gg = (io_gauge_t)g;
        const bool over = gauge_over(gg);
        if (!w1.on[g] && held(&w1.up[g], over, W1_CONFIRM_MS)) {
            w1.on[g] = true;
            w1.down[g] = 0;
            w1.tag[g] = gauge_name(gg);
            w1.top[g] = gauge_top_mbar(gg);
            if (g == IO_PT1 && io->pt1_rpt)
                events_add("W-1", "%s over range: above %d mbar, the top of the RPT 200's range", w1.tag[g], w1.top[g]);
            else
                events_add("W-1", "%s over range: %s, measures to %d mbar", w1.tag[g], mbar(a, sizeof a, gauge_mmbar(gg)),
                           w1.top[g]);
        } else if (w1.on[g] && held(&w1.down[g], !over, W1_CONFIRM_MS)) {
            w1.on[g] = false;
            w1.up[g] = 0;
            events_add("OK", "W-1 cleared: %s back in range", w1.tag[g]);
        }
    }

    if (!running) {
        since_running_clear();
        return;
    }
    // F-3
    if (held(&since.f3, !io->psl, F3_CONFIRM_MS))
        fault(F3, "Helium supply switch PSL-1 open for 2 s");
    // F-5: the pump line above its alarm level with the pump valve shut.
    int32_t p2 = gauge_mmbar(IO_PT2), settle = cfg_get(CFG_CK_SETTLE);
    if (held(&since.f5, !out_pilot() && p2 != INT32_MIN && p2 > cfg_get(CFG_CK_FAULT), (uint32_t)settle * 1000u))
        fault(F5, "Pump line %s for %ld s with the pump valve shut", mbar(a, sizeof a, p2), (long)settle);
    // F-5 with the pump valve open: a pump-down not falling.
    int32_t ps = 0;
    bool stalled = pump_stalled(&ps);
    int32_t stall_s = cfg_get(CFG_CK_STALL), vac_s = cfg_get(CFG_CK_VAC);
    if (held(&since.f5_stall, stalled, (uint32_t)stall_s * 1000u))
        fault(F5, "Pump-down stalled at %s: not 10 %% lower in %ld s, pump valve open", mbar(a, sizeof a, ps),
              (long)stall_s);
    // F-5 with the pump valve open: the vacuum lost.
    int32_t pv = 0;
    if (held(&since.f5_open, vac_lost(&pv), (uint32_t)vac_s * 1000u))
        fault(F5, "Vacuum lost: %s for %ld s with the pump valve open", mbar(a, sizeof a, pv), (long)vac_s);
    // F-4: both reeds closed, or the valve off the position it proved; not
    // with Disable valve switches On.
    const bool reeds = !cfg_reeds_off();
    if (held(&since.f4_both, reeds && io->zso && io->zsc, F4_CONFIRM_MS))
        fault(F4, "Both pump valve reeds closed");
    bool off = reeds && v.proven && !(v.open ? out_reeds_open() : out_reeds_shut());
    if (held(&since.f4_left, off, F4_CONFIRM_MS))
        fault(F4, "Pump valve left its %s position: %s", v.open ? "open" : "shut", reeds_text());
}

/* --------------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------------ */
void seq_init(void)
{
    memset(&s, 0, sizeof s);
    valvelog_init(v.took_ms);
    v.open = false;
    v.cmd = true;
    v.cmd_ms = now_ms();
    v.proven = false;
    to_idle();
    v.shut_check = false;   // nothing was open before start-up
    s.tick_ms = now_ms();
    pw.off = true;
    pw.on_net = false;
}

int32_t seq_valve_took_ms(bool open)
{
    return v.took_ms[open];
}

static uint32_t since_ms(uint32_t t)
{
    if (!t)
        return 0;
    uint32_t e = lv_tick_elaps(t);
    return e < 0x80000000u ? e : 0;   // a start 1 ms ahead (held) reads as 0
}

bool seq_f5_watch(seq_f5_t *which, uint32_t *left_ms, int32_t *value)
{
    *which = SEQ_F5_NONE;
    *left_ms = 0;
    *value = INT32_MIN;
    if (s.mode == SEQ_IDLE || pw.off || !io_state()->started)
        return false;
    uint32_t e, lim;
    if (!out_pilot()) {
        *which = SEQ_F5_LINE;
        *value = gauge_mmbar(IO_PT2);
        e = since_ms(since.f5);
        lim = (uint32_t)cfg_get(CFG_CK_SETTLE) * 1000u;
        if (!since.f5)
            return false;
    } else if (v.open && v.proven && vac.armed) {
        int32_t p1 = gauge_mmbar(IO_PT1), p2 = gauge_mmbar(IO_PT2);
        *which = SEQ_F5_VACUUM;
        *value = p1 == INT32_MIN || p2 == INT32_MIN ? INT32_MIN : p1 > p2 ? p1 : p2;
        e = since_ms(since.f5_open);
        lim = (uint32_t)cfg_get(CFG_CK_VAC) * 1000u;
        if (!since.f5_open)
            return false;
    } else if (stall_watch(gauge_mmbar(IO_PT1))) {
        *which = SEQ_F5_PUMPDOWN;
        *value = gauge_mmbar(IO_PT1);
        e = since_ms(since.f5_stall);
        lim = (uint32_t)cfg_get(CFG_CK_STALL) * 1000u;
        if (e < STALL_SHOW_MS)
            return false;
    } else {
        return false;   // the pump valve moving, or a pump-down between the pumping down level and the arming level
    }
    *left_ms = e < lim ? lim - e : 0;
    return true;
}

bool seq_helium_in(void) { return he_in; }

bool seq_valve_shutting(void)
{
    if (!v.shut_check || out_reeds_shut())
        return false;
    return cfg_reeds_off() || lv_tick_elaps(v.cmd_ms) < (uint32_t)cfg_get(CFG_CK_WAIT) * 1000u;
}

void seq_task(void)
{
    // Helium in the space (Home's blue): let in by the helium valve with
    // the supply there (PSL-1 closed); out once the pump valve has been
    // shown open with the space under 1 mb for 300 ms.
    static uint32_t low_ms;
    static bool low;
    const io_state_t *io = io_state();
    int32_t p1 = gauge_mmbar(IO_PT1);
    if (out_helium_cmd() > 0 && io->dio_ok && io->psl) {
        he_in = true;
        low = false;
    } else if (out_pump_pos() == OUT_POS_OPEN && io->dio_ok && p1 != INT32_MIN && p1 < 1000) {
        if (!low) {
            low = true;
            low_ms = now_ms();
        } else if (lv_tick_elaps(low_ms) >= 300u) {
            he_in = false;
        }
    } else {
        low = false;
    }
    checks();
    // A shut made by to_idle (STOP, a fault, a mode's end, Shut down)
    // proven as in a mode: shown shut within the valve switch wait, else F-4.
    // Not while the DIGI I/O is not answering (its reeds are not read), nor
    // with Disable valve switches On.
    if (s.mode == SEQ_IDLE && v.shut_check && io_state()->dio_ok) {
        int32_t wait = cfg_get(CFG_CK_WAIT);
        if (out_reeds_shut())
            v.shut_check = false;
        else if (!cfg_reeds_off() && lv_tick_elaps(v.cmd_ms) >= (uint32_t)wait * 1000u)
            fault(F4, "Pump valve did not shut within %ld s: %s", (long)wait, reeds_text());
    }
    if (lv_tick_elaps(s.tick_ms) < TICK_MS)
        return;
    s.tick_ms = now_ms();
    switch (s.mode) {
    case SEQ_PURGE:  run_purge(); break;
    case SEQ_LOW:    run_low(); break;
    case SEQ_HIGH:   run_high(); break;
    case SEQ_SAMPLE: run_sample(); break;
    case SEQ_MANUAL: valve_to(v.open); break;
    default:         break;
    }
}

seq_mode_t seq_mode(void) { return s.mode; }
const char *seq_mode_name(seq_mode_t m) { return m < SEQ_N ? mode_name[m] : ""; }
const char *seq_mode_word(seq_mode_t m) { return m < SEQ_N ? mode_word[m] : ""; }

seq_mode_t seq_mode_of_word(const char *w)
{
    for (int m = 0; m < SEQ_N; m++)
        if (strcmp(w, mode_word[m]) == 0)
            return (seq_mode_t)m;
    return SEQ_N;
}

const char *seq_step_text(char *buf, size_t n, bool upper)
{
    if (pw.off)
        lv_snprintf(buf, n, "Off");
    else if (s.mode == SEQ_PURGE && s.step != STEP_FINAL)
        lv_snprintf(buf, n, "%s %d/%ld %s", mode_name[s.mode], s.cycle, (long)cfg_get(CFG_PU_CYCLES), step_word[s.step]);
    else if (s.step != STEP_NONE)
        lv_snprintf(buf, n, "%s %s", mode_name[s.mode], step_word[s.step]);
    else
        lv_snprintf(buf, n, "%s", mode_name[s.mode]);
    if (upper)
        for (char *c = buf; *c; c++)
            if (*c >= 'a' && *c <= 'z')
                *c = (char)(*c - 'a' + 'A');
    return buf;
}

// The start checks. change: in place of the mode running (seq_change, and
// Purge going on into Low temp), so the Idle and helium supply checks are
// left out.
static int start_checks(seq_mode_t m, const char **why, bool change)
{
    const io_state_t *io = io_state();
    int32_t p2 = gauge_mmbar(IO_PT2);
    if (pw.off) {
        *why = OFF_WHY;
        return SEQ_ERR_OFF;
    }
    if (!change && s.mode != SEQ_IDLE) {
        *why = "Go to Idle first";
        return SEQ_ERR_IDLE;
    }
    if (seq_fault_count()) {
        *why = "Reset the fault first";
        return SEQ_ERR_FAULT;
    }
    if (!gauge_ok(IO_PT1) || !gauge_ok(IO_PT2)) {
        *why = "No valid pressure";
        return SEQ_ERR_PRESS;
    }
    // In place of a running mode, a supply that has just gone is left to
    // F-3 (PSL-1 open 2 s), as while the mode runs.
    if (!change && !io->psl) {
        *why = "No helium supply";
        return SEQ_ERR_HELIUM;
    }
    // The pump valve shown shut by its switches (or, with them disabled,
    // shut the valve switch wait), unless the running mode has it open or
    // it is shutting after a STOP: the mode's first step proves it. With the
    // valve open the pump line gauge reads the sample space too: no pump
    // ready check then.
    const bool valve_open = (change && v.open) || seq_valve_shutting();
    if (!valve_open && !out_reeds_shut()) {
        *why = "Pump valve not shown shut";
        return SEQ_ERR_VALVE;
    }
    if (!valve_open && p2 > cfg_get(CFG_CK_READY)) {
        *why = "Pump not ready";
        return SEQ_ERR_PUMP;
    }
    if ((m == SEQ_HIGH || m == SEQ_LOW) && !cfg_purged()) {
        *why = "Purge first";
        return SEQ_ERR_PURGE;
    }
    return 0;
}

int seq_start_why(seq_mode_t m, const char **why)
{
    return start_checks(m, why, false);
}

int seq_start(seq_mode_t m, const char *who, const char **why)
{
    if (m == SEQ_IDLE || m >= SEQ_N) {
        *why = "Not a mode to start";
        return 101;
    }
    int err = seq_start_why(m, why);
    if (err)
        return err;
    since_running_clear();
    enter(m, who);
    return 0;
}

int seq_change_why(seq_mode_t m, const char **why)
{
    if (m == SEQ_IDLE || m == SEQ_MANUAL || m >= SEQ_N) {
        *why = "Not a mode to start";
        return 101;
    }
    if (s.mode == SEQ_IDLE)
        return seq_start_why(m, why);
    if (s.mode == SEQ_MANUAL) {
        *why = "Go to Idle first";   // Manual ends with the Valves page
        return SEQ_ERR_IDLE;
    }
    if (m == s.mode) {
        *why = "Already running";
        return SEQ_ERR_IDLE;
    }
    return start_checks(m, why, true);
}

int seq_change(seq_mode_t m, const char *who, const char **why)
{
    int err = seq_change_why(m, why);
    if (err)
        return err;
    if (s.mode != SEQ_IDLE) {
        // The running mode ends in the safe state (both outputs off); the
        // new one starts from there, through outputs.c's dead time and the
        // reeds as any start.
        events_add("MODE", "%s ended: change to %s (%s)", mode_name[s.mode], mode_name[m], who);
        to_idle();
    }
    since_running_clear();
    enter(m, who);
    return 0;
}

void seq_stop(const char *who)
{
    if (s.mode != SEQ_IDLE)
        events_add("STOP", "STOP (%s): %s ended, both valves off", who, mode_name[s.mode]);
    else
        events_add("STOP", "STOP (%s): both valves off", who);
    to_idle();
}

bool seq_off(void) { return pw.off; }
bool seq_turned_on_net(void) { return pw.on_net; }

bool seq_shut_down(const char *who, const char **why)
{
    if (pw.off)
        return true;
    if (s.mode != SEQ_IDLE) {
        *why = "Go to Idle first";
        return false;
    }
    to_idle();
    pw.off = true;
    bool was = cfg_purged();
    cfg_set_purged(false);
    he_in = false;   // as Purged: the space may be opened while off
    events_add("OFF", "Shut down (%s): both valves off,%s Off", who, was ? " Purged cleared," : "");
    return true;
}

bool seq_turn_on(const char *who)
{
    if (!pw.off)
        return false;
    pw.off = false;
    pw.on_net = strcmp(who, "screen") != 0;
    events_add("OFF", "Turned on (%s): Idle", who);
    return true;
}

bool seq_manual_pump(bool open, const char **why)
{
    if (s.mode == SEQ_IDLE && seq_start(SEQ_MANUAL, "Valves control", why))
        return false;
    if (s.mode != SEQ_MANUAL) {
        *why = "Go to Idle first";
        return false;
    }
    if (!out_pump(open, why))
        return false;
    // Timed as valve_to times a step's move: only a change of position,
    // so a second Open on an open valve keeps the time it took.
    if (open != v.open)
        v.timing = !cfg_reeds_off();
    v.open = open;
    v.cmd = true;
    v.cmd_ms = now_ms();
    v.proven = false;
    events_add("IO", "Manual: pump valve %s", open ? "open" : "shut");
    return true;
}

bool seq_manual_helium(int16_t pm, const char **why)
{
    if (s.mode == SEQ_IDLE && seq_start(SEQ_MANUAL, "Valves control", why))
        return false;
    if (s.mode != SEQ_MANUAL) {
        *why = "Go to Idle first";
        return false;
    }
    if (!out_helium(pm, why))
        return false;
    events_add("IO", "Manual: helium valve %d.%d %%", pm / 10, pm % 10);
    return true;
}

void seq_manual_end(void)
{
    if (s.mode != SEQ_MANUAL)
        return;
    events_add("MODE", "Manual ended: both valves off, Idle");
    to_idle();
}
