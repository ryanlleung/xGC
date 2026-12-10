#ifndef _ADSWIO_H_
#define _ADSWIO_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief AD-SWIO Click (MIKROE-4081, AD74412R) in SPI1_AIO_BUS (spi1.h),
 * over spi1.c.
 *
 * Frames of four bytes: register, value high, value low, CRC-8 (polynomial
 * 0x07, start 0, over the first three). A read writes READ_SELECT with the
 * register, then a NOP frame brings the value back with its own CRC. From
 * the ADI no-OS, Linux and Zephyr AD74412R/AD74413R drivers (the
 * datasheet's register map).
 *
 * The AD74412R has no communication timeout: if the controller stops,
 * channel A (the valve command) keeps its last voltage until the STM32
 * watchdog restarts the controller (about 3 to 4 s), whose first act is to
 * reset this chip.
 */
#define ADSWIO_ALERT_RESET   0x8000   // ALERT_STATUS RESET_OCCURRED: the chip restarted
#define ADSWIO_ALERT_CRC     0x2000   // SPI_CRC_ERR: a frame it received was bad
#define ADSWIO_ALERT_SCLK    0x1000   // SPI_SCLK_CNT_ERR: a frame it received had the wrong clock count
#define ADSWIO_ALERT_LINK    (ADSWIO_ALERT_CRC | ADSWIO_ALERT_SCLK)   // a garbled frame, tried again

// Hardware reset, then channel A voltage out at 0 V (FV-1), B, C and D
// voltage in (PT-1, PT-2, PT-3), the ADC converting two of them continuously
// (20 samples/s, 50/60 Hz rejection): B and the sample space gauge's
// channel, D or C (adswio_pt1_d). False if the chip does not answer or a channel function
// does not read back.
bool adswio_init(void);
// The sample space gauge on channel C (true, PT-2, the PCR 280 direct) or D
// (false, PT-3 through the OmniControl, the default): the channel converted
// and read from the next adswio_init on.
void adswio_pt1_d(bool d);
// ADC D (or C, adswio_pt1_d) and B in mV (0 to 10 V range), the alerts
// (cleared after), and whether the ADC is converting (LIVE_STATUS ADC_BUSY:
// always set while the conversions run continuously; clear, the results are
// old). False when a read fails 3 times or the scratch word does not read
// back.
bool adswio_read(int32_t *p1_mv, int32_t *b_mv, uint16_t *alert, bool *converting);
// Channel A, the FV-1 command: 0 to 10000 mV. False if DAC_ACTIVE does not
// read back.
bool adswio_set_valve(int32_t mv);

// Raw register access: a read is false after 3 tries with a CRC error (or
// the wrong address) in the reply; a checked write is false if it does not
// read back after 3 tries. For checking the chip by hand: nothing in
// the firmware calls them.
bool adswio_reg_read(uint8_t reg, uint16_t *v);
void adswio_reg_write(uint8_t reg, uint16_t v);
bool adswio_reg_write_check(uint8_t reg, uint16_t v);
// Extra tries since the last clear (every read and checked write is tried up
// to 3 times), and whether the chip echoes the address in its replies.
uint32_t adswio_retries(void);
void adswio_retries_clear(void);
bool adswio_addr_echo(void);

// Link test: n times a pattern written to
// SCRATCH, read back, and another register read (five frames, no retries).
// bad: tests with any failure. dropped: a frame the chip did not take (the
// pattern or the address in the reply is the last one's). garbled: a reply
// whose CRC is wrong. alert: ALERT_STATUS after the run (cleared before it).
typedef struct {
    uint16_t n, bad, dropped, garbled, alert;
} adswio_link_t;
void adswio_link_test(int n, adswio_link_t *r);

#endif // _ADSWIO_H_
