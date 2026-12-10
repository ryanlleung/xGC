#ifndef _TICK_H_
#define _TICK_H_

#include <stdint.h>

/**
 * @brief Milliseconds since power-up in 64 bits. lv_tick_get wraps after
 * 49.7 days; the steps of the tick are added up here, so an event or a
 * fault older than that keeps its true age. The main loop
 * calls it every pass, so no wrap is missed.
 */
uint64_t tick_ms(void);

#endif // _TICK_H_
