#ifndef _CFG_H_
#define _CFG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Settings store: the mode, check and system settings in one
 * record with a revision number and a CRC32, in the board's serial flash
 * (extflash.c).
 *
 * Two 4 KB sectors are used in turn: a save goes to the sector not holding
 * the newest record, is read back and checked, and only then counts as
 * saved, so a failed or interrupted save leaves the last good record. At
 * start-up the newest valid record is loaded; with none, the factory
 * defaults are used and an event says so. Nothing moves at start-up either
 * way.
 *
 * Record version 8 is written. Version 1 to 7 records load through a
 * converter (cfg.c convert), tested in the simulator from a flash of each
 * (simulator/tests/fixtures/cfg-v1.b64 to cfg-v7.b64).
 *
 * Three things act on the record:
 *   Save   cfg_save_with(): the screens' edits and the settings in use,
 *          checked together, written, then put in use, all or nothing.
 *   Undo   cfg_undo(): the newest save put back in use.
 *   Reset  cfg_reset_factory(): the mode and pump settings back to
 *          factory and Disable valve switches Off, saved; the name, the
 *          address, Network control and Dark mode stay. Idle only.
 * The name, the address, Network control, Dark mode and Disable valve
 * switches are set live and saved at once with cfg_save_system(). The Low temp setpoint from the
 * text port and the Purge cycles from the Mode page are saved at once with
 * the rest as last saved.
 */

// After io_init (nothing here moves an output).
void cfg_init(void);
// Number of settings differing from the newest saved record (or, with none
// saved, from the start-up values).
int cfg_unsaved(void);

/* --------------------------------------------------------------------------
 * Settings by key. Units: pressures 0.001 mbar, openings 0.1 %, pulse
 * 0.1 s, times as named.
 * ------------------------------------------------------------------------ */
typedef enum {
    // Mode settings, every pump-down
    CFG_PUMP_TO,       // pump to: Purge's, Low temp's and High temp's pump-downs
    // Mode settings, Purge (the cycles on the Mode page's Purge tile)
    CFG_PU_CYCLES,     // cycles
    CFG_PU_FILL_TO,    // fill to
    CFG_PU_FILL_OPEN,  // fill opening
    CFG_PU_SETTLE,     // settle time, s, both valves shut between pump and fill
    // Mode settings, Low temp
    CFG_LT_SP,         // setpoint (also SETPOINT)
    CFG_LT_BAND,       // band, both ways: 0.1 % of the setpoint, or the band minimum if bigger
    CFG_LT_BAND_MIN,   // band minimum
    CFG_LT_FILL_OPEN,  // fill opening: the helium valve's one opening in Low temp
    CFG_LT_PULSE,      // fill pulse, 0.1 s
    CFG_LT_SETTLE,     // settle: the longest wait for a steady reading, 0.1 s
    // Mode settings, Sample change
    CFG_SC_OPEN,       // opening: the helium valve's flow for the whole mode
    // Checks
    CFG_CK_READY,      // pump ready level: the start checks
    CFG_CK_FAULT,      // pump line alarm level: F-5 with the pump valve shut, at or above the ready level
    CFG_CK_SETTLE,     // pump line alarm time, s: F-5 with the pump valve shut
    CFG_CK_WAIT,       // valve switch wait, s (F-4)
    CFG_CK_VAC,        // pumped down alarm time, s: F-5 with the pump valve open, Pump to reached
    CFG_CK_STALL,      // pumping down alarm time, s: F-5 in a pump-down not 10 % lower in it
    CFG_CK_VAC_LVL,    // pumped down alarm level: F-5 with the pump valve open, Pump to reached
    CFG_CK_STALL_LVL,  // pumping down alarm level: a pump-down stalled above it is F-5
    CFG_N
} cfg_key_t;

// BASE: what Undo goes back to and unsaved is counted against, the saved
// record or, before the first save, the factory one.
typedef enum { CFG_FROM_LIVE, CFG_FROM_SAVED, CFG_FROM_BASE, CFG_FROM_FACTORY } cfg_from_t;

