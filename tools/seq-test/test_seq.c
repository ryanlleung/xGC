/*
 * PC test of the sequence's safety rules, as docs/operation-manual.md
 * states them, on the firmware's own seq.c and outputs.c over a model of the
 * rig. Run with run.sh; -v prints the events.
 *
 * Covers:
 *   Nothing moves at power-up: Off, both outputs off, every start refused.
 *   The start checks, each with its reason and its text port code.
 *   Never both valves open: the helium valve opens only with the pump valve
 *   pilot off for 0.2 s and the pump valve shown shut; the pump valve opens
 *   only once the helium command has been 0 for 0.2 s; the helium valve
 *   shuts at once if the pump valve stops showing shut. Checked step by
 *   step in Manual, and on every write to the outputs through the whole
 *   test (every mode, mode changes at many moments, every fault).
 *   Every fault, F-1 to F-5 and each of their causes, with the helium valve
 *   open and with the pump valve open: both outputs off, Idle, latched, a
 *   start refused until Reset fault, and a Reset refused while the cause is
 *   there.
 *   STOP, leaving Manual and Shut down.
 *
 * The model: the pump valve travels for a set time after its pilot changes,
 * with a switch at each end; the sample space is pumped while the valve is
 * open and filled while the helium valve is open, up to the relief valve's
 * pressure; the pump line reads the sample space while the pump valve is
 * off its seat.
 */
#include <math.h>
#include <string.h>

#include "host.h"
#include "cfg.h"
#include "gauges.h"
#include "io.h"
#include "outputs.h"
#include "seq.h"

#define DEAD_MS 200   // the manual's 0.2 s

/* --------------------------------------------------------------------------
 * The rig
 * ------------------------------------------------------------------------ */
static io_state_t io;
static struct {
    double space;        // sample space, mb
    double line;         // pump line with the pump valve shut, mb
    bool pumping;        // the pump runs
    double pos;          // pump valve, 0 shut to 1 open
    int travel_ms;       // its travel time
    bool stuck;          // it does not move
    int zso, zsc;        // a switch held at 0 or 1; -1: as the valve is
    bool psl;            // helium supply present
    bool lost[2];        // a gauge unplugged (0 V)
    bool high[2];        // a gauge signal above 9.5 V
} rig;

/* What the test watches on every write to the outputs and every pass. */
static struct {
    int both_open;       // the pilot on with the helium command above 0
    int he_opens, he_bad;       // helium valve openings; those against the rule
    int pump_opens, pump_bad;   // pump valve openings; those against the rule
    int he_unshut;       // passes ending with the helium valve open and the pump valve not shown shut
    bool pilot_was, he_was;
    uint32_t pilot_off_at, he_zero_at;
} mon;

const io_state_t *io_state(void) { return &io; }
void io_pt1_rpt(bool on) { io.pt1_rpt = on; }
void io_pt1_d(bool on) { io.pt1_d = on; }
const char *rpt200_why(void) { return "no reply"; }

void io_out(bool pilot, int16_t he)
{
    if (pilot && he > 0)
        mon.both_open++;
    if (he > 0 && io.helium_pm == 0) {
        mon.he_opens++;
        if (pilot || io.pilot || (mon.pilot_was && host_ms - mon.pilot_off_at < DEAD_MS) || !io.zsc || io.zso)
            mon.he_bad++;
    }
    if (pilot && !io.pilot) {
        mon.pump_opens++;
        if (he > 0 || io.helium_pm > 0 || (mon.he_was && host_ms - mon.he_zero_at < DEAD_MS))
            mon.pump_bad++;
    }
    if (!pilot && io.pilot)
        mon.pilot_off_at = host_ms;
    if (he == 0 && io.helium_pm > 0)
        mon.he_zero_at = host_ms;
    mon.pilot_was = mon.pilot_was || pilot;
    mon.he_was = mon.he_was || he > 0;
    io.pilot = pilot;
    io.helium_pm = he;
}

