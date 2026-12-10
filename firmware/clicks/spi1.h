#ifndef _SPI1_H_
#define _SPI1_H_

#include <stdbool.h>
#include <stdint.h>

#include "xgc_config.h"

/**
 * @brief The mikroBUS SPI lines (SCK PA5, MISO PA6, MOSI PB5), bit-banged,
 * shared by the two Clicks:
 *   SPI1_AIO  AD-SWIO Click in mikroBUS 3: CS PF8, RST PG4; ALERT (PWM, PB3)
 *             and ADC_RDY (INT, PG2) plain inputs, not used. SPI mode 2
 *             (clock idles high, data taken on the falling edge).
 *   SPI1_DIO  DIGI I/O Click in mikroBUS 4: CS PF9, EN PC13 (on RST), SYNCH PB4
 *             (on PWM, driven high once the Click answers). SPI mode 0.
 *             READY on AN (PC0) and FAULT on INT (PG3) are inputs.
 * XGC_CLICKS_SWAPPED 1 (xgc_config.h) swaps the two sockets' pins.
 * About 150 kHz (three delays a bit). adswio.c and dio.c are the only
 * users; a host test can supply these functions over a model of the two chips.
 */
typedef enum { SPI1_AIO, SPI1_DIO } spi1_dev_t;

// The sockets, for messages.
#if XGC_CLICKS_SWAPPED
#define SPI1_AIO_BUS "mikroBUS 4"
#define SPI1_DIO_BUS "mikroBUS 3"
#else
#define SPI1_AIO_BUS "mikroBUS 3"
#define SPI1_DIO_BUS "mikroBUS 4"
#endif

void spi1_init(void);
// One frame of n bytes, CS held low through it; rx may be NULL.
void spi1_xfer(spi1_dev_t dev, const uint8_t *tx, uint8_t *rx, int n);
void spi1_aio_reset(bool low);   // AD74412R RESET pin, active low
// The DIGI I/O Click's SYNCH pin driven high: dio_init calls it once the
// MAX14906 answers. Until then the pin is an input with the pull-up.
void spi1_dio_synch(void);
// The DIGI I/O Click's READY and FAULT pins as they stand (true: high).
// READY is low when the MAX14906 logic supply is up, FAULT low on a fault.
bool spi1_dio_ready(void);
bool spi1_dio_fault(void);
void spi1_delay_us(uint32_t us);

// Output speed of SCK, MOSI and the chip selects: the STM32's OSPEEDR, 0 low,
// 1 medium, 2 high, 3 very high. Faster edges ring more on the shield's
// unterminated lines; slower edges stay longer near the chip's threshold.
#define SPI1_SPEED_DEFAULT 1
void spi1_set_speed(int s);
int spi1_speed(void);
// The count of the delay loop, three delays a bit.
#define SPI1_DELAY_DEFAULT 20
void spi1_set_delay(int loops);

#endif // _SPI1_H_
