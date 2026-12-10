#include <stdarg.h>
#include <string.h>

#include "lvgl.h"
#include "link.h"
#include "tick.h"
#include "events.h"

#define EVT_N 100
#define EVT_LINE 128   // link room wanted before an EVENT? line goes out (and its size)

typedef struct {
    uint64_t t_ms;   // tick_ms() when it was logged
    char tag[6];
    char text[90];
} event_t;

static event_t events[EVT_N];
static uint32_t evt_count;   // total logged since power-up

static struct {
    bool active;
    uint32_t next, end, since;
} dump;

void events_add(const char *tag, const char *fmt, ...)
{
    event_t *e = &events[evt_count % EVT_N];
    va_list args;
    e->t_ms = tick_ms();
    lv_strlcpy(e->tag, tag, sizeof e->tag);
    va_start(args, fmt);
    lv_vsnprintf(e->text, sizeof e->text, fmt, args);
    va_end(args);
    evt_count++;
}

int events_count(void) { return evt_count < EVT_N ? (int)evt_count : EVT_N; }
uint32_t events_total(void) { return evt_count; }

bool events_get(int i, uint64_t *age_ms, const char **tag, const char **text)
{
    if (i < 0 || i >= events_count())
        return false;
    const event_t *e = &events[(evt_count - 1 - (uint32_t)i) % EVT_N];
    *age_ms = tick_ms() - e->t_ms;
    *tag = e->tag;
    *text = e->text;
    return true;
}

static void print(const event_t *e)
{
    char l[EVT_LINE];
    uint64_t age = tick_ms() - e->t_ms;
    lv_snprintf(l, sizeof l, "%lu.%lu,%s,%s\r\n", (unsigned long)(age / 1000), (unsigned long)(age % 1000 / 100),
                e->tag, e->text);
    link_write(l);
}

bool events_sending(void) { return dump.active; }
void events_stop(void) { dump.active = false; }

void events_send(int n)
{
    uint32_t have = evt_count < EVT_N ? evt_count : EVT_N;
    if ((uint32_t)n > have)
        n = (int)have;
    char c[24];
    lv_snprintf(c, sizeof c, "EVENT %d\r\n", n);
    link_write(c);
    dump.next = evt_count;
    dump.end = evt_count - (uint32_t)n;
    dump.since = lv_tick_get();
    dump.active = n > 0;
}

void events_task(void)
{
    if (!dump.active)
        return;
    for (int lines = 0; lines < 8; lines++) {        // a few per pass
        if (dump.next <= dump.end) {
            dump.active = false;
            return;
        }
        if (link_tx_room() < EVT_LINE) {
            if (lv_tick_elaps(dump.since) >= 2000)
                dump.active = false;                 // nobody reading: drop the rest
            return;
        }
        dump.since = lv_tick_get();
        uint32_t i = --dump.next;
        if (evt_count - i <= EVT_N)                  // not yet written over
            print(&events[i % EVT_N]);
        else
            link_write("0.0,LOST,written over\r\n");  // keeps the count right
    }
}
