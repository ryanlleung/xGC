#include "lvgl.h"
#include "tick.h"

uint64_t tick_ms(void)
{
    static uint32_t last;
    static uint64_t ms;
    uint32_t now = lv_tick_get();
    ms += (uint32_t)(now - last);
    last = now;
    return ms;
}
