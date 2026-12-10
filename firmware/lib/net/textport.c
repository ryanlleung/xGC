#include <stdarg.h>
#include <string.h>

#include "lvgl.h"   // lv_snprintf, lv_vsnprintf
#include "lib_config.h"
#include "link.h"
#include "ethlink.h"
#include "fixed.h"
#include "rtclock.h"
#include "sysinfo.h"
#include "events.h"
#include "textport.h"

/* --------------------------------------------------------------------------
 * The reply line: query replies and at most one refusal, joined by ';'.
 * ------------------------------------------------------------------------ */
static char out[256];
static size_t out_len;
static bool refused;

static void add(const char *fmt, va_list ap)
{
    if (out_len && out_len < sizeof out - 1)
        out[out_len++] = ';';
    if (out_len < sizeof out - 1) {
        lv_vsnprintf(out + out_len, sizeof out - out_len, fmt, ap);
        out_len += strlen(out + out_len);
    }
}

void textport_reply(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    add(fmt, ap);
    va_end(ap);
}

void textport_refuse(int err, const char *fmt, ...)
{
    char text[120];
    va_list ap;
    va_start(ap, fmt);
    lv_vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (text[0] >= 'a' && text[0] <= 'z')
        text[0] = (char)(text[0] - 'a' + 'A');   // the reasons are shared with the screen
    textport_reply("ERR %d %s", err, text);
    refused = true;
}

bool textport_number(const char *s, int dec, int64_t *v)
{
    if (!fixed_parse(&s, dec, v))
        return false;
    while (*s == ' ')
        s++;
    return *s == '\0';
}

const char *textport_after(const char *c, const char *words)
{
    const size_t n = strlen(words);
    if (strncmp(c, words, n) != 0 || (c[n] != ' ' && c[n] != '\0'))
        return NULL;
    return c + n;
}

/* --------------------------------------------------------------------------
 * The commands every controller has.
 * ------------------------------------------------------------------------ */
static bool common_query(const char *c)
{
    if (strcmp(c, "*IDN?") == 0) {
        textport_reply("%s,%s,%s", LIB_IDN, sysinfo_chip_id(), LIB_FW_VERSION);
    } else if (strcmp(c, "TIME?") == 0) {
        if (rtclock_valid())
            textport_reply("TIME %s", rtclock_iso());
        else
            textport_reply("TIME NONE");
    } else {
        return false;
    }
    return true;
}

static bool common_set(const char *c)
{
    const char *v_text = textport_after(c, "TIME SET");
    if (!v_text)
        return false;
    const char *why = rtclock_set_text(v_text[0] ? v_text + 1 : "");
    if (why && strncmp(why, "Expected", 8) == 0)
        textport_refuse(101, "Expected: TIME SET <YYYY-MM-DD> <HH:MM:SS>");
    else if (why && strncmp(why, "Outside", 7) == 0)
        textport_refuse(102, "%s", why);
    else if (why)
        textport_refuse(212, "%s", why);
    return true;
}

/* --------------------------------------------------------------------------
 * A line: the parts in order, one reply line.
 * ------------------------------------------------------------------------ */
static void part(const char *c, bool chained)
{
    const char *count = textport_after(c, "EVENT?");
    if (count) {
        int64_t n = 1;
        if (chained)
            textport_refuse(104, "EVENT? must be on its own line");
        else if (count[0] && !textport_number(count, 0, &n))
            textport_refuse(101, "Expected: EVENT? [<n>]");
        else if (n < 1 || n > 100)
            textport_refuse(102, "Outside 1 to 100");
        else
            events_send((int)n);   // the count line now, the events as the link has room
        return;
    }
    if (common_query(c) || textport_query(c))
        return;
    // Set commands need the product's switch On. Only the queries above are
    // free: a line that merely ends in '?' is not one.
    if (!textport_writes()) {
        textport_refuse(211, "Read only over the network");
        return;
    }
    if (common_set(c) || textport_set(c))
        return;
    textport_refuse(100, "Unknown command");
}

void textport_line(const char *line)
{
    link_count(false);   // remote traffic (link.h; link_write counts the reply)
    out_len = 0;
    out[0] = '\0';
    refused = false;
    if (strcmp(line, LINK_LINE_LONG) == 0) {
        textport_refuse(103, "Line too long");
    } else {
        bool chained = strchr(line, ';') != NULL;
        const char *p = line;
        while (*p && !refused) {
            char c[LINK_LINE_MAX + 1];
            size_t n = strcspn(p, ";");
            size_t a = 0, b = n;
            while (a < b && p[a] == ' ')
                a++;
            while (b > a && p[b - 1] == ' ')
                b--;
            if (b > a) {
                memcpy(c, p + a, b - a);
                c[b - a] = '\0';
                part(c, chained);
            }
            p += n;
            if (*p == ';')
                p++;
        }
    }
    if (out_len) {
        link_write(out);
        link_write("\r\n");
    }
}

void textport_task(void)
{
    static char line[LINK_LINE_MAX + 1];
    static uint32_t held_from;   // when the EVENT? reply being waited for began holding the next line
#if LIB_LINK_ETHERNET
    if (ethlink_take_new_client())
        events_stop();
#endif
    events_task();
    bool dumping = events_sending();
    if (!dumping)
        held_from = lv_tick_get();
    if ((!dumping || lv_tick_elaps(held_from) >= 500) && link_getline(line, sizeof line))
        textport_line(line);
}
