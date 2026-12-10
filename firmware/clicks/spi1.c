#include "mcu.h"
#include "xgc_config.h"
#include "delays.h"
#include "spi1.h"

/* Pins (mikroBUS 3 and 4 on the Mikromedia 4 shield). Registers are
 * written directly: the mikroSDK SPI driver would claim
 * the SPI1 peripheral for one socket only. This file stays at -O0
 * (CMakeLists.txt), so the bit delays do not change with the optimiser.
 * XGC_CLICKS_SWAPPED (xgc_config.h) 1 puts the AD-SWIO in mikroBUS 4 and
 * the DIGI I/O in mikroBUS 3, for a test of either socket. */
#define SCK_PIN   5    // PA5
#define MISO_PIN  6    // PA6
#define MOSI_PIN  5    // PB5
#if !XGC_CLICKS_SWAPPED
#define AIO_CS    8                // PF8,  mikroBUS 3 CS
#define AIO_RST   GPIOG, 4         // PG4,  mikroBUS 3 RST
#define AIO_ALERT GPIOB, 3         // PB3,  mikroBUS 3 PWM (JTDO after reset: set as an input here)
#define AIO_RDY   GPIOG, 2         // PG2,  mikroBUS 3 INT (ADC_RDY)
#define DIO_CS    9                // PF9,  mikroBUS 4 CS
#define DIO_EN    GPIOC, 13        // PC13, mikroBUS 4 RST (weak pin: logic only; held high)
#define DIO_SYNCH GPIOB, 4         // PB4,  mikroBUS 4 PWM (NJTRST after reset: an input, then an output once the Click answers)
#define DIO_READY GPIOC, 0         // PC0,  mikroBUS 4 AN
#define DIO_FAULT GPIOG, 3         // PG3,  mikroBUS 4 INT
#else
#define AIO_CS    9                // PF9,  mikroBUS 4 CS
#define AIO_RST   GPIOC, 13        // PC13, mikroBUS 4 RST (weak pin: logic only)
#define AIO_ALERT GPIOB, 4         // PB4,  mikroBUS 4 PWM (NJTRST after reset: set as an input here)
#define AIO_RDY   GPIOG, 3         // PG3,  mikroBUS 4 INT (ADC_RDY)
#define DIO_CS    8                // PF8,  mikroBUS 3 CS
#define DIO_EN    GPIOG, 4         // PG4,  mikroBUS 3 RST (held high)
#define DIO_SYNCH GPIOB, 3         // PB3,  mikroBUS 3 PWM (JTDO after reset: an input, then an output once the Click answers)
#define DIO_READY GPIOB, 1         // PB1,  mikroBUS 3 AN
#define DIO_FAULT GPIOG, 2         // PG2,  mikroBUS 3 INT
#endif

// Output speed of every pin driven here (OSPEEDR: 0 low, 1 medium, 2 high,
// 3 very high) and the count of the delay loop, three delays a bit.
static int speed = SPI1_SPEED_DEFAULT;
static volatile int delay_loops = SPI1_DELAY_DEFAULT;

static void out_pin(GPIO_TypeDef *g, int pin, bool high)
{
    g->BSRR = high ? (1UL << pin) : (1UL << (pin + 16));
    g->OTYPER &= ~(1UL << pin);
    g->OSPEEDR = (g->OSPEEDR & ~(3UL << (2 * pin))) | ((uint32_t)speed << (2 * pin));
    g->PUPDR &= ~(3UL << (2 * pin));
    g->MODER = (g->MODER & ~(3UL << (2 * pin))) | (1UL << (2 * pin));
}

static void in_pin(GPIO_TypeDef *g, int pin, uint32_t pupd)
{
    g->MODER &= ~(3UL << (2 * pin));
    g->PUPDR = (g->PUPDR & ~(3UL << (2 * pin))) | (pupd << (2 * pin));
}

static inline void set(GPIO_TypeDef *g, int pin, bool high)
{
    g->BSRR = high ? (1UL << pin) : (1UL << (pin + 16));
}

static void bit_delay(void)
{
    for (volatile int i = 0; i < delay_loops; i++);
}

void spi1_delay_us(uint32_t us)
{
    Delay_us(us);
}

