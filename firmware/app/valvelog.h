#ifndef _VALVELOG_H_
#define _VALVELOG_H_

#include <stdint.h>

/**
 * @brief How long the pump valve's last shut [0] and open [1] took, ms (-1
 * none yet), kept in the serial flash (extflash.h) over a restart: a log in
 * the two 4 KB sectors at 0x7E6000 and 0x7E7000 (lib_config.h has the map).
 */

// Reads the newest saved times into took_ms[], -1 for none.
void valvelog_init(int32_t took_ms[2]);

// Saves the times after a timed move. A failed save is logged once, as an
// event, and the next move tries again.
void valvelog_save(const int32_t took_ms[2]);

#endif // _VALVELOG_H_
