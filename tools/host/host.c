/*
 * The board under the PC tests in tools/ (host.h): the clock, the serial
 * flash in RAM, the real-time clock's text and the event log.
 */
#include <stdarg.h>
#include <string.h>

#include "host.h"
#include "extflash.h"
#include "rtclock.h"
#include "tick.h"
#include "events.h"

uint32_t host_ms = 1000;
uint64_t tick_ms(void) { return host_ms; }
const char *rtclock_iso(void) { return "2026-01-01 00:00:00"; }

uint8_t host_flash[HOST_FLASH_SIZE];
void host_flash_blank(void) { memset(host_flash, 0xFF, sizeof host_flash); }
bool extflash_init(void) { return true; }
uint32_t extflash_jedec_id(void) { return 0xBF2643; }
void extflash_read(uint32_t a, void *b, size_t n) { memcpy(b, host_flash + a, n); }
bool extflash_erase_4k(uint32_t a)
{
    memset(host_flash + (a & ~0xFFFu), 0xFF, 4096);
    return true;
}
bool extflash_write(uint32_t a, const void *b, size_t n)
{
    const uint8_t *p = b;
    for (size_t i = 0; i < n; i++)
        host_flash[a + i] &= p[i];
    return true;
}

#define EV_MAX 4000
static char ev[EV_MAX][112];
static int ev_n;
int host_verbose;
void host_events_clear(void) { ev_n = 0; }
int host_event_count(void) { return ev_n; }
void events_add(const char *tag, const char *fmt, ...)
{
    char t[96];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    char *line = ev[ev_n < EV_MAX ? ev_n++ : EV_MAX - 1];
    snprintf(line, sizeof ev[0], "%s %s", tag, t);
    if (host_verbose)
        printf("%9.3f  %s\n", host_ms / 1000.0, line);
}
bool host_event(const char *words)
{
    for (int i = 0; i < ev_n; i++)
        if (strstr(ev[i], words))
            return true;
    return false;
}

int host_checks, host_fails;
int host_result(const char *name)
{
    printf("%s: %d checks, %d failed\n", name, host_checks, host_fails);
    return host_fails ? 1 : 0;
}