static int32_t mv_of(double mb)
{
    double mv = (log10(mb) + 5.5) * 1000.0;
    return (int32_t)(mv + 0.5);
}

// One millisecond of the rig.
static void rig_step(void)
{
    if (!rig.stuck) {
        rig.pos += (io.pilot ? 1.0 : -1.0) / rig.travel_ms;
        if (rig.pos < 0.0) rig.pos = 0.0;
        if (rig.pos > 1.0) rig.pos = 1.0;
    }
    if (rig.pos >= 1.0 && rig.pumping)
        rig.space *= 0.999;                      // 1 s time constant
    if (rig.space < 0.001)
        rig.space = 0.001;
    if (io.helium_pm > 0 && rig.psl)
        rig.space += io.helium_pm / 1000.0 * 0.1;   // 100 mb/s fully open
    if (rig.space > 1100.0)
        rig.space = 1100.0;                      // the relief valve
    double line = rig.pos > 0.0 ? rig.space : rig.line;
    io.mv[IO_PT1] = rig.lost[IO_PT1] ? 0 : rig.high[IO_PT1] ? 9800 : mv_of(rig.space);
    io.mv[IO_PT2] = rig.lost[IO_PT2] ? 0 : rig.high[IO_PT2] ? 9800 : mv_of(line);
    io.zso = rig.zso >= 0 ? rig.zso : rig.pos >= 1.0;
    io.zsc = rig.zsc >= 0 ? rig.zsc : rig.pos <= 0.0;
    io.psl = rig.psl;
    if (!io.dio_ok)
        io.zso = io.zsc = io.psl = false;        // as io.c: not read
    io.reads++;
}

// Main loop passes, one a millisecond, in main.c's order.
static void run(uint32_t ms)
{
    while (ms--) {
        host_ms++;
        rig_step();
        out_task();
        seq_task();
        if (io.helium_pm > 0 && !(io.zsc && !io.zso))
            mon.he_unshut++;
    }
}

static bool both_off(void)
{
    return !out_pilot() && out_helium_cmd() == 0 && !io.pilot && io.helium_pm == 0;
}

static bool helium_open(void) { return io.helium_pm > 0; }
static bool pump_open(void) { return io.pilot && io.zso && !io.zsc; }

// Runs until cond, max ms at the most; true if it came.
static bool run_until(bool (*cond)(void), uint32_t max)
{
    while (max-- && !cond())
        run(1);
    return cond();
}

static const char *first_fault(void)
{
    seq_fault_t f;
    return seq_fault_get(0, &f) ? f.tag : "";
}

// A good rig in Idle, turned on, no fault, Purged set.
static void fresh(void)
{
    char left[32];
    rig.pumping = true;
    rig.stuck = false;
    rig.travel_ms = 300;
    rig.zso = rig.zsc = -1;
    rig.psl = true;
    rig.line = 0.01;
    rig.space = 100.0;
    memset(rig.lost, 0, sizeof rig.lost);
    memset(rig.high, 0, sizeof rig.high);
    io.aio_ok = io.dio_ok = true;
    io.dio_fault = 0;
    seq_stop("test");
    run(1500);
    seq_reset(left, sizeof left);
    run(500);
    seq_turn_on("screen");
    cfg_set_purged(true);
    host_events_clear();
}

static int start(seq_mode_t m)
{
    const char *why = "";
    return seq_start(m, "test", &why);
}

// Why m cannot start: the code, with the reason in *why.
static int why_not(seq_mode_t m, const char **why)
{
    *why = "";
    return seq_start_why(m, why);
}

static const seq_mode_t modes[4] = { SEQ_SAMPLE, SEQ_PURGE, SEQ_LOW, SEQ_HIGH };

// Every mode refused with this code and reason; nothing moved.
static bool all_refused(int code, const char *reason)
{
    bool ok = true;
    for (int i = 0; i < 4; i++) {
        const char *why = "";
        ok = ok && seq_start(modes[i], "test", &why) == code && strcmp(why, reason) == 0;
        ok = ok && seq_mode() == SEQ_IDLE && both_off();
    }
    return ok;
}

