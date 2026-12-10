#include "spi1.h"
#include "adswio.h"

// Registers (AD74412R).
#define R_NOP            0x00
#define R_CH_FUNC(ch)    (0x01 + (ch))
#define R_DAC_CODE(ch)   (0x16 + (ch))
#define R_DAC_ACTIVE(ch) (0x1E + (ch))
#define R_ADC_CONV_CTRL  0x23
#define R_ADC_RESULT(ch) (0x26 + (ch))
#define R_ALERT_STATUS   0x2E
#define R_LIVE_STATUS    0x2F   // bit 13 ADC_BUSY
#define R_READ_SELECT    0x41
#define R_CMD_KEY        0x44
#define R_SCRATCH        0x45

#define CH_A 0
#define CH_B 1
#define CH_C 2
#define CH_D 3
// The channels as wired (J1: 1 A, 3 B, 5 C, 7 D): A the FV-1 helium valve
// command out, B PT-1, C PT-2 (the PCR 280 on the rear DIN socket), D PT-3
// (the PCR 280 through the OmniControl).
#define CH_VALVE  CH_A
#define CH_PUMP   CH_B
#define CH_DIRECT CH_C
#define CH_OMNI   CH_D

#define FUNC_VOUT      1
#define FUNC_VIN       3
#define KEY_LDAC       0x953A
#define CONV_CONT      (2u << 8)   // ADC_CONV_CTRL CONV_SEQ: continuous
#define CONV_IDLE      0
#define LIVE_ADC_BUSY  0x2000
#define SCRATCH_WORD   0xA55A      // neither all 0 nor all 1: a missing chip cannot read it back
#define DAC_FULL       8191        // 13 bits over 0 to 11 V

static uint8_t crc8(const uint8_t *d, int n)
{
    uint8_t c = 0;
    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++)
            c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
    }
    return c;
}

static void frame(uint8_t reg, uint16_t v, uint8_t *rx)
{
    uint8_t tx[4] = { reg, (uint8_t)(v >> 8), (uint8_t)v, 0 };
    tx[3] = crc8(tx, 3);
    spi1_xfer(SPI1_AIO, tx, rx, 4);
}

static void wr(uint8_t reg, uint16_t v)
{
    frame(reg, v, 0);
}

/* A frame now and then arrives garbled (the chip flags SPI_CRC_ERR or
 * SCLK_CNT_ERR and drops it, or its reply fails the CRC here), so each read
 * and each checked write is tried up to TRIES times. retries counts the
 * extra tries (adswio_retries). */
#define TRIES 3
static uint32_t retries;
// The chip answers a read with the register's address in the first byte
// (its low 7 bits; the top bit is fixed):
// found at start-up, then every reply is checked for it, so a dropped
// READ_SELECT (the reply would be the last register read) or a silent chip
// (all zeros, which pass the CRC) is caught.
static bool addr_echo;
// The sample space gauge's channel: C (PT-2, adswio_pt1_d), or D (PT-3).
static bool p1_d;

void adswio_pt1_d(bool d) { p1_d = d; }
static int p1_ch(void) { return p1_d ? CH_DIRECT : CH_OMNI; }

static bool rd_raw(uint8_t reg, uint16_t *v, uint8_t *b0)
{
    uint8_t rx[4];
    wr(R_READ_SELECT, reg);
    frame(R_NOP, 0, rx);
    if (crc8(rx, 3) != rx[3])
        return false;
    *b0 = rx[0];
    *v = (uint16_t)(rx[1] << 8 | rx[2]);
    return true;
}

static bool rd(uint8_t reg, uint16_t *v)
{
    for (int i = 0; i < TRIES; i++) {
        uint8_t b0;
        if (rd_raw(reg, v, &b0) && (!addr_echo || (b0 & 0x7F) == reg))
            return true;
        retries++;
    }
    return false;
}

// A write, read back under mask.
static bool wr_check(uint8_t reg, uint16_t v, uint16_t mask)
{
    for (int i = 0; i < TRIES; i++) {
        uint16_t r;
        wr(reg, v);
        if (rd(reg, &r) && (r & mask) == (v & mask))
            return true;
        retries++;
    }
    return false;
}

static bool func(int ch, uint16_t f)
{
    for (int i = 0; i < TRIES; i++) {
        uint16_t v;
        wr(R_CH_FUNC(ch), f);
        spi1_delay_us(200);   // a function change takes up to 170 us
        if (rd(R_CH_FUNC(ch), &v) && (v & 0xF) == f)
            return true;
        retries++;
    }
    return false;
}

