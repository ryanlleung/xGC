#ifndef _SEQ_H_
#define _SEQ_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief The modes, their sequences and the faults.
 *
 * Every mode starts from Idle, after the start checks, or, from the Mode
 * page, in place of the mode running (seq_change): the running mode ends in
 * the safe state first. STOP and every fault apply the safe state (both
 * outputs off) and go to Idle. A fault latches
 * until Reset fault, which is refused while its cause is still present
 * (F-4 can always be reset: the operator judges it).
 *
 * A pump-down or a fill runs until the sample space reaches its target,
 * however long that takes; STOP or a fault ends it otherwise. Every
 * pump-down (Purge's, Low temp's) goes to the one Pump to. High temp has
 * one step and no target: the pump valve open until the mode ends.
 *
 * Purge completes into Idle (both outputs off) with Purged set; Low temp
 * and High temp start from there. Purged is not kept over a restart or a
 * Shut down (cfg.h).
 *
 * Every start is OFF: Idle with both outputs off, and every start of a mode
 * refused until the controller is turned on (a double tap on the screen,
 * or TURN ON on the text port). Shut down (Power options, from Idle) goes
 * back to OFF. The checks run while OFF too, so a fault is there when it is
 * turned on.
 *
 * Purge waits its settle time with both valves shut between each pump-down
 * and the fill after it.
 *
 * Low temp fills from below: the helium valve can only add gas, and in Low
 * temp its command is only ever 0 or the fill opening. Under half the
 * setpoint it fills at the fill opening without a break; from there in
 * pulses of the fill opening, each followed by both valves shut until the
 * reading is steady (the gauge catches up), until the reading reaches the
 * setpoint. It fills on to the setpoint, not to the bottom of the band, and
 * refills when the pressure falls below the setpoint less the band:
 * filling only to the band's edge would refill on every small dip.
 *
 * Sample change shuts the pump valve, then keeps the helium valve at its
 * opening until the mode ends: no pressure level starts or stops the flow.
 *
 * F-5 watches the vacuum both ways, three alarms each with its own level and
 * time (the ready level is for the start checks only). Pump line, with the
 * pump valve shut: the pump line above its level for its time. With the
 * pump valve open and proven (High temp, every pump-down, Manual): pumped
 * down, once the sample space has reached Pump to (in High temp the pumped
 * down level), the higher of the two gauges above its level (or Pump to, if
 * higher; not in High temp) for its time (the pump stopped or the space
 * opened), each new pump-down arming it again; pumping down, before then,
 * with the helium valve shut, the sample space above its level and falling
 * less than 10 % in its time (a pump-down that has stopped). A pump-down
 * that keeps falling raises nothing, however slow, and nothing watches one
 * between the pumping down level and Pump to (the pumped down level in High
 * temp).
 *
 * The relief valve on the sample line is the sample space's over pressure
 * protection.
 */
typedef enum { SEQ_IDLE, SEQ_PURGE, SEQ_LOW, SEQ_HIGH, SEQ_SAMPLE, SEQ_MANUAL, SEQ_N } seq_mode_t;

// Start refusals, with the text port's codes.
#define SEQ_ERR_IDLE    220   // Go to Idle first
#define SEQ_ERR_FAULT   203   // Reset the fault first
#define SEQ_ERR_PRESS   205   // No valid pressure
#define SEQ_ERR_HELIUM  222   // No helium supply
#define SEQ_ERR_PUMP    223   // Pump not ready
#define SEQ_ERR_VALVE   224   // Pump valve not shown shut
#define SEQ_ERR_PURGE   221   // Purge first
#define SEQ_ERR_OFF     213   // Controller is off: turn it on first

void seq_init(void);          // after cfg_init: OFF, Idle, both outputs off
void seq_task(void);          // every main loop pass, after out_task

seq_mode_t seq_mode(void);
const char *seq_mode_name(seq_mode_t m);   // "Low temp" (screen)
const char *seq_mode_word(seq_mode_t m);   // "LOW TEMP" (text port)
// The step now: "Purge 2/3 fill", "Low temp hold", "Idle"; upper for STEP?.
const char *seq_step_text(char *buf, size_t n, bool upper);
// Mode name from the text port's word ("LOW TEMP"), SEQ_N if none.
seq_mode_t seq_mode_of_word(const char *w);