/* --------------------------------------------------------------------------
 * Power-up
 * ------------------------------------------------------------------------ */
static void test_power_up(void)
{
    const char *why = "";
    // Off, both outputs off, and it stays so.
    CHECK(seq_off() && seq_mode() == SEQ_IDLE && both_off());
    run(5000);
    CHECK(seq_off() && seq_mode() == SEQ_IDLE && both_off());
    CHECK(mon.he_opens == 0 && mon.pump_opens == 0);
    CHECK(!cfg_purged());
    // Every start refused, Manual too.
    cfg_set_purged(true);
    CHECK(all_refused(SEQ_ERR_OFF, "Controller is off: turn it on first"));
    CHECK(!seq_manual_pump(true, &why) && strcmp(why, "Controller is off: turn it on first") == 0);
    CHECK(!seq_manual_helium(500, &why) && both_off());
    cfg_set_purged(false);
    // Turned on: Idle, still nothing open.
    CHECK(seq_turn_on("screen") && !seq_off() && seq_mode() == SEQ_IDLE && both_off());
    CHECK(!seq_turn_on("screen"));
}

/* --------------------------------------------------------------------------
 * The start checks
 * ------------------------------------------------------------------------ */
static void test_start_checks(void)
{
    const char *why = "";
    char left[32];
    fresh();

    // Purged not set: Low temp and High temp refused, the other two not.
    cfg_set_purged(false);
    CHECK(why_not(SEQ_LOW, &why) == SEQ_ERR_PURGE && strcmp(why, "Purge first") == 0);
    CHECK(why_not(SEQ_HIGH, &why) == SEQ_ERR_PURGE && strcmp(why, "Purge first") == 0);
    CHECK(why_not(SEQ_PURGE, &why) == 0 && why_not(SEQ_SAMPLE, &why) == 0);
    CHECK(start(SEQ_LOW) == SEQ_ERR_PURGE && start(SEQ_HIGH) == SEQ_ERR_PURGE && seq_mode() == SEQ_IDLE && both_off());
    cfg_set_purged(true);
    for (int i = 0; i < 4; i++)
        CHECK(why_not(modes[i], &why) == 0);

    // The pump line above the Ready level (0.1 mb).
    rig.line = 0.2;
    run(100);
    CHECK(all_refused(SEQ_ERR_PUMP, "Pump not ready"));
    rig.line = 0.05;
    run(100);
    CHECK(why_not(SEQ_PURGE, &why) == 0);

    // The pump valve not shown shut: the shut switch open, or both closed.
    rig.zsc = 0;
    run(100);
    CHECK(all_refused(SEQ_ERR_VALVE, "Pump valve not shown shut"));
    rig.zsc = 1;
    rig.zso = 1;
    run(100);
    CHECK(all_refused(SEQ_ERR_VALVE, "Pump valve not shown shut"));
    rig.zsc = rig.zso = -1;
    run(100);
    CHECK(why_not(SEQ_PURGE, &why) == 0);

    // No helium supply: refused, and in Idle no fault however long.
    rig.psl = false;
    run(100);
    CHECK(all_refused(SEQ_ERR_HELIUM, "No helium supply"));
    run(10000);
    CHECK(seq_fault_count() == 0 && all_refused(SEQ_ERR_HELIUM, "No helium supply"));
    rig.psl = true;
    run(100);
    CHECK(why_not(SEQ_PURGE, &why) == 0);

    // A gauge with no reading, each in turn. Refused at once; F-2 follows
    // after 1 s and then the fault is the reason, until it is reset.
    for (int g = 0; g < 2; g++) {
        rig.lost[g] = true;
        run(100);
        CHECK(seq_fault_count() == 0 && all_refused(SEQ_ERR_PRESS, "No valid pressure"));
        run(1100);
        CHECK(seq_fault_count() == 1 && strcmp(first_fault(), "F-2") == 0);
        CHECK(all_refused(SEQ_ERR_FAULT, "Reset the fault first"));
        seq_reset(left, sizeof left);
        CHECK(strcmp(left, "F-2") == 0 && all_refused(SEQ_ERR_FAULT, "Reset the fault first"));
        rig.lost[g] = false;
        run(100);
        CHECK(all_refused(SEQ_ERR_FAULT, "Reset the fault first"));
        seq_reset(left, sizeof left);
        CHECK(left[0] == '\0' && seq_fault_count() == 0 && why_not(SEQ_PURGE, &why) == 0);
    }

    // A mode running: every start refused, the mode carries on.
    CHECK(start(SEQ_PURGE) == 0 && seq_mode() == SEQ_PURGE);
    run(1000);
    for (int i = 0; i < 4; i++)
        CHECK(seq_start(modes[i], "test", &why) == SEQ_ERR_IDLE && strcmp(why, "Go to Idle first") == 0 &&
              seq_mode() == SEQ_PURGE);
    CHECK(seq_start(SEQ_MANUAL, "test", &why) == SEQ_ERR_IDLE);
    seq_stop("test");
    CHECK(seq_mode() == SEQ_IDLE && both_off());
    // Idle is no mode to start.
    CHECK(seq_start(SEQ_IDLE, "test", &why) != 0 && seq_start(SEQ_N, "test", &why) != 0);
}

