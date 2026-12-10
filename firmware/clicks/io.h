#ifndef _IO_H_
#define _IO_H_

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief The two Click boards, as one set of readings and two outputs.
 *
 *   AD-SWIO Click (AD74412R) in SPI1_AIO_BUS (spi1.h):
 *     channel A  voltage out 0 to 10 V, FV-1 helium valve (Bürkert 8605)
 *     channel B  voltage in, PT-1 pump line gauge (PCR 280)
 *     channel C  voltage in, PT-2 sample space gauge, a PCR 280 on the rear DIN socket (io_pt1_d)
 *     channel D  voltage in, PT-3 sample space gauge through the OmniControl (J1)
 *   DIGI I/O Click (MAX14906) in SPI1_DIO_BUS:
 *     channel 1  output, XV-1 pump valve pilot (switched 24 V)
 *     channel 2  input,  ZSC-1 pump valve shut reed
 *     channel 3  input,  ZSO-1 pump valve open reed
 *     channel 4  input,  PSL-1 helium supply switch (closed: supply OK)
 *   RS485 8 Click (THVD1426) in RS485_BUS, with the sample space gauge
 *   PT-4 (io_pt1_rpt): the RPT 200 AR on RS-485 (rpt200.h) in place of channel D.
 *   The AD-SWIO converts B and one of C and D: C with the sample space
 *   gauge PT-2 (the PCR 280 direct), else D.
 *
 * io.c on the board (spi1.c, adswio.c, dio.c, rs485.c); simulator/wasm/
 * sim_io.c in the simulator, over its gas model. Only outputs.c calls
 * io_out.
 */
typedef enum { IO_PT1, IO_PT2 } io_gauge_t;

// DIGI I/O output faults on the pilot channel (dio_fault bits).
#define IO_DIO_OVERLOAD  0x01   // overload or current limit
#define IO_DIO_SHORT_VDD 0x02   // output shorted to 24 V
#define IO_DIO_SUPPLY    0x04   // 24 V field supply low or missing
#define IO_DIO_THERMAL   0x08   // thermal shutdown
#define IO_DIO_WATCHDOG  0x10   // its SPI watchdog ran out (outputs went off)

typedef struct {
    bool started;           // the start-up wait is over: both Clicks (and an RPT 200) reading well, or 10 s gone (io.c)
    bool aio_ok, dio_ok;    // each Click answering
    int32_t mv[2];          // gauge inputs, mV, io_gauge_t order (the sample space gauge from channel C or D)
    bool psl;               // PSL-1 closed: helium supply pressure OK (false while !dio_ok)
    bool zso, zsc;          // XV-1 reeds closed: open, shut (false while !dio_ok)
    uint8_t dio_fault;      // IO_DIO_ bits, as last read
    uint16_t aio_alert;     // AD74412R ALERT_STATUS as last read, less the garbled frame bits (Diagnostics)
    bool pilot;             // XV-1 pilot as last written
    int16_t helium_pm;      // FV-1 command as last written, 0.1 %
    uint32_t reads;         // good input reads since start-up
    bool pt1_rpt;           // the sample space gauge is PT-4, the RPT 200 AR (io_pt1_rpt)
    bool pt1_d;             // the sample space gauge is PT-2, the PCR 280 on C (io_pt1_d)
    bool rpt_ok;            // a good RPT 200 reading (rpt200_ok)
    float rpt_mbar;         // its reading, mbar (1200 at most, rpt200.h)
    bool rpt_over;          // that reading over range (rpt200_over)
} io_state_t;

// First thing at start-up, before the screen: resets both Clicks and writes
// both outputs off.
void io_init(void);
// Every main loop pass: reads the inputs every 50 ms, rewrites the outputs.
// Its first reads are the start-up wait (started).
void io_poll(void);
const io_state_t *io_state(void);
// Writes both outputs now (outputs.c only). helium_pm 0 to 1000.
void io_out(bool pilot, int16_t helium_pm);
// The sample space gauge from the RPT 200 AR on RS-485 (the RS485 8 Click
// on), or from an AD-SWIO channel (the Click off, EN low). cfg.c calls it as the model is loaded
// or set.
void io_pt1_rpt(bool on);
// The sample space gauge from the PCR 280 on channel C (PT-2, the rear DIN
// socket), or from channel D (PT-3, the OmniControl). The AD-SWIO is set up
// again to convert the other channel (Idle only, so the helium valve output
// is 0 V either way). cfg.c calls it as the model
// is loaded or set.
void io_pt1_d(bool on);

#endif // _IO_H_
