#include "spi1.h"
#include "io.h"
#include "dio.h"

// Registers (MAX14906).
#define R_SETOUT     0x0   // bits 3:0 HighO (outputs on), bits 7:4 SetDi (1: the channel is an input)
#define R_DOILEVEL   0x2
#define R_INTERRUPT  0x3   // bit 7 COM_ERR, bit 6 SUPPLY_ERR, the others per fault type
#define R_OVRLDCHF   0x4   // bits 3:0 overload, bits 7:4 current limit, per channel
#define R_SHTVDDCHF  0x6   // bits 3:0 short to VDD, per channel
#define R_GLOBALERR  0x7   // bit 7 watchdog, bit 5 thermal, bit 4 VDD under-voltage, bit 2 VDD low
#define R_CONFIG2    0xB   // bits 7:6 WD_TO (2: 600 ms)
#define R_CONFIGDO   0xD   // two bits a channel, 00: high-side (an input needs it too)
#define R_MASK       0xF

#define SETOUT_INPUTS 0xE0     // channels 2 to 4 inputs, channel 1 an output
#define CONFIG2_WD    0x80     // SPI watchdog 600 ms, cleared by any SPI frame
#define PROBE         0xA5     // neither all 0 nor all 1

static bool crc_on;
static uint8_t last_rx[3];      // the reply to the last frame
static uint8_t probe_rx[2][3];  // the replies to the probe's read: [0] two-byte frames, [1] with the CRC

// CRC-5 (polynomial 0x15, start 0x1F) over byte 0 from bit `top` down, byte
// 1, then the top three bits of byte 2. A frame sent covers all of byte 0
// and sends those three bits as 0; a reply is checked over bits 5 to 0 of
// its byte 0 (no-OS max149x6_crc, mikroSDK digiio_calculate_crc_5).
static uint8_t crc5(uint8_t b0, uint8_t b1, uint8_t b2, int top)
{
    uint8_t c = 0x1F;
    uint32_t bits = ((uint32_t)b0 << 11) | ((uint32_t)b1 << 3) | (b2 >> 5);   // 19 bits
    for (int i = top + 11; i >= 0; i--) {
        uint8_t d = (bits >> i) & 1, r = (c >> 4) & 1;
        c = (uint8_t)((c << 1) & 0x1F);
        if (d ^ r)
            c ^= 0x15;
    }
    return c;
}

static bool xfer(uint8_t reg, bool write, uint8_t v, uint8_t *out)
{
    uint8_t tx[3];
    tx[0] = (uint8_t)((reg & 0xF) << 1 | (write ? 1 : 0));
    tx[1] = v;
    tx[2] = crc5(tx[0], tx[1], 0, 7);
    last_rx[0] = last_rx[1] = last_rx[2] = 0;
    spi1_xfer(SPI1_DIO, tx, last_rx, crc_on ? 3 : 2);
    if (crc_on && crc5(last_rx[0], last_rx[1], last_rx[2], 5) != (last_rx[2] & 0x1F))
        return false;
    if (out)
        *out = last_rx[1];
    return true;
}

static bool wr(uint8_t reg, uint8_t v) { return xfer(reg, true, v, 0); }
static bool rd(uint8_t reg, uint8_t *v) { return xfer(reg, false, 0, v); }

// The pilot off first, then MASK written and read back.
static bool probe(bool crc)
{
    uint8_t v = 0;
    crc_on = crc;
    wr(R_SETOUT, SETOUT_INPUTS);
    wr(R_MASK, PROBE);
    bool ok = rd(R_MASK, &v) && v == PROBE;
    for (int i = 0; i < 3; i++)
        probe_rx[crc ? 1 : 0][i] = last_rx[i];
    return ok;
}

bool dio_crc(void) { return crc_on; }

void dio_probe_raw(uint8_t plain[2], uint8_t crc[3])
{
    plain[0] = probe_rx[0][0];
    plain[1] = probe_rx[0][1];
    for (int i = 0; i < 3; i++)
        crc[i] = probe_rx[1][i];
}

void dio_off(void)
{
    const bool was = crc_on;
    crc_on = false;
    wr(R_SETOUT, SETOUT_INPUTS);
    crc_on = true;
    wr(R_SETOUT, SETOUT_INPUTS);
    crc_on = was;
}

bool dio_init(void)
{
    uint8_t v;
    // The Click's CRCEN jumper is fitted to CRC as supplied: that form first.
    if (!probe(true) && !probe(false))
        return false;
    spi1_dio_synch();
    // Each setting written and read back. The chip runs from the field
    // supply and keeps its registers through a reset of the board, so
    // every one is written, not left at its power-up value.
    bool ok = wr(R_MASK, 0x00) &&
              wr(R_CONFIGDO, 0x00) && rd(R_CONFIGDO, &v) && v == 0x00 &&
              wr(R_CONFIG2, CONFIG2_WD) && rd(R_CONFIG2, &v) && v == CONFIG2_WD &&
              wr(R_SETOUT, SETOUT_INPUTS) && rd(R_SETOUT, &v) && v == SETOUT_INPUTS;
    // The power-up flags read and so cleared.
    rd(R_INTERRUPT, &v);
    rd(R_OVRLDCHF, &v);
    rd(R_SHTVDDCHF, &v);
    rd(R_GLOBALERR, &v);
    return ok;
}

bool dio_set(bool pilot)
{
    uint8_t want = (uint8_t)(SETOUT_INPUTS | (pilot ? 1 : 0)), v;
    return wr(R_SETOUT, want) && rd(R_SETOUT, &v) && v == want;
}

bool dio_read(uint8_t *levels, uint8_t *faults)
{
    uint8_t lv, irq, ov = 0, sh = 0, ge = 0;
    if (!rd(R_DOILEVEL, &lv) || !rd(R_INTERRUPT, &irq))
        return false;
    if (irq && !(rd(R_OVRLDCHF, &ov) && rd(R_SHTVDDCHF, &sh) && rd(R_GLOBALERR, &ge)))
        return false;
    uint8_t f = 0;
    if (ov & 0x11) f |= IO_DIO_OVERLOAD;     // channel 1 overload or current limit
    if (sh & 0x01) f |= IO_DIO_SHORT_VDD;
    if (ge & 0x14) f |= IO_DIO_SUPPLY;       // VDD under-voltage or low
    if (ge & 0x20) f |= IO_DIO_THERMAL;
    if (ge & 0x80) f |= IO_DIO_WATCHDOG;
    *levels = lv & 0x0F;
    *faults = f;
    return true;
}

bool dio_settings_ok(void)
{
    uint8_t wd, mode;
    return rd(R_CONFIG2, &wd) && wd == CONFIG2_WD && rd(R_CONFIGDO, &mode) && mode == 0x00;
}

bool dio_reg_read(uint8_t reg, uint8_t *v) { return rd(reg, v); }
bool dio_reg_write(uint8_t reg, uint8_t v) { return wr(reg, v); }
