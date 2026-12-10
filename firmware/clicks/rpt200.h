#ifndef _RPT200_H_
#define _RPT200_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief A Pfeiffer RPT 200 AR gauge (Piezo/Pirani) on RS-485 (rs485.h):
 * the sample space gauge PT-4 when its model on the Gauges page is the
 * RPT 200 AR (cfg.h). io.c polls it.
 *
 * Pfeiffer Vacuum protocol: ASCII, 9600 baud 8N1, the gauge at address 1
 * (its address switch at 1). Every 250 ms a query of parameter 740, the
 * pressure:
 *   0010074002=?106<CR>     address 001, action 00 (a query), parameter
 *                           740, 2 data characters "=?", checksum 106
 * and its reply within 200 ms:
 *   0011074006100023025<CR> action 10 (a reply), 6 data characters, the
 *                           pressure 1000 hPa, checksum 025
 * The checksum is the sum of the characters before it, modulo 256, as
 * three digits. The pressure is "mmmmee": the mantissa 1000 to 9999 in
 * thousandths times 10 to the power ee less 20, in hPa (= mbar). "000000"
 * is under range: read as the floor of the range, 1E-4 mbar. Above
 * RPT200_TOP_MBAR, the top of the gauge's measuring range, the reply is
 * not a measured pressure: any reply above it, however large, is over
 * range (rpt200_over) and reads as the top, 1200 mbar. NO_DEF, _RANGE and
 * _LOGIC are the gauge's refusals. Every 20th query (5 s) is parameter
 * 303 instead, the gauge's own error code, for Diagnostics.
 *
 * The THVD1426 can hand back the query as it goes out (an echo): a frame
 * with action 00 is a query and is passed over.
 *
 * The reading is good while the last good pressure reply is under 750 ms
 * old; after that PT-4 has no reading (F-2, seq.c, after its 1 s), with
 * the reason (rpt200_why).
 */
// The top of the gauge's measuring range, mbar (1200 hPa).
#define RPT200_TOP_MBAR 1200

void rpt200_reset(void);             // a new start: no reading, nothing asked
void rpt200_poll(uint32_t now_ms);   // every main loop pass while the RPT 200 is the sample space gauge
bool rpt200_ok(void);                // a good pressure reply under 750 ms old (as of the last poll)
float rpt200_mbar(void);             // the last good reading, mbar (RPT200_TOP_MBAR at most)
bool rpt200_over(void);              // the last good reading was over range (above RPT200_TOP_MBAR)
// Why there is no reading: "no reply", "bad checksum", "refused (NO_DEF)", ...
const char *rpt200_why(void);
const char *rpt200_raw(void);        // the last pressure reply's data, "100023"; "" none yet
const char *rpt200_error(void);      // parameter 303 as last read, "000000"; "" none yet

#endif // _RPT200_H_
