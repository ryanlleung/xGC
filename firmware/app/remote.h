#ifndef _REMOTE_H_
#define _REMOTE_H_

/**
 * @brief The text port commands, on TCP 5025. The reply
 * rules, *IDN?, TIME?, TIME SET and EVENT? are the text port library's
 * (lib/net/textport.h); the rest are here.
 *
 *   *IDN?  MODE?  STEP?  PRESSURE?  SETPOINT?  VALVES?  HELIUM?  PURGED?
 *   ALARM?  EVENT? [n]  TIME?  HOURS?  GAUGE?
 *   MODE <name>  STOP  SETPOINT <mbar>  ALARM RESET
 *   TIME SET <YYYY-MM-DD> <HH:MM:SS>
 *
 * Queries always work; set commands, STOP included, need Network control
 * On (ERR 211).
 *
 * Pressures in mbar, three significant figures in exponent form
 * ("1.23E-02"); SETPOINT takes a plain number or that form. HOURS? gives
 * the run time over the controller's life in 0.1 h ("HOURS 336.0 h").
 * GAUGE? gives the sample space gauge's model, set on the Gauges page
 * ("GAUGE PCR 280", "GAUGE RPT 200 AR").
 */

// The commands are run by textport_task() through textport_query() and
// textport_set() in remote.c.

#endif // _REMOTE_H_
