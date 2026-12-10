#ifndef _HOST_LVGL_H_
#define _HOST_LVGL_H_

/*
 * The few LVGL functions the firmware's application files use, for the PC
 * tests in tools/ (the tests build no screen). The tick is the test's own
 * clock, host_ms (host.h).
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern uint32_t host_ms;

static inline uint32_t lv_tick_get(void) { return host_ms; }
static inline uint32_t lv_tick_elaps(uint32_t t) { return host_ms - t; }

static inline int lv_vsnprintf(char *b, size_t n, const char *fmt, va_list ap)
{
    return vsnprintf(b, n, fmt, ap);
}

static inline int lv_snprintf(char *b, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(b, n, fmt, ap);
    va_end(ap);
    return r;
}

static inline size_t lv_strlcpy(char *d, const char *s, size_t n)
{
    size_t len = strlen(s);
    if (n) {
        size_t c = len < n - 1 ? len : n - 1;
        memcpy(d, s, c);
        d[c] = '\0';
    }
    return len;
}

#endif // _HOST_LVGL_H_
