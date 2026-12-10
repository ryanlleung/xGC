#ifndef _DIO_H_
#define _DIO_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief DIGI I/O Click (MAX14906) in SPI1_DIO_BUS (spi1.h), over spi1.c.
 * Channel 1 is the pump valve pilot (a high-side output), channels 2 to 4
 * are inputs (SetDi with the high-side mode).
 *
 * Frames of two bytes, or three with the CRC-5 when the chip's CRC pin is
 * strapped on (found at start-up: dio_init tries both). Byte 0 is the chip
 * address (bits 7:6, 0 here), the register (bits 4:1) and write (bit 0);
 * byte 1 the value. A read answers in the same frame. From the ADI no-OS
 * MAX14906 driver (the datasheet's register map).
 *
 * The Click's EN pin (mikroBUS RST) stays high (spi1.c): the Click passes
 * the socket's CS to the MAX14906 only while EN is high. SYNCH is driven
 * high once the chip answers. The outputs are turned off by SetOUT.
 *
 * The MAX14906 SPI watchdog is set to 600 ms: if the controller stops
 * writing, the chip turns its outputs off by itself and flags it.
 */
// Channel 1 written off, the CRC mode found, SYNCH driven high, every
// channel high-side, the watchdog set, channel 1 an output (off), 2 to 4
// inputs, each read back. False if the chip does not answer or a setting
// does not read back.
bool dio_init(void);
// Channel 1 written off in both frame forms, no reply needed: for a chip
// that has stopped answering.
void dio_off(void);
bool dio_crc(void);   // the chip wants the CRC byte (as found by dio_init)
// The bytes that came back when dio_init last read its test value (0xA5 in
// MASK, so a good reply's second byte is A5), in two-byte frames and in
// frames with the CRC.
void dio_probe_raw(uint8_t plain[2], uint8_t crc[3]);
// Writes channel 1 and reads back: false if the chip did not answer or
// the value read back differs.
bool dio_set(bool pilot);
// The input levels (bit n for channel n + 1) and the pilot channel's
// faults (IO_DIO_ bits, io.h), read and cleared. False if not answering.
bool dio_read(uint8_t *levels, uint8_t *faults);
// The watchdog and channel modes still as dio_init wrote them. The chip
// runs from the field supply, and a dip in it returns them to their
// power-up values (watchdog off); SetOUT, written on every poll, would not
// show it.
bool dio_settings_ok(void);

// Raw register access (0 to 15): false if the reply's CRC is wrong. For
// checking the chip by hand: nothing in the firmware calls them.
bool dio_reg_read(uint8_t reg, uint8_t *v);
bool dio_reg_write(uint8_t reg, uint8_t v);

#endif // _DIO_H_