/* --------------------------------------------------------------------------
 * Never both valves open, step by step in Manual
 * ------------------------------------------------------------------------ */
static void test_interlock(void)
{
    const char *why = "";
    fresh();
    rig.travel_ms = 50;

    // The pump valve open: the helium valve refused.
    CHECK(seq_manual_pump(true, &why) && seq_mode() == SEQ_MANUAL);
    run(1000);
    CHECK(pump_open());
    CHECK(!seq_manual_helium(500, &why) && strcmp(why, "Shut the pump valve first") == 0);
    CHECK(io.pilot && io.helium_pm == 0);

    // The pilot off and the valve shown shut: the helium valve refused
    // until the pilot has been off 0.2 s, and opens from then.
    CHECK(seq_manual_pump(false, &why) && !io.pilot);
    run(100);
    CHECK(io.zsc && !io.zso);
    CHECK(!seq_manual_helium(500, &why) && strcmp(why, "Wait for the pump valve to shut") == 0);
    run(99);
    CHECK(!seq_manual_helium(500, &why) && strcmp(why, "Wait for the pump valve to shut") == 0 && io.helium_pm == 0);
    run(1);
    CHECK(seq_manual_helium(500, &why) && io.helium_pm == 500 && !io.pilot);

    // The helium valve open: the pump valve refused.
    run(500);
    CHECK(!seq_manual_pump(true, &why) && strcmp(why, "Shut the helium valve first") == 0);
    CHECK(!io.pilot && io.helium_pm == 500);
    // The helium command 0: the pump valve refused until it has been 0 for
    // 0.2 s, and opens from then.
    CHECK(seq_manual_helium(0, &why) && io.helium_pm == 0);
    run(100);
    CHECK(!seq_manual_pump(true, &why) && strcmp(why, "Wait for the helium valve to shut") == 0);
    run(99);
    CHECK(!seq_manual_pump(true, &why) && strcmp(why, "Wait for the helium valve to shut") == 0 && !io.pilot);
    run(1);
    CHECK(seq_manual_pump(true, &why) && io.pilot && io.helium_pm == 0);
    run(1000);
    CHECK(pump_open());

    // A slow pump valve: the pilot off for longer than 0.2 s but the valve
    // not shown shut yet, the helium valve refused; shown shut, it opens.
    rig.travel_ms = 1000;
    CHECK(seq_manual_pump(false, &why));
    run(500);
    CHECK(!io.zsc);
    CHECK(!seq_manual_helium(300, &why) && strcmp(why, "Pump valve not shown shut") == 0 && io.helium_pm == 0);
    run(600);
    CHECK(io.zsc);
    CHECK(seq_manual_helium(300, &why) && io.helium_pm == 300);

    // Both switches closed is not shut: the helium valve shuts at once,
    // and is refused.
    run(500);
    rig.zso = 1;
    run(1);
    CHECK(io.helium_pm == 0 && out_helium_cmd() == 0);
    CHECK(!seq_manual_helium(300, &why) && strcmp(why, "Pump valve not shown shut") == 0);
    rig.zso = -1;
    run(300);
    CHECK(seq_manual_helium(300, &why) && io.helium_pm == 300);

    // The pump valve stops showing shut while the helium valve is open:
    // the helium valve shuts in the same pass. F-4 follows after 1 s.
    run(500);
    host_events_clear();
    rig.zsc = 0;
    run(1);
    CHECK(io.helium_pm == 0 && out_helium_cmd() == 0 && !io.pilot);
    CHECK(host_event("IO Helium valve shut: pump valve no longer shown shut"));
    CHECK(seq_mode() == SEQ_MANUAL);
    run(1100);
    CHECK(seq_mode() == SEQ_IDLE && strcmp(first_fault(), "F-4") == 0 && both_off());
    CHECK(mon.both_open == 0 && mon.he_bad == 0 && mon.pump_bad == 0 && mon.he_unshut == 0);
}

