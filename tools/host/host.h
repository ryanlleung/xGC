#ifndef _HOST_H_
#define _HOST_H_

/*
 * What the PC tests in tools/ put under the firmware's application files in
 * place of the board: a clock, a serial flash held in RAM and the event log.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// The clock, ms: lv_tick_get and tick_ms read it; the test moves it on.
extern uint32_t host_ms;

// The serial flash: 8 MB, erased to 0xFF; a write only clears bits.
#define HOST_FLASH_SIZE (8u << 20)
extern uint8_t host_flash[HOST_FLASH_SIZE];
void host_flash_blank(void);

// The events since host_events_clear, as "TAG text" lines. host_event
// is true if one holds the words; host_verbose prints each as it is added.
extern int host_verbose;
void host_events_clear(void);
bool host_event(const char *words);
int host_event_count(void);

// The checks: each counts, a failed one prints its line. host_result prints
// the count and returns the exit code.
extern int host_checks, host_fails;
#define CHECK(c) do { host_checks++; if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); host_fails++; } } while (0)
int host_result(const char *name);

#endif // _HOST_H_
