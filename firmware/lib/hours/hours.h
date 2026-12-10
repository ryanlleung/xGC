#ifndef _HOURS_H_
#define _HOURS_H_

#include <stdint.h>

#include <stdbool.h>

/**
 * @brief Run time: the time the controller has been powered, over its
 * whole life, kept in the serial flash (extflash.h) in the two 4 KB sectors
 * from LIB_HOURS_ADDR (lib_config.h). It counts from power-up to power-off.
 * Nothing in the library clears it.
 *
 * Saved every HOURS_SAVE_MIN minutes, and at once when the controller
 * says it is off (hours_task): a power cut loses at most HOURS_SAVE_MIN
 * minutes. Whole minutes in 32 bits: 71,582,788 h at most.
 */
#define HOURS_SAVE_MIN 10

void hours_init(void);

// Every main-loop pass. off: the controller is off after its shut down,
// so the supply may be switched off any moment; the minutes are saved as
// off turns true.
void hours_task(bool off);

// Whole minutes run, the saved total plus this power-up.
uint32_t hours_minutes(void);

#endif // _HOURS_H_