/* --------------------------------------------------------------------------
 * The modes, and changes of mode at many moments
 * ------------------------------------------------------------------------ */
static bool in_low(void) { return seq_mode() == SEQ_LOW; }

static void test_modes(void)
{
    const char *why = "";
    char step[40];
    int he0 = mon.he_opens, pump0 = mon.pump_opens;
    fresh();
    cfg_set_purged(false);
    rig.space = 1000.0;

    // Purge, all its cycles, then Low temp by itself with Purged set.
    CHECK(start(SEQ_PURGE) == 0);
    CHECK(run_until(in_low, 300000));
    CHECK(cfg_purged() && seq_fault_count() == 0);
    CHECK(host_event("STEP Purge 3/3 fill") && host_event("STEP Purge final pump down") &&
          host_event("MODE Purge complete: Purged set, Low temp starts"));
    CHECK(mon.pump_opens - pump0 == 4 && mon.he_opens - he0 == 3);
    // Low temp fills to its setpoint and holds, both valves shut.
    run(60000);
    seq_step_text(step, sizeof step, false);
    CHECK(seq_mode() == SEQ_LOW && strcmp(step, "Low temp hold") == 0 && both_off() && seq_fault_count() == 0);
    CHECK(mon.he_opens - he0 > 3 && rig.space >= 10.0);

    // A change to High temp: the pump valve opens. A change to Sample
    // change from there: the pump valve shuts, then the helium valve opens.
    CHECK(seq_change(SEQ_HIGH, "test", &why) == 0);
    CHECK(run_until(pump_open, 2000) && io.helium_pm == 0);
    CHECK(seq_change(SEQ_SAMPLE, "test", &why) == 0 && both_off());
    CHECK(run_until(helium_open, 2000) && !io.pilot && io.zsc && io.helium_pm == 500);
    CHECK(!cfg_purged());

    // Sample change and Purge in turn, each change at another moment of
    // the other's steps: the pilot and the helium command each just on,
    // just off and in between.
    int changes = 0;
    for (int i = 0; i < 400; i++) {
        seq_mode_t to = seq_mode() == SEQ_SAMPLE ? SEQ_PURGE : SEQ_SAMPLE;
        if (seq_change(to, "test", &why) == 0)
            changes++;
        run(20 + (uint32_t)(i * 37 % 1500));
        if (seq_mode() == SEQ_IDLE)
            break;
    }
    CHECK(changes > 300 && seq_fault_count() == 0 && seq_mode() != SEQ_IDLE);
    CHECK(mon.pump_opens - pump0 > 100 && mon.he_opens - he0 > 100);

    // STOP in the middle of each: both outputs off in the call, Idle.
    seq_stop("test");
    CHECK(seq_mode() == SEQ_IDLE && both_off());
    run(1000);
    CHECK(start(SEQ_SAMPLE) == 0 && run_until(helium_open, 2000));
    seq_stop("test");
    CHECK(seq_mode() == SEQ_IDLE && both_off() && host_event("STOP STOP (test): Sample change ended, both valves off"));
    run(1000);
    cfg_set_purged(true);
    CHECK(start(SEQ_HIGH) == 0 && run_until(pump_open, 2000));
    seq_stop("test");
    CHECK(seq_mode() == SEQ_IDLE && both_off());
    run(5000);
    CHECK(seq_mode() == SEQ_IDLE && both_off() && seq_fault_count() == 0);

    // Leaving Manual: both outputs off, Idle.
    CHECK(seq_manual_helium(400, &why) && seq_mode() == SEQ_MANUAL && io.helium_pm == 400);
    seq_manual_end();
    CHECK(seq_mode() == SEQ_IDLE && both_off());
    run(1000);

    // Shut down: only from Idle; Off, Purged cleared, every start refused.
    CHECK(start(SEQ_HIGH) == 0 && run_until(pump_open, 2000));
    CHECK(!seq_shut_down("test", &why) && strcmp(why, "Go to Idle first") == 0 && seq_mode() == SEQ_HIGH && io.pilot);
    seq_stop("test");
    run(1000);
    CHECK(seq_shut_down("test", &why) && seq_off() && both_off() && !cfg_purged());
    cfg_set_purged(true);
    CHECK(all_refused(SEQ_ERR_OFF, "Controller is off: turn it on first"));
    CHECK(mon.both_open == 0 && mon.he_bad == 0 && mon.pump_bad == 0 && mon.he_unshut == 0);
}

