/* The simulated rig: the two Click boards at their driver interface
 * (spi1.h, adswio.h, dio.h: io.c is compiled unchanged over these) and a
 * gas model of the sample space, the pump line and the two valves.
 *
 *   sample space  V1 2 L, PT-2, PT-3 or PT-4      helium in through FV-1
 *   pump line     V2 0.5 L, PT-1                  pump 3 L/s, ultimate 1E-03 mbar
 *   XV-1          0.5 L/s fully open, 0.8 s stroke, spring return, reeds at
 *                 95 % (ZSO-1) and 5 % (ZSC-1)
 *   FV-1         Q = 30 mbar.L/s x clamp((u - 0.1) / 0.9)^2 x (1 - P1 / Psup),
 *                 u the 0-10 V command over 10 V: a proportional valve's
 *                 foot, small flows near the start of its range
 *   leak          2E-04 mbar.L/s of air into the sample space
 *   pump leak     a knob, mbar.L/s of air into the pump line at 0 mbar,
 *                 falling to none at room pressure (a stopped pump letting
 *                 air back), 0 by default
 *   sink          a knob, L/s taken out of the sample space (gas cooling on
 *                 cold surfaces), 0 by default
 *   vent          a knob, the sample space open to the room at 0.2 L/s (the
 *                 sample stick out during Sample change), off by default
 *   gauges        PCR 280 law, V = 5.5 + log10(P), 0 to 10 V; the sample
 *                 space gauge can follow the space with a lag (a knob, a
 *                 time constant in s, 0 by default)
 *   RPT 200 AR    on the RS485 8 Click at address 1: answers parameter 740
 *                 (the sample space as its gauge reads it) and 303 (error code
 *                 000000) 10 ms after a query, 1 ms a character each way;
 *                 knobs for no reply, a bad checksum, a refusal (NO_DEF), a
 *                 garbled reply, a reply far over range (999999, 9.999E+79)
 *                 and the Click's echo
 *
 * Rough numbers, chosen so a run takes seconds to minutes: they are not a
 * model of any one cryostat. sim_get/sim_set (sim_main.c) reach the knobs
 * by number; index.html and tests/sim-node.js list them. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "spi1.h"
#include "adswio.h"
#include "dio.h"
#include "rs485.h"
#include "io.h"
#include "sim_io.h"

gas_t G;

void gas_init(void)
{
    G = (gas_t){ 0 };
    G.p1 = 1000.0;     // air, at room pressure
    G.p2 = 1e-3;       // the pump running, its line pumped down
    G.pump = 1;
    G.psl = 1;
    G.psup = 2000.0;   // the regulator before FV-1: 1 bar gauge
    G.leak = 2e-4;
    G.p1_read = G.p1;
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static int32_t gauge_mv(double p, int fail)
{
    if (fail == 1) return 0;          // unplugged
    if (fail == 2) return 10000;      // signal high (10.2 V at the input reads 10 V)
    if (fail == 3) return 9000;       // over the measuring range: 9 V, 3160 mbar
    double v = 5.5 + log10(p < 1e-9 ? 1e-9 : p);
    return (int32_t)lround(clampd(v, 0.0, 10.0) * 1000.0);
}

int32_t gas_mv(int which)
{
    return which ? gauge_mv(G.p2, G.pt_fail[1]) : gauge_mv(G.pt1_lag > 0 ? G.p1_read : G.p1, G.pt_fail[0]);
}

// The pilot output as it reaches the solenoid: EN high, the channel on and
// no fault that cuts it.
static bool pilot_live(void)
{
    return G.en && G.pilot && !G.dio_dead &&
           !(G.dio_fault & (IO_DIO_OVERLOAD | IO_DIO_SUPPLY | IO_DIO_THERMAL));
}

// The MAX14906 watchdog, on from dio_init: no SPI access for 600 ms turns
// the outputs off and flags it, the pilot on or not.
static void dio_watchdog(uint32_t now_ms)
{
    if (G.en && G.dio_wd_on && now_ms - G.dio_last_ms > 600) {
        G.pilot = 0;
        G.dio_wd = 1;
    }
}

void gas_tick(double dt, uint32_t now_ms)
{
    dio_watchdog(now_ms);
    // XV-1 moves at 1 / 0.8 s towards open while the pilot is live.
    if (!G.stuck) {
        double to = pilot_live() ? 1.0 : 0.0, step = dt / 0.8;
        G.x = G.x < to ? fmin(to, G.x + step) : fmax(to, G.x - step);
    }
    // FV-1: 0 V when the AD-SWIO is held in reset or not answering.
    double u = (!G.aio_dead && !G.aio_in_reset) ? G.c_mv / 10000.0 : 0.0;
    double q_he = 0.0;
    if (G.psl && G.p1 < G.psup) {
        double f = clampd((u - 0.1) / 0.9, 0.0, 1.0);
        q_he = 30.0 * f * f * (1.0 - G.p1 / G.psup);
    }
    G.q_he = q_he;
    double q12 = 0.5 * G.x * (G.p1 - G.p2);
    double q_pump = G.pump ? 3.0 * fmax(0.0, G.p2 - 1e-3) : 0.0;
    double q_sink = G.sink * G.p1;
    double q_pleak = G.pump_leak * fmax(0.0, 1.0 - G.p2 / 1013.0);
    double q_vent = G.vent ? 0.2 * (G.p1 - 1013.0) : 0.0;   // out above room pressure, air in below
    G.p1 += (q_he + G.leak - q12 - q_sink - q_vent) / 2.0 * dt;
    G.p2 += (q12 - q_pump + q_pleak + (G.pump ? 0.0 : 1e-4)) / 0.5 * dt;
    if (G.p1 < 1e-6) G.p1 = 1e-6;
    if (G.p2 < 1e-6) G.p2 = 1e-6;
    // The sample space gauge follows the space as a first-order lag.
    G.p1_read = G.pt1_lag > 0 ? G.p1_read + (G.p1 - G.p1_read) * (1.0 - exp(-dt / G.pt1_lag)) : G.p1;
}

/* ---- spi1.h: only what io.c calls ---------------------------------------- */
void spi1_init(void) { G.en = 1; }   // EN held high, as on the board
void spi1_aio_reset(bool low)
{
    if (low) {
        G.aio_in_reset = 1;
        G.c_mv = 0;   // channel A high impedance: 0 V into the valve
    }
}

