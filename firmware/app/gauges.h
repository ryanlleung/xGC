#ifndef _GAUGES_H_
#define _GAUGES_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io.h"

/**
 * @brief The two pressure gauges, both on the Pfeiffer PCR 280 law:
 * P = 10^(V - 5.5) mbar, 1 V per decade, so
 * 1.2 V is 5e-5 mbar and 8.5 V is 1000 mbar.
 *
 * A signal outside GAUGE_MV_MIN to GAUGE_MV_MAX is no reading (F-2).
 *
 * The sample space gauge is read on channel D (PT-3, a PCR 280 through the
 * OmniControl) or channel C (PT-2, a PCR 280 on the rear DIN socket), or is
 * PT-4, an RPT 200 AR on RS-485 (the
 * Gauges page, cfg.h): its reading then comes from the gauge's replies
 * (rpt200.h), and no good reply for 750 ms is no reading.
 */
#define GAUGE_MV_MIN 500
#define GAUGE_MV_MAX 9500
// The top of the PCR 280's measuring range, 1500 mbar (5.5 + log10 1500 =
// 8.676 V): a good signal above it is over range, warning W-1 (seq.h).
// The RPT 200 AR's top is 1200 mbar (RPT200_TOP_MBAR, rpt200.h).
#define GAUGE_TOP_MBAR 1500
#define GAUGE_MV_TOP 8676

const char *gauge_name(io_gauge_t g);      // "PT-2", "PT-3" or "PT-4" by model, "PT-1"
bool gauge_mv_valid(int32_t mv);
float gauge_mbar_of_mv(int32_t mv);
// The reading now: false with no valid signal (or no Click answering yet).
bool gauge_ok(io_gauge_t g);
// mbar, or a negative number with no valid signal.
float gauge_mbar(io_gauge_t g);
// mbar in 0.001 units, rounded; INT32_MIN with no valid signal.
int32_t gauge_mmbar(io_gauge_t g);
// The top of the gauge's measuring range by model, mbar: 1500 for a PCR
// 280, 1200 for the RPT 200 AR.
int gauge_top_mbar(io_gauge_t g);
// A good reading above that top (W-1): a PCR 280 above 8.676 V, an RPT 200
// AR reply above 1200 mbar (read as 1200).
bool gauge_over(io_gauge_t g);
// Three significant figures in exponent form: "1.23E-02", "9.00E+02". For
// the text port's PRESSURE? and SETPOINT? (machine-read).
const char *gauge_fmt(char *buf, size_t n, float mbar);
// A pressure as a person reads it (the screens, the events): three
// significant figures, in plain decimals from 1 mbar up, "1013", "10.1",
// "9.64", "1.00", and below 1 mbar in exponent form with one exponent
// digit, "1.08E-1", "2.00E-2", "5.20E-4"; "0" for 0 or less. Rounded
// first, so 9.996 reads "10.0", 0.9996 "1.00" and 0.09996 "1.00E-1".
// 7 characters at most from 10^-9 to 10^6 mbar.
const char *gauge_text(char *buf, size_t n, float mbar);
// An axis label for the decade 10^dec mbar: plain from 1 mbar up ("1000",
// "100", "10", "1"), below 1 mbar in exponent form ("1E-1", "1E-2").
const char *gauge_decade(char *buf, size_t n, int dec);
// log10(mbar) x 1000, for the trend (-6000 to 4000).
int16_t gauge_log_milli(float mbar);
float gauge_mbar_of_log(int32_t log_milli);

#endif // _GAUGES_H_
