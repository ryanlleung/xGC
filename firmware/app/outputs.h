#ifndef _OUTPUTS_H_
#define _OUTPUTS_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief The output module: the only way to the two
 * outputs, for the sequences, the Valves page and the text port alike.
 *
 *   Never both open. The helium valve may open only with the pump valve
 *   pilot off for OUT_DEAD_MS and the valve shown shut (out_reeds_shut). The pilot may
 *   come on only once the helium command has been 0 for OUT_DEAD_MS.
 *
 * A refused change leaves both outputs as they were and gives the reason,
 * in the screen's words ("Shut the pump valve first").
 */
#define OUT_DEAD_MS 200   // fixed constant, not a setting
#define OUT_SHOWN_MS 600  // a helium opening stays on the screens this long from its start at the least

// Pump valve pilot on (open) or off (shut).
bool out_pump(bool open, const char **why);
// Helium valve command, 0.1 % (0 to 1000).
bool out_helium(int16_t pm, const char **why);
// Safe state: both outputs off at once (STOP, a fault, Idle).
void out_safe(void);
// Every main loop pass, after io_poll.
void out_task(void);

bool out_pilot(void);            // pilot as commanded
int16_t out_helium_cmd(void);    // helium command, 0.1 %
// The helium valve as the screens show it: the command, or the last opening
// until OUT_SHOWN_MS from its start, so a short pulse is seen.
int16_t out_helium_shown(void);
// The largest helium command since the last call (the trend, once a second).
int16_t out_helium_peak(void);
// The pump valve's position by its reeds: OPEN is ZSO-1 closed, SHUT
// ZSC-1 closed, MOVING neither, FAULT both. With Disable valve switches On
// (cfg.h) the reeds are not read: the position commanded once the valve
// switch wait has passed since the change, MOVING until then.
enum { OUT_POS_MOVING, OUT_POS_OPEN, OUT_POS_SHUT, OUT_POS_FAULT };
int out_pump_pos(void);
// The pump valve as the screens show it: MOVING from the command on, until
// the switches show it there or the valve switch wait has passed (then the
// switches as read, so a valve that did not follow shows where it is). With
// Disable valve switches On, the position commanded at once.
int out_pump_shown(void);
// Shut: out_pump_pos() SHUT; open: OPEN.
bool out_reeds_shut(void);
bool out_reeds_open(void);
// "OPEN", "SHUT", "MOVING", "FAULT" (out_pump_pos) or "NONE" (the DIGI I/O
// Click not answering).
const char *out_pump_word(void);

#endif // _OUTPUTS_H_