bool adswio_init(void)
{
    uint16_t v;
    uint8_t b0 = 0;
    addr_echo = false;
    spi1_aio_reset(true);
    spi1_delay_us(100);   // 50 us at least
    spi1_aio_reset(false);
    spi1_delay_us(10000); // start-up after a reset
    wr(R_ALERT_STATUS, 0xFFFF);   // RESET_OCCURRED and the rest cleared
    if (!wr_check(R_SCRATCH, SCRATCH_WORD, 0xFFFF))
        return false;
    for (int i = 0; i < TRIES && !addr_echo; i++)
        addr_echo = rd_raw(R_SCRATCH, &v, &b0) && v == SCRATCH_WORD && (b0 & 0x7F) == R_SCRATCH;
    // The valve channel to a voltage output at 0 V: the dac first, loaded,
    // then the function (ADI's order for a function change).
    bool ok = wr_check(R_DAC_CODE(CH_VALVE), 0, 0x1FFF);
    wr(R_CMD_KEY, KEY_LDAC);
    spi1_delay_us(150);
    ok = ok && func(CH_VALVE, FUNC_VOUT) && func(CH_PUMP, FUNC_VIN) && func(CH_DIRECT, FUNC_VIN) &&
         func(CH_OMNI, FUNC_VIN);
    wr(R_ADC_CONV_CTRL, CONV_IDLE);
    // Two channels, PT-1's and the sample space gauge's, so each is read as
    // often as with no others.
    // Checked, but not failed on: the conversions show in the readings.
    (void)wr_check(R_ADC_CONV_CTRL, CONV_CONT | (1u << p1_ch()) | (1u << CH_PUMP), 0x0FFF);
    return ok;
}

static int32_t mv_of(uint16_t raw)
{
    return (int32_t)(((uint32_t)raw * 10000u + 32767u) / 65535u);
}

bool adswio_read(int32_t *p1_mv, int32_t *b_mv, uint16_t *alert, bool *converting)
{
    uint16_t a, b, al, live, s;
    if (!rd(R_ADC_RESULT(p1_ch()), &a) || !rd(R_ADC_RESULT(CH_PUMP), &b) || !rd(R_ALERT_STATUS, &al) ||
        !rd(R_LIVE_STATUS, &live) || !rd(R_SCRATCH, &s) || s != SCRATCH_WORD)
        return false;
    if (al)
        wr(R_ALERT_STATUS, al);   // write 1 to clear
    *p1_mv = mv_of(a);
    *b_mv = mv_of(b);
    *alert = al;
    *converting = (live & LIVE_ADC_BUSY) != 0;
    return true;
}

bool adswio_set_valve(int32_t mv)
{
    if (mv < 0) mv = 0;
    if (mv > 10000) mv = 10000;
    uint16_t dac = (uint16_t)(((uint32_t)mv * DAC_FULL + 5500u) / 11000u);
    for (int i = 0; i < TRIES; i++) {
        uint16_t v;
        wr(R_DAC_CODE(CH_VALVE), dac);
        wr(R_CMD_KEY, KEY_LDAC);
        if (rd(R_DAC_ACTIVE(CH_VALVE), &v) && (v & 0x1FFF) == dac)
            return true;
        retries++;
    }
    return false;
}

bool adswio_reg_read(uint8_t reg, uint16_t *v) { return rd(reg, v); }
void adswio_reg_write(uint8_t reg, uint16_t v) { wr(reg, v); }
bool adswio_reg_write_check(uint8_t reg, uint16_t v) { return wr_check(reg, v, 0xFFFF); }
uint32_t adswio_retries(void) { return retries; }
void adswio_retries_clear(void) { retries = 0; }
bool adswio_addr_echo(void) { return addr_echo; }

void adswio_link_test(int n, adswio_link_t *r)
{
    static const uint16_t pat[4] = { 0xA55A, 0x5AA5, 0xFF00, 0x00FF };
    r->n = r->bad = r->dropped = r->garbled = r->alert = 0;
    wr(R_ALERT_STATUS, 0xFFFF);
    wr(R_ALERT_STATUS, 0xFFFF);
    for (int i = 0; i < n; i++) {
        uint16_t p = pat[i & 3], v = 0, f = 0;
        uint8_t b0 = 0, b1 = 0;
        bool bad = false;
        // Five frames, none retried: the pattern written, read back, then
        // another register read, so a dropped READ_SELECT shows as the
        // wrong address in the reply.
        wr(R_SCRATCH, p);
        if (!rd_raw(R_SCRATCH, &v, &b0)) { r->garbled++; bad = true; }
        else if ((addr_echo && (b0 & 0x7F) != R_SCRATCH) || v != p) { r->dropped++; bad = true; }
        if (!rd_raw(R_CH_FUNC(CH_A), &f, &b1)) { r->garbled++; bad = true; }
        else if (addr_echo && (b1 & 0x7F) != R_CH_FUNC(CH_A)) { r->dropped++; bad = true; }
        r->n++;
        if (bad)
            r->bad++;
        if (i == 49 && r->bad == 50)
            break;   // nothing gets through at all: no need to go on
    }
    uint16_t al = 0;
    if (rd(R_ALERT_STATUS, &al))
        r->alert = al;
    wr(R_ALERT_STATUS, 0xFFFF);
    (void)wr_check(R_SCRATCH, SCRATCH_WORD, 0xFFFF);
}
