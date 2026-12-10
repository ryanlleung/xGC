#include <stdarg.h>
#include <string.h>

#include "lvgl.h"   // lv_snprintf, lv_vsnprintf
#include "xgc_config.h"
#include "link.h"
#include "fixed.h"
#include "rtclock.h"
#include "sysinfo.h"
#include "io.h"
#include "gauges.h"
#include "outputs.h"
#include "cfg.h"
#include "seq.h"
#include "events.h"
#include "hours.h"
#include "textport.h"
#include "remote.h"

// A set command taken, as a NET event.
static void net(const char *fmt, ...)
{
    char t[64];
    va_list args;
    va_start(args, fmt);
    lv_vsnprintf(t, sizeof t, fmt, args);
    va_end(args);
    events_add("NET", "Text port: %s", t);
}

/*
 * Error codes:
 *   100 to 104, 211 and 212 are the text port library's (textport.h)
 *   203 reset the fault first     205 no valid pressure
 *   210 not reset, cause still present
 *   213 controller off: TURN ON (or a double tap on the screen) first
 *   212 also: not over the network (MODE MANUAL), a setpoint refused
 *   220 go to Idle first          221 purge first
 *   222 no helium supply          223 pump not ready
 *   224 pump valve not shown shut
 */

/* --------------------------------------------------------------------------
 * Queries
 * ------------------------------------------------------------------------ */
static const char *pressure(char *b, size_t n, io_gauge_t g)
{
    if (!gauge_ok(g)) {
        lv_snprintf(b, n, "NONE");
        return b;
    }
    return gauge_fmt(b, n, gauge_mbar(g));
}

// ALARM?: the faults latched, oldest first (tag, whether ALARM RESET clears
// it now, text). The parts join with '|'; a '|' or ';' in a text would split
// the reply, so it becomes ','. Every fault's tag is in the reply: when the
// texts do not all fit, a text is shortened to leave room for the parts
// after it.
#define ALARM_PART_MIN 7     // "|F-n,1," : a part with no text
static void alarm_query(void)
{
    char a[220];             // with the other replies Frappy asks for on the same line
    size_t n = 0;
    seq_fault_t f;
    int count = seq_fault_count();
    a[0] = '\0';
    for (int i = 0; i < count && seq_fault_get(i, &f); i++) {
        size_t after = (size_t)(count - 1 - i) * ALARM_PART_MIN;
        size_t room = sizeof a - n - 1 > after ? sizeof a - n - 1 - after : 0;
        char t[100];
        int head = lv_snprintf(t, sizeof t, "%s%s,%d,", n ? "|" : "", f.tag, f.can_reset ? 1 : 0);
        size_t keep = room > (size_t)head ? room - (size_t)head : 0;
        if (keep + head + 1 > sizeof t)
            keep = sizeof t - head - 1;
        lv_strlcpy(t + head, f.text, keep + 1);
        for (char *c = t + head; *c; c++)
            if (*c == '|' || *c == ';')
                *c = ',';
        if (strlen(t) > room)
            break;
        n += (size_t)lv_snprintf(a + n, sizeof a - n, "%s", t);
    }
    if (n)
        textport_reply("ALARM %s", a);
    else
        textport_reply("ALARM NONE");
}

// One query; false if it is not one of the set (textport.h).
bool textport_query(const char *c)
{
    char a[24], b[24];
    if (strcmp(c, "MODE?") == 0) {
        textport_reply("MODE %s", seq_off() ? "OFF" : seq_mode_word(seq_mode()));
    } else if (strcmp(c, "STEP?") == 0) {
        textport_reply("STEP %s", seq_step_text(a, sizeof a, true));
    } else if (strcmp(c, "PRESSURE?") == 0) {
        textport_reply("PRESSURE %s %s mbar", pressure(a, sizeof a, IO_PT1), pressure(b, sizeof b, IO_PT2));
    } else if (strcmp(c, "SETPOINT?") == 0) {
        textport_reply("SETPOINT %s mbar", gauge_fmt(a, sizeof a, (float)cfg_get(CFG_LT_SP) / 1000.0f));
    } else if (strcmp(c, "VALVES?") == 0) {
        int16_t h = out_helium_cmd();
        textport_reply("VALVES PUMP %s HELIUM %d.%d %%", out_pump_word(), h / 10, h % 10);
    } else if (strcmp(c, "HELIUM?") == 0) {
        const io_state_t *io = io_state();
        textport_reply("HELIUM %s", !io->dio_ok ? "NONE" : io->psl ? "OK" : "LOW");
    } else if (strcmp(c, "PURGED?") == 0) {
        textport_reply("PURGED %d", cfg_purged() ? 1 : 0);
    } else if (strcmp(c, "ALARM?") == 0) {
        alarm_query();
    } else if (strcmp(c, "GAUGE?") == 0) {
        // The sample space gauge (Menu > Gauges): "GAUGE PCR 280 via OmniControl", "GAUGE RPT 200 AR"
        // or "GAUGE PCR 280 direct".
        textport_reply("GAUGE %s", cfg_pt1_name(cfg_pt1_model()));
    } else if (strcmp(c, "HOURS?") == 0) {
        // The run time over the controller's life, 0.1 h (hours.h).
        textport_reply("HOURS %s h", fixed_fmt(a, sizeof a, (int64_t)(hours_minutes() / 6), 1));
    } else {
        return false;
    }
    return true;
}

