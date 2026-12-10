#ifndef _RS485_H_
#define _RS485_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief The RS485 8 Click (TI THVD1426) in mikroBUS 2, for the RPT 200 AR
 * gauge (rpt200.h): USART2 at 9600 baud 8N1, TX PD5 and RX PA3 (AF7, the
 * UART lines mikroBUS 1 and 2 share, so mikroBUS 1 holds no UART Click),
 * EN on RST (PC3).
 *
 * EN high turns the transceiver on; EN low (rs485_on(false), from io_init
 * until the sample space gauge is the RPT 200 AR) keeps it off the RS-485 pair and
 * off the RX line. The THVD1426 turns its driver on by itself while a byte
 * goes out (auto direction), so no pin switches the direction.
 *
 * DMA1 moves the bytes, so nothing waits on the line: stream 5 channel 4
 * receives into a ring, stream 6 channel 4 sends from a buffer. The baud
 * rate is worked out from the clock registers and checked before each
 * send, as SYSCLK changes from 168 to 150 MHz when the Ethernet starts.
 *
 * rs485.c on the board; simulator/wasm/sim_io.c in the simulator, with an
 * RPT 200 AR on the pair.
 */
#define RS485_BUS  "mikroBUS 2"
#define RS485_MAX  32   // the longest frame sent

void rs485_on(bool on);
// Sends n bytes; false while the last send is still going out, n is 0 or
// over RS485_MAX, or the Click is off.
bool rs485_send(const char *s, uint16_t n);
// The bytes received since the last call, up to max.
uint16_t rs485_read(char *buf, uint16_t max);

#endif // _RS485_H_