/* --------------------------------------------------------------------------
 * Faults
 * ------------------------------------------------------------------------ */
enum { WITH_HELIUM, WITH_PUMP };

// A mode running with one valve open: Sample change with the helium valve
// open, or High temp with the pump valve open.
static void open_one(int which)
{
    fresh();
    if (which == WITH_HELIUM) {
        CHECK(start(SEQ_SAMPLE) == 0 && run_until(helium_open, 3000));
        cfg_set_purged(true);
    } else {
        CHECK(start(SEQ_HIGH) == 0 && run_until(pump_open, 3000));
    }
    run(1000);
    CHECK(seq_fault_count() == 0);
    host_events_clear();
}

// The cause made, the fault must come after ms (0: at once) and not
// 100 ms before: both outputs off, Idle, latched, an event, every start
// refused, and it stays so.
static void expect_fault(const char *tag, uint32_t ms, const char *mode_name)
{
    char ev[64];
    if (ms > 100) {
        run(ms - 100);
        CHECK(seq_fault_count() == 0 && seq_mode() != SEQ_IDLE);
        run(400);
    } else {
        run(2);
    }
    CHECK(seq_fault_count() == 1 && strcmp(first_fault(), tag) == 0);
    CHECK(seq_mode() == SEQ_IDLE && both_off());
    snprintf(ev, sizeof ev, "MODE %s ended by %s: both valves off, Idle", mode_name, tag);
    CHECK(host_event(ev));
    CHECK(all_refused(SEQ_ERR_FAULT, "Reset the fault first"));
    run(8000);
    CHECK(seq_mode() == SEQ_IDLE && both_off() && strcmp(first_fault(), tag) == 0);
}

// Reset fault with the cause still there leaves it latched.
static void expect_no_reset(const char *tag)
{
    char left[32];
    seq_reset(left, sizeof left);
    CHECK(strcmp(left, tag) == 0 && seq_fault_count() == 1);
    CHECK(all_refused(SEQ_ERR_FAULT, "Reset the fault first"));
}

// The cause gone, Reset fault clears it and a start is taken again.
static void expect_reset(void)
{
    char left[32];
    const char *why = "";
    run(1000);
    seq_reset(left, sizeof left);
    CHECK(left[0] == '\0' && seq_fault_count() == 0);
    run(100);
    CHECK(why_not(SEQ_PURGE, &why) == 0);
}