/* ---- adswio.h ------------------------------------------------------------- */
extern uint32_t sim_ms_now(void);

// Not answering: dead, or still starting after power-up.
static bool aio_gone(void) { return G.aio_dead || sim_ms_now() < G.aio_late * 1000.0; }
static bool dio_gone(void) { return G.dio_dead || sim_ms_now() < G.dio_late * 1000.0; }

bool adswio_init(void)
{
    if (aio_gone()) return false;
    G.aio_in_reset = 0;
    G.c_mv = 0;
    G.aio_restarted = 0;
    G.adc_stopped = 0;
    return true;
}

void adswio_pt1_d(bool d) { G.p1_d = d; }

// A stopped ADC keeps its last results. The sample space gauge's channel, A or D, reads the
// gauge where it is plugged in, and 0 V with nothing on it.
static int32_t adc_mv[2];

bool adswio_read(int32_t *p1_mv, int32_t *b_mv, uint16_t *alert, bool *converting)
{
    if (aio_gone()) return false;
    if (!G.adc_stopped) {
        bool there = G.pt1_plug == 0 || G.pt1_plug == (G.p1_d ? 2 : 1);
        adc_mv[0] = there ? gas_mv(0) : 0;   // channel D (PT-3) or C (PT-2)
        adc_mv[1] = gas_mv(1);               // channel B: PT-1
    }
    *p1_mv = adc_mv[0];
    *b_mv = adc_mv[1];
    *alert = G.aio_restarted ? ADSWIO_ALERT_RESET : (uint16_t)G.aio_alert;
    *converting = !G.adc_stopped;
    G.aio_restarted = 0;
    return true;
}

bool adswio_set_valve(int32_t mv)
{
    if (aio_gone()) return false;
    G.c_mv = mv < 0 ? 0 : mv > 10000 ? 10000 : mv;
    return true;
}

/* ---- dio.h ---------------------------------------------------------------- */
bool dio_init(void)
{
    if (dio_gone()) return false;
    G.pilot = 0;
    G.dio_wd = 0;
    G.dio_wd_on = 1;
    G.en = 1;
    G.dio_last_ms = sim_ms_now();
    return true;
}
void dio_off(void) { G.pilot = 0; }
bool dio_settings_ok(void) { return !dio_gone(); }

bool dio_set(bool pilot)
{
    if (dio_gone()) return false;
    dio_watchdog(sim_ms_now());
    G.pilot = pilot;
    G.dio_last_ms = sim_ms_now();
    return true;
}