void spi1_init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN | RCC_AHB1ENR_GPIOCEN |
                    RCC_AHB1ENR_GPIOFEN | RCC_AHB1ENR_GPIOGEN;
    // EN high and kept high: the DIGI I/O Click joins the socket's CS to the
    // MAX14906 through a switch that EN works (low gives CS to the Click's
    // ID memory and leaves the chip's CS undriven). The chip powers up with
    // its outputs off, and dio.c writes them off before anything else.
    out_pin(DIO_EN, true);
    out_pin(GPIOF, AIO_CS, true);
    out_pin(GPIOF, DIO_CS, true);
    out_pin(AIO_RST, true);
    // SYNCH: an input with the pull-up until the DIGI I/O answers
    // (spi1_dio_synch), then driven high. The same pin is the AD-SWIO's
    // open-drain ALERT when the two Clicks sit in each other's sockets, and
    // a driven pin would fight it.
    in_pin(DIO_SYNCH, 1);
    out_pin(GPIOA, SCK_PIN, false);
    out_pin(GPIOB, MOSI_PIN, false);
    in_pin(GPIOA, MISO_PIN, 2);        // pull-down: a missing Click reads 0x00
    in_pin(DIO_READY, 0);              // 10k pull-down on the Click
    in_pin(DIO_FAULT, 1);              // open drain, 10k pull-up on the Click
    // The AD-SWIO's ALERT and ADC_RDY: open drain with 10k pull-ups on the
    // Click, not read. Plain inputs, so no debug function drives them.
    in_pin(AIO_ALERT, 1);
    in_pin(AIO_RDY, 1);
}

static void pin_speed(GPIO_TypeDef *g, int pin)
{
    g->OSPEEDR = (g->OSPEEDR & ~(3UL << (2 * pin))) | ((uint32_t)speed << (2 * pin));
}

void spi1_set_speed(int s)
{
    speed = s < 0 ? 0 : s > 3 ? 3 : s;
    pin_speed(GPIOA, SCK_PIN);
    pin_speed(GPIOB, MOSI_PIN);
    pin_speed(GPIOF, AIO_CS);
    pin_speed(GPIOF, DIO_CS);
}

int spi1_speed(void) { return speed; }

void spi1_set_delay(int loops) { delay_loops = loops < 1 ? 1 : loops; }

void spi1_aio_reset(bool low) { set(AIO_RST, !low); }

void spi1_dio_synch(void) { out_pin(DIO_SYNCH, true); }   // high: SetOUT writes act at once

static bool level(GPIO_TypeDef *g, int pin) { return (g->IDR >> pin) & 1; }
bool spi1_dio_ready(void) { return level(DIO_READY); }
bool spi1_dio_fault(void) { return level(DIO_FAULT); }

void spi1_xfer(spi1_dev_t dev, const uint8_t *tx, uint8_t *rx, int n)
{
    // Mode 2 for the AD74412R (clock idles high), mode 0 for the MAX14906.
    // Both chips take MOSI on the leading edge and put out their next bit
    // after the trailing edge. A bit is three delays, so no two lines move
    // together: MOSI is set and settles, MISO is read just before the
    // leading edge (the chip's bit has had a whole delay to settle), then
    // the leading edge, a delay, the trailing edge and a delay for the
    // chip's output before MOSI moves again.
    const bool cpol = dev == SPI1_AIO;
    GPIO_TypeDef *cs_port = GPIOF;
    const int cs = dev == SPI1_AIO ? AIO_CS : DIO_CS;
    set(GPIOA, SCK_PIN, cpol);
    bit_delay();
    set(cs_port, cs, false);
    bit_delay();
    for (int i = 0; i < n; i++) {
        uint8_t o = tx ? tx[i] : 0, in = 0;
        for (int b = 7; b >= 0; b--) {
            set(GPIOB, MOSI_PIN, (o >> b) & 1);
            bit_delay();
            in = (uint8_t)(in << 1 | ((GPIOA->IDR >> MISO_PIN) & 1));
            set(GPIOA, SCK_PIN, !cpol);   // leading edge: the chip takes the bit
            bit_delay();
            set(GPIOA, SCK_PIN, cpol);    // trailing edge: the chip puts out its next bit
            bit_delay();
        }
        if (rx)
            rx[i] = in;
    }
    set(cs_port, cs, true);
    bit_delay();
}