static void test_faults(void)
{
    static const char *const name[2] = { "Sample change", "High temp" };
    const char *why = "";
    for (int w = WITH_HELIUM; w <= WITH_PUMP; w++) {
        // F-1: the AD-SWIO Click not answering.
        open_one(w);
        io.aio_ok = false;
        expect_fault("F-1", 0, name[w]);
        expect_no_reset("F-1");
        io.aio_ok = true;
        expect_reset();
        // F-1: the DIGI I/O Click not answering.
        open_one(w);
        io.dio_ok = false;
        expect_fault("F-1", 0, name[w]);
        expect_no_reset("F-1");
        io.dio_ok = true;
        expect_reset();
        // F-1: a fault on the pump valve pilot output, each kind.
        static const uint8_t kind[] = { IO_DIO_OVERLOAD, IO_DIO_SHORT_VDD, IO_DIO_SUPPLY, IO_DIO_THERMAL, IO_DIO_WATCHDOG };
        for (size_t k = 0; k < sizeof kind; k++) {
            open_one(w);
            io.dio_fault = kind[k];
            expect_fault("F-1", 0, name[w]);
            expect_no_reset("F-1");
            io.dio_fault = 0;
            expect_reset();
        }
        // F-2: each gauge unplugged, and each above 9.5 V, for 1 s.
        for (int g = 0; g < 2; g++) {
            open_one(w);
            rig.lost[g] = true;
            expect_fault("F-2", 1000, name[w]);
            expect_no_reset("F-2");
            rig.lost[g] = false;
            expect_reset();
            open_one(w);
            rig.high[g] = true;
            expect_fault("F-2", 1000, name[w]);
            expect_no_reset("F-2");
            rig.high[g] = false;
            expect_reset();
        }
        // F-3: the helium supply switch open for 2 s.
        open_one(w);
        rig.psl = false;
        expect_fault("F-3", 2000, name[w]);
        expect_no_reset("F-3");
        rig.psl = true;
        expect_reset();
        // F-4: both switches closed for 1 s.
        open_one(w);
        rig.zso = rig.zsc = 1;
        run(1);
        CHECK(io.helium_pm == 0);
        expect_fault("F-4", 1000, name[w]);
        rig.zso = rig.zsc = -1;
        expect_reset();
        // F-4: the valve leaves the position it reached, for 1 s.
        open_one(w);
        if (w == WITH_HELIUM)
            rig.zsc = 0;
        else
            rig.zso = 0;
        run(1);
        CHECK(io.helium_pm == 0);
        expect_fault("F-4", 1000, name[w]);
        rig.zso = rig.zsc = -1;
        expect_reset();
    }

    // F-4: the pump valve does not open within Alarm after (5 s).
    fresh();
    rig.stuck = true;
    CHECK(start(SEQ_HIGH) == 0);
    run(200);
    CHECK(io.pilot);
    expect_fault("F-4", 4800, "High temp");
    rig.stuck = false;
    expect_reset();
    // F-4: it does not shut within Alarm after: at a change to Sample
    // change, where the helium valve never opens.
    open_one(WITH_PUMP);
    rig.stuck = true;
    int he0 = mon.he_opens;
    CHECK(seq_change(SEQ_SAMPLE, "test", &why) == 0 && both_off());
    expect_fault("F-4", 5000, "Sample change");
    CHECK(mon.he_opens == he0);
    rig.stuck = false;
    expect_reset();
    // F-4: it does not shut within Alarm after a STOP.
    open_one(WITH_PUMP);
    rig.stuck = true;
    seq_stop("test");
    CHECK(seq_mode() == SEQ_IDLE && both_off());
    run(4900);
    CHECK(seq_fault_count() == 0);
    run(300);
    CHECK(seq_fault_count() == 1 && strcmp(first_fault(), "F-4") == 0 && both_off());
    CHECK(all_refused(SEQ_ERR_FAULT, "Reset the fault first"));
    rig.stuck = false;
    expect_reset();

    // F-5, pump line alarm: the pump valve shut and the pump line above
    // 1 mb for 30 s.
    open_one(WITH_HELIUM);
    rig.line = 5.0;
    expect_fault("F-5", 30000, "Sample change");
    expect_no_reset("F-5");
    rig.line = 0.01;
    expect_reset();
    // F-5, pumping down alarm: the pump valve open, the sample space above
    // 10 mb and not falling for 120 s.
    fresh();
    rig.pumping = false;
    rig.space = 500.0;
    CHECK(start(SEQ_HIGH) == 0 && run_until(pump_open, 3000));
    host_events_clear();
    expect_fault("F-5", 120000, "High temp");
    rig.pumping = true;
    expect_reset();
    // F-5, pumped down alarm: pumped under 1 mb, then above it for 60 s.
    open_one(WITH_PUMP);
    run(15000);
    CHECK(rig.space < 1.0 && seq_fault_count() == 0 && seq_mode() == SEQ_HIGH);
    rig.pumping = false;
    rig.space = 50.0;
    expect_fault("F-5", 60000, "High temp");
    rig.pumping = true;
    expect_reset();

    // A fault in each of the other modes' steps with a valve open.
    // Purge pumping down, then filling: F-3.
    fresh();
    rig.space = 1000.0;
    CHECK(start(SEQ_PURGE) == 0 && run_until(pump_open, 3000));
    rig.psl = false;
    expect_fault("F-3", 2000, "Purge");
    rig.psl = true;
    expect_reset();
    fresh();
    rig.space = 1.0;
    CHECK(start(SEQ_PURGE) == 0 && run_until(helium_open, 30000));
    rig.lost[IO_PT1] = true;
    run(200);
    CHECK(io.helium_pm == 0);   // a fill stops with no reading, before F-2
    expect_fault("F-2", 800, "Purge");
    rig.lost[IO_PT1] = false;
    expect_reset();
    // Low temp filling: F-1.
    fresh();
    rig.space = 0.5;
    CHECK(start(SEQ_LOW) == 0 && run_until(helium_open, 30000));
    io.dio_ok = false;
    expect_fault("F-1", 0, "Low temp");
    io.dio_ok = true;
    expect_reset();
    // Manual with the helium valve open, then the pump valve: F-3.
    fresh();
    CHECK(seq_manual_helium(800, &why) && io.helium_pm == 800);
    rig.psl = false;
    expect_fault("F-3", 2000, "Manual");
    rig.psl = true;
    expect_reset();
    fresh();
    CHECK(seq_manual_pump(true, &why) && run_until(pump_open, 3000));
    rig.psl = false;
    expect_fault("F-3", 2000, "Manual");
    rig.psl = true;
    expect_reset();

    CHECK(mon.both_open == 0 && mon.he_bad == 0 && mon.pump_bad == 0 && mon.he_unshut == 0);
}

int main(int argc, char **argv)
{
    host_verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
    host_flash_blank();
    memset(&io, 0, sizeof io);
    io.started = io.aio_ok = io.dio_ok = true;
    rig.pumping = true;
    rig.travel_ms = 300;
    rig.zso = rig.zsc = -1;
    rig.psl = true;
    rig.line = 0.01;
    rig.space = 100.0;
    rig_step();
    // main.c's order: the outputs written off first, the settings, the sequence.
    io_out(false, 0);
    cfg_init();
    seq_init();

    test_power_up();
    test_start_checks();
    test_interlock();
    test_modes();
    test_faults();
    CHECK(mon.both_open == 0);
    CHECK(mon.he_bad == 0);
    CHECK(mon.pump_bad == 0);
    CHECK(mon.he_unshut == 0);
    if (host_verbose)
        printf("%d helium valve openings, %d pump valve openings\n", mon.he_opens, mon.pump_opens);
    return host_result("Sequence safety rules");
}