static uint8_t dio_levels(void)
{
    bool zso = G.x >= 0.95, zsc = G.x <= 0.05;
    if (G.reeds == 1) zso = zsc = true;
    else if (G.reeds == 2) zso = zsc = false;
    else if (G.reeds == 3) zso = false;
    else if (G.reeds == 4) zsc = false;
    return (uint8_t)((pilot_live() ? 1 : 0) | (zsc ? 2 : 0) | (zso ? 4 : 0) | (G.psl ? 8 : 0));
}

bool dio_read(uint8_t *levels, uint8_t *faults)
{
    if (dio_gone()) return false;
    dio_watchdog(sim_ms_now());
    *levels = dio_levels();
    *faults = (uint8_t)(G.dio_fault | (G.dio_wd ? IO_DIO_WATCHDOG : 0));
    G.dio_wd = 0;
    G.dio_last_ms = sim_ms_now();
    return true;
}

/* ---- rs485.h: the RS485 8 Click, an RPT 200 AR on its pair -------------- */
// The bytes on their way to rs485_read, each with the ms it arrives.
#define RS_Q 256
static struct { char c; uint32_t at; } rs_q[RS_Q];
static int rs_head, rs_tail;
static uint32_t rs_busy_until;

static void rs_put(char c, uint32_t at)
{
    int next = (rs_head + 1) % RS_Q;
    if (next == rs_tail) return;   // full: the byte is lost
    rs_q[rs_head].c = c;
    rs_q[rs_head].at = at;
    rs_head = next;
}

void rs485_on(bool on)
{
    G.rs_on = on;
    rs_head = rs_tail = 0;
    rs_busy_until = 0;
}

static unsigned rs_sum(const char *s, int n)
{
    unsigned c = 0;
    while (n-- > 0) c += (unsigned char)*s++;
    return c % 256;
}

// The pressure as the gauge sends it: "mmmmee", 1.000E+3 as "100023".
static void rpt_value(char *d, double p)
{
    if (p < 1e-4) { strcpy(d, "000000"); return; }
    int e = (int)floor(log10(p));
    long m = lround(p / pow(10.0, e) * 1000.0);
    if (m >= 10000) { m = 1000; e++; }
    if (m < 1000) { m *= 10; e--; }
    snprintf(d, 7, "%04ld%02d", m, e + 20);
}

bool rs485_send(const char *s, uint16_t n)
{
    uint32_t now = sim_ms_now();
    if (!G.rs_on || n == 0 || n > RS485_MAX || now < rs_busy_until) return false;
    rs_busy_until = now + n;   // 1 ms a character at 9600 baud
    if (G.rpt_echo)
        for (int i = 0; i < n; i++) rs_put(s[i], now + (uint32_t)i + 1);
    // A query at address 1: "001 00 ppp 02 =? ccc CR".
    if (n != 16 || memcmp(s, "00100", 5) != 0 || memcmp(s + 8, "02=?", 4) != 0 || s[15] != '\r') return true;
    unsigned c = (unsigned)((s[12] - '0') * 100 + (s[13] - '0') * 10 + (s[14] - '0'));
    if (c != rs_sum(s, 12)) return true;   // the gauge passes over a bad query
    G.rpt_asked++;
    if (G.rpt_fail == 1) return true;
    char d[8], f[40];
    if (memcmp(s + 5, "740", 3) == 0)
        rpt_value(d, G.pt1_lag > 0 ? G.p1_read : G.p1);
    else if (memcmp(s + 5, "303", 3) == 0)
        strcpy(d, "000000");
    else
        strcpy(d, "NO_DEF");
    if (G.rpt_fail == 3) strcpy(d, "NO_DEF");
    if (G.rpt_fail == 5 && memcmp(s + 5, "740", 3) == 0) strcpy(d, "999999");
    int k = snprintf(f, sizeof f, "00110%.3s06%s", s + 5, d);
    unsigned sum = rs_sum(f, k) + (G.rpt_fail == 2 ? 1 : 0);
    k += snprintf(f + k, sizeof f - k, "%03u\r", sum % 256);
    if (G.rpt_fail == 4) { memmove(f + 7, f + 8, (size_t)(k - 8)); k--; }   // a character lost
    uint32_t t = rs_busy_until + 10;
    for (int i = 0; i < k; i++) rs_put(f[i], t + (uint32_t)i + 1);
    return true;
}

uint16_t rs485_read(char *buf, uint16_t max)
{
    uint32_t now = sim_ms_now();
    uint16_t n = 0;
    if (!G.rs_on) return 0;
    while (rs_tail != rs_head && n < max && rs_q[rs_tail].at <= now) {
        buf[n++] = rs_q[rs_tail].c;
        rs_tail = (rs_tail + 1) % RS_Q;
    }
    return n;
}