// Why m cannot start now, with its code, or 0.
int seq_start_why(seq_mode_t m, const char **why);
// Starts m from Idle (who: "screen", "text port"). 0, or the refusal code.
int seq_start(seq_mode_t m, const char *who, const char **why);
// The Mode page: m in place of the mode running, or started from Idle as
// seq_start. Refused (220) in Manual, for the mode running and while the
// start checks fail (the Idle check left out; the pump-ready check too while
// the pump valve is commanded open). 0, or the refusal code.
int seq_change_why(seq_mode_t m, const char **why);
int seq_change(seq_mode_t m, const char *who, const char **why);
// STOP: both outputs off and Idle, from any mode.
void seq_stop(const char *who);

// OFF (every start, and Shut down). Shut down only from Idle ("Go to Idle
// first"). Turning on gives Idle; false if it was not off. who: "screen",
// "text port".
bool seq_off(void);
bool seq_shut_down(const char *who, const char **why);
bool seq_turn_on(const char *who);
bool seq_turned_on_net(void);   // the last turn on was from the network

// Manual (the Valves page): starts Manual from Idle on the first change.
bool seq_manual_pump(bool open, const char **why);
bool seq_manual_helium(int16_t pm, const char **why);
void seq_manual_end(void);   // leaving the Valves page: safe state, Idle

// Faults, oldest latched first.
typedef struct {
    const char *tag;        // "F-1"
    const char *name;       // "I/O board fault"
    const char *text;       // the detail line
    uint64_t age_ms;
    bool can_reset;         // its cause is gone (or it is F-4)
} seq_fault_t;
int seq_fault_count(void);
bool seq_fault_get(int i, seq_fault_t *f);
// Reset fault: clears those that can be; left gets the tags still latched
// ("" when none).
void seq_reset(char *left, size_t n);

// W-1 Gauge over range, the one warning: a gauge reading above the top of
// its measuring range (gauges.h), for 1 s: a PCR 280 (PT-1, or PT-2 or
// PT-3 as the sample space gauge) above 1500 mbar, the RPT 200 AR (PT-4)
// above 1200 mbar. It ends after 1 s back in range. Checked in every mode,
// in Idle and while Off. Not latched, and no safe state: the mode carries
// on. A W-1 event as it starts, an OK event as it ends. The gauges over
// range now: "PT-2", "PT-1", "PT-2 and PT-1"; NULL with none.
const char *seq_over_range(void);
// The top of the range, mbar, of the one gauge over range; 0 with none or
// both.
int seq_over_range_top(void);

// The Pump page's readings: how long the pump valve's last open (or shut)
// took, ms, -1 before the first (kept over a restart, valvelog.h).
int32_t seq_valve_took_ms(bool open);
// The Pump page's Pump not ready check: the F-5 check in force while a
// mode runs (NONE in Idle, with the pump valve moving, and in a pump-down
// between the pumping down level and Pump to, the pumped down level in High temp); true while it counts, with the time left to F-5, ms, and the reading it
// counts on, 0.001 mbar (INT32_MIN: no reading). The pump-down check counts
// from each 10 % fall; it is shown counting once 30 s have passed without one.
typedef enum { SEQ_F5_NONE, SEQ_F5_LINE, SEQ_F5_PUMPDOWN, SEQ_F5_VACUUM } seq_f5_t;
bool seq_f5_watch(seq_f5_t *which, uint32_t *left_ms, int32_t *value);
// Helium in the sample space: true once the helium valve opens, false once
// it is pumped under 1 mb (the pump valve open and the sample space gauge under 1 mb); false
// at start-up and after Shut down (the gas is not known). Home colours the
// sample space by it.
bool seq_helium_in(void);
// The pump valve shutting after to_idle (STOP, a fault, a mode's end, Shut
// down): not shown shut yet, inside the valve switch wait. Past the wait it
// is F-4 (not with Disable valve switches On, where the wait ends it).
bool seq_valve_shutting(void);

#endif // _SEQ_H_