int32_t cfg_get(cfg_key_t k);   // live value
// A setting from the live values, the newest save or the factory record.
// False if nothing is saved, or k is no key.
bool cfg_value(cfg_from_t from, cfg_key_t k, int32_t *v);
bool cfg_rev(cfg_from_t from, uint32_t *rev, const char **saved_at);
void cfg_range(cfg_key_t k, int32_t *lo, int32_t *hi);
const char *cfg_key_name(cfg_key_t k);   // "LT_SP", for the events and the simulator
// Applies the live values with v[k] for each set[k], checked together, then
// saves. Nothing changes unless all of it is good.
bool cfg_save_with(const int32_t v[CFG_N], const bool set[CFG_N], const char **why);
// The same checks, then the values put in use without saving.
bool cfg_apply_with(const int32_t v[CFG_N], const bool set[CFG_N], const char **why);
bool cfg_undo(const char **why);
const char *cfg_undo_why(void);   // why Undo cannot run now, or NULL
bool cfg_reset_factory(const char **why);

// Purged: set when Purge completes, cleared when Purge or
// Sample change starts and at Shut down. Not kept: every start is not
// purged, since the sample space may have been opened while the controller
// was off.
bool cfg_purged(void);
void cfg_set_purged(bool on);
// The Low temp setpoint from the text port: checked, put in use and saved
// at once with the rest of the record as last saved.
bool cfg_set_setpoint(int32_t mmbar, const char **why);
// The Purge cycles and the Sample change opening (0.1 %) from the Mode
// page, the same way.
bool cfg_set_cycles(int32_t n, const char **why);
bool cfg_set_sc_open(int32_t pm, const char **why);

/* --------------------------------------------------------------------------
 * System
 * ------------------------------------------------------------------------ */
#define CFG_NAME_LEN 16

// Controller name, shown on Home. Set live; cfg_save_system() keeps it.
const char *cfg_name(void);
const char *cfg_factory_name(void);   // "xGC"
bool cfg_name_ok(const char *n);
bool cfg_set_name(const char *n, const char **why);

// Ethernet address (static only), a.b.c.d as a << 24 | b << 16 |
// c << 8 | d (netaddr.h); 0 0 is the build's XGC_IP. Set live
// (cfg_save_system() keeps it); the link uses the one loaded at start-up
// (ethlink_boot_addr, in cfg.c).
void cfg_net(uint32_t *ip, uint32_t *mask);
bool cfg_set_net(uint32_t ip, uint32_t mask, const char **why);
bool cfg_net_restart_due(void);   // the live address differs from the one in use

// Network control: Off (the default), the text port answers queries only
// (ERR 211). Set live (cfg_save_system() keeps it); a change is a NET event.
bool cfg_remote(void);
void cfg_set_remote(bool on);
// Dark mode: the screens' dark colour set (Menu > Dark mode). Set live
// (cfg_save_system() keeps it); Factory reset keeps it.
bool cfg_dark(void);
void cfg_set_dark(bool on);
// Disable valve switches: Off (the default), the pump valve's open and shut
// switches prove its position; On, the valve counts as moved once the
// valve switch wait (CFG_CK_WAIT) has passed after a command, and F-4 is
// not checked (outputs.c, seq.c). Idle only. Set live (cfg_save_system()
// keeps it); Factory reset turns it Off.
bool cfg_reeds_off(void);
bool cfg_set_reeds_off(bool on, const char **why);
// The sample space gauge (Menu > Gauges, its card beside the reading):
// PT-3, a PCR 280 through the OmniControl, on the AD-SWIO's channel D (J1,
// the default); PT-4, the RPT 200 AR on RS-485 (clicks/rpt200.h, the RS485
// 8 Click on); or PT-2, a PCR 280 plugged straight into the rear panel's DIN
// socket, on the AD-SWIO's channel C. PT-1 is the PCR 280 on channel B. Idle only. Set
// live (cfg_save_system() keeps it); Factory reset keeps it.
typedef enum { CFG_PT1_PCR280, CFG_PT1_RPT200, CFG_PT1_PCR280_D, CFG_PT1_N } cfg_pt1_t;
cfg_pt1_t cfg_pt1_model(void);
// "PCR 280 via OmniControl", "RPT 200 AR", "PCR 280 direct"
const char *cfg_pt1_name(cfg_pt1_t m);
// "PT-3", "PT-4", "PT-2"
const char *cfg_pt1_tag(cfg_pt1_t m);
bool cfg_set_pt1_model(cfg_pt1_t m, const char **why);
// Saves the name, the address, Network control, Dark mode, Disable valve
// switches and the sample space gauge's model as they are now, with the rest of the record as
// last saved.
bool cfg_save_system(const char **why);

#endif // _CFG_H_