/* --------------------------------------------------------------------------
 * Set commands: silent unless refused.
 * ------------------------------------------------------------------------ */

// mbar as "10", "0.25" or "1.00E+01" into 0.001 mbar, rounded.
static bool mbar_number(const char *s, int64_t *v)
{
    char m[24];
    size_t i = 0;
    while (s[i] && s[i] != 'E' && s[i] != 'e' && i < sizeof m - 1) {
        m[i] = s[i];
        i++;
    }
    m[i] = '\0';
    if (s[i] && s[i] != 'E' && s[i] != 'e')
        return false;   // longer than m: refused, never cut short
    int64_t x;
    if (!textport_number(m, 6, &x))   // 10^-6 mbar
        return false;
    int e = 0;
    if (s[i] == 'E' || s[i] == 'e') {
        int64_t ev;
        if (!textport_number(s + i + 1 + (s[i + 1] == '+'), 0, &ev) || ev < -9 || ev > 9)
            return false;
        e = (int)ev;
    }
    for (; e > 0; e--) {
        if (x > INT64_MAX / 100)
            return false;
        x *= 10;
    }
    for (; e < 0; e++)
        x /= 10;
    *v = (x >= 0 ? x + 500 : x - 500) / 1000;   // to 0.001 mbar
    return true;
}

// One set command; false if it is not one of the set (textport.h).
bool textport_set(const char *c)
{
    const char *why, *v_text;
    int64_t v;
    char a[16];

    if ((v_text = textport_after(c, "SETPOINT")) != NULL) {
        if (!v_text[0] || !mbar_number(v_text + 1, &v))
            textport_refuse(101, "Expected: SETPOINT <mbar>");
        else if (v < 100 || v > 100000)
            textport_refuse(102, "Outside 0.1 to 100 mbar");
        else if (!cfg_set_setpoint((int32_t)v, &why))
            textport_refuse(212, "%s", why);
        else
            net("setpoint %s mbar", gauge_text(a, sizeof a, (float)v / 1000.0f));
    } else if ((v_text = textport_after(c, "MODE")) != NULL) {
        seq_mode_t m = v_text[0] ? seq_mode_of_word(v_text + 1) : SEQ_N;
        if (m == SEQ_N) {
            textport_refuse(101, "Expected: MODE IDLE, PURGE, LOW TEMP, HIGH TEMP or SAMPLE CHANGE");
        } else if (m == SEQ_IDLE) {
            net("MODE IDLE");
            seq_stop("text port");
        } else if (m == SEQ_MANUAL) {
            textport_refuse(212, "Manual is on the screen only");
        } else {
            int err = seq_start(m, "text port", &why);
            if (err)
                textport_refuse(err, "%s", why);
        }
    } else if (strcmp(c, "TURN ON") == 0) {
        // OFF to Idle, as the double tap on the screen. On already: nothing
        // to do. There is no turning off from here: Shut down is on the
        // screen only.
        if (seq_turn_on("text port"))
            net("turned on");
    } else if (textport_after(c, "TURN")) {
        textport_refuse(101, "Expected: TURN ON");
    } else if (strcmp(c, "STOP") == 0) {
        net("STOP");
        seq_stop("text port");
    } else if (strcmp(c, "ALARM RESET") == 0) {
        char left[40];
        if (!seq_fault_count())
            return true;
        seq_reset(left, sizeof left);
        if (left[0])
            textport_refuse(210, "Not reset, cause still present: %s", left);
        else
            net("fault reset");
    } else {
        return false;
    }
    return true;
}

// Set commands are taken while Network control is On.
bool textport_writes(void)
{
    return cfg_remote();
}
