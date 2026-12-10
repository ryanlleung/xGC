#include <math.h>
#include <string.h>

#include "rs485.h"
#include "rpt200.h"

/* rpt200.h has the protocol. */
#define POLL_MS    250
#define WAIT_MS    200
#define VALID_MS   750
#define ERR_EVERY  20        // every 20th query asks for the error code (5 s)
#define FLOOR_MBAR 1.0e-4f   // "000000": under range
#define LINE_N     32        // the longest frame taken; a longer one is garbled

static struct {
    char line[LINE_N];       // the frame coming in, up to its CR
    uint8_t n;
    bool over;               // the frame ran past LINE_N
    bool asked;              // a query out, its reply not yet in
    uint32_t ask_ms, good_ms;
    bool ever;               // a good pressure reply since the reset
    bool ok;
    bool high;               // the last good reply above RPT200_TOP_MBAR
    uint8_t count;
    float mbar;
    const char *why;
    char raw[8], err[8];
} r;

void rpt200_reset(void)
{
    memset(&r, 0, sizeof r);
    r.why = "no reply";
}

static unsigned checksum(const char *s, int n)
{
    unsigned c = 0;
    while (n-- > 0)
        c += (unsigned char)*s++;
    return c % 256;
}

static bool digits(const char *s, int n)
{
    for (int i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9')
            return false;
    return true;
}

static int number(const char *s, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++)
        v = v * 10 + (s[i] - '0');
    return v;
}

static void three(char *s, unsigned v)
{
    s[0] = (char)('0' + v / 100 % 10);
    s[1] = (char)('0' + v / 10 % 10);
    s[2] = (char)('0' + v % 10);
}

// "0010074002=?106\r": a query of parameter 740 (or 303) at address 1.
static void ask(uint32_t now)
{
    char q[16];
    uint16_t p = ++r.count % ERR_EVERY == 0 ? 303 : 740;
    memcpy(q, "00100", 5);
    three(q + 5, p);
    memcpy(q + 8, "02=?", 4);
    three(q + 12, checksum(q, 12));
    q[15] = '\r';
    if (!rs485_send(q, sizeof q))
        return;   // the last send is still going out: the next pass
    r.asked = true;
    r.ask_ms = now;
}

static void copy(char *to, const char *s, int n)
{
    if (n > 6)
        n = 6;
    memcpy(to, s, (size_t)n);
    to[n] = '\0';
}

// One frame, its CR taken off: checked, then its value taken.
static void take(uint32_t now)
{
    const char *s = r.line;
    int n = r.n;
    if (n >= 5 && s[3] == '0' && s[4] == '0')
        return;   // a query: the echo of the one sent
    r.asked = false;   // an answer, good or not: no wait for another
    if (n < 13 || !digits(s, 10)) {
        r.why = "garbled reply";
        return;
    }
    int len = number(s + 8, 2);
    if (n != 10 + len + 3 || !digits(s + n - 3, 3)) {
        r.why = "garbled reply";
        return;
    }
    if ((unsigned)number(s + n - 3, 3) != checksum(s, n - 3)) {
        r.why = "bad checksum";
        return;
    }
    if (memcmp(s, "001", 3) != 0 || s[3] != '1' || s[4] != '0') {
        r.why = "wrong address";
        return;
    }
    int param = number(s + 5, 3);
    const char *d = s + 10;
    if (param == 303) {
        copy(r.err, d, len);
        return;
    }
    if (param != 740)
        return;
    copy(r.raw, d, len);
    if (len == 6 && (memcmp(d, "NO_DEF", 6) == 0 || memcmp(d, "_RANGE", 6) == 0 || memcmp(d, "_LOGIC", 6) == 0)) {
        r.why = memcmp(d, "NO_DEF", 6) == 0 ? "refused (NO_DEF)"
              : memcmp(d, "_RANGE", 6) == 0 ? "refused (_RANGE)" : "refused (_LOGIC)";
        return;
    }
    if (len != 6 || !digits(d, 6)) {
        r.why = "not a pressure";
        return;
    }
    int m = number(d, 4), e = number(d + 4, 2);
    if (m == 0 && e == 0) {
        r.mbar = FLOOR_MBAR;
        r.high = false;
    } else if (m < 1000) {
        r.why = "not a pressure";
        return;
    } else {
        // Above the top (an exponent past 3 included, which no float
        // holds from 1E+39 up): over range, read as the top.
        float p = e - 20 > 3 ? 0.0f : (float)m / 1000.0f * powf(10.0f, (float)(e - 20));
        r.high = e - 20 > 3 || p > (float)RPT200_TOP_MBAR;
        r.mbar = r.high ? (float)RPT200_TOP_MBAR : p;
    }
    r.good_ms = now;
    r.ever = true;
}

void rpt200_poll(uint32_t now)
{
    char b[32];
    uint16_t got;
    while ((got = rs485_read(b, sizeof b)) > 0) {
        for (uint16_t i = 0; i < got; i++) {
            if (b[i] == '\r') {
                if (r.over)
                    r.why = "garbled reply";
                else
                    take(now);
                r.n = 0;
                r.over = false;
            } else if (r.n < LINE_N) {
                r.line[r.n++] = b[i];
            } else {
                r.over = true;
            }
        }
    }
    if (r.asked && (uint32_t)(now - r.ask_ms) >= WAIT_MS) {
        r.asked = false;
        r.why = "no reply";
    }
    if (!r.asked && (uint32_t)(now - r.ask_ms) >= POLL_MS)
        ask(now);
    r.ok = r.ever && (uint32_t)(now - r.good_ms) < VALID_MS;
}

bool rpt200_ok(void) { return r.ok; }
float rpt200_mbar(void) { return r.mbar; }
bool rpt200_over(void) { return r.high; }
const char *rpt200_why(void) { return r.why ? r.why : "no reply"; }
const char *rpt200_raw(void) { return r.raw; }
const char *rpt200_error(void) { return r.err; }
