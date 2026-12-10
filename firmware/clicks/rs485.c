#include <string.h>

#include "mcu.h"
#include "rs485.h"

/* rs485.h has the pins and the plan. Registers are written directly, as
 * spi1.c, so the mikroSDK UART driver does not claim the peripheral. */
#define HSE_HZ  25000000UL   // the board's crystal (lib/net/eth_hw.c)
#define HSI_HZ  16000000UL
#define BAUD    9600UL
#define RX_N    128          // the receive ring: about 130 ms of bytes at 9600 baud
#define EN_PIN  3            // PC3, mikroBUS 2 RST
#define TX_PIN  5            // PD5, USART2 TX (AF7)
#define RX_PIN  3            // PA3, USART2 RX (AF7)

// The DMA1 flags of stream 5 (receive) and stream 6 (send), to clear.
#define RX_FLAGS (DMA_HIFCR_CFEIF5 | DMA_HIFCR_CDMEIF5 | DMA_HIFCR_CTEIF5 | DMA_HIFCR_CHTIF5 | DMA_HIFCR_CTCIF5)
#define TX_FLAGS (DMA_HIFCR_CFEIF6 | DMA_HIFCR_CDMEIF6 | DMA_HIFCR_CTEIF6 | DMA_HIFCR_CHTIF6 | DMA_HIFCR_CTCIF6)

static volatile char rx[RX_N];
static char tx[RS485_MAX];
static uint16_t rx_tail;
static bool on;

static void pin_af7(GPIO_TypeDef *g, int pin)
{
    g->OTYPER &= ~(1UL << pin);
    g->OSPEEDR = (g->OSPEEDR & ~(3UL << (2 * pin))) | (1UL << (2 * pin));   // medium: 9600 baud
    g->PUPDR = (g->PUPDR & ~(3UL << (2 * pin))) | (1UL << (2 * pin));       // pull-up: the line idles high
    g->AFR[pin >> 3] = (g->AFR[pin >> 3] & ~(0xFUL << (4 * (pin & 7)))) | (7UL << (4 * (pin & 7)));
    g->MODER = (g->MODER & ~(3UL << (2 * pin))) | (2UL << (2 * pin));
}

static void pin_in(GPIO_TypeDef *g, int pin)
{
    g->PUPDR = (g->PUPDR & ~(3UL << (2 * pin))) | (1UL << (2 * pin));
    g->MODER &= ~(3UL << (2 * pin));
}

static void en_pin(bool high)
{
    GPIOC->BSRR = high ? (1UL << EN_PIN) : (1UL << (EN_PIN + 16));
    GPIOC->OTYPER &= ~(1UL << EN_PIN);
    GPIOC->PUPDR &= ~(3UL << (2 * EN_PIN));
    GPIOC->MODER = (GPIOC->MODER & ~(3UL << (2 * EN_PIN))) | (1UL << (2 * EN_PIN));
}

// APB1's clock from the clock registers as they are now.
static uint32_t pclk1_hz(void)
{
    static const uint8_t ahb_shift[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 7, 8, 9 };
    static const uint8_t apb_shift[8] = { 0, 0, 0, 0, 1, 2, 3, 4 };
    uint32_t cfgr = RCC->CFGR, sys;
    if ((cfgr & RCC_CFGR_SWS) == RCC_CFGR_SWS_PLL) {
        uint32_t pll = RCC->PLLCFGR;
        uint32_t m = (pll & RCC_PLLCFGR_PLLM_Msk) >> RCC_PLLCFGR_PLLM_Pos;
        uint32_t n = (pll & RCC_PLLCFGR_PLLN_Msk) >> RCC_PLLCFGR_PLLN_Pos;
        uint32_t p = (((pll & RCC_PLLCFGR_PLLP_Msk) >> RCC_PLLCFGR_PLLP_Pos) + 1) * 2;
        uint64_t in = (pll & RCC_PLLCFGR_PLLSRC) ? HSE_HZ : HSI_HZ;
        sys = m ? (uint32_t)(in * n / m / p) : HSI_HZ;
    } else {
        sys = (cfgr & RCC_CFGR_SWS) == RCC_CFGR_SWS_HSE ? HSE_HZ : HSI_HZ;
    }
    uint32_t hclk = sys >> ahb_shift[(cfgr & RCC_CFGR_HPRE_Msk) >> RCC_CFGR_HPRE_Pos];
    return hclk >> apb_shift[(cfgr & RCC_CFGR_PPRE1_Msk) >> RCC_CFGR_PPRE1_Pos];
}

// Oversampling by 16: BRR is the clock over the baud rate, 12.4 fixed point.
static uint32_t brr(void)
{
    return (pclk1_hz() + BAUD / 2) / BAUD;
}

void rs485_on(bool want)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOCEN | RCC_AHB1ENR_GPIODEN | RCC_AHB1ENR_DMA1EN;
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;
    // Both streams and the UART off first, from any state.
    DMA1_Stream5->CR &= ~DMA_SxCR_EN;
    DMA1_Stream6->CR &= ~DMA_SxCR_EN;
    while ((DMA1_Stream5->CR & DMA_SxCR_EN) || (DMA1_Stream6->CR & DMA_SxCR_EN));
    USART2->CR1 = 0;
    USART2->CR3 = 0;
    on = want;
    if (!want) {
        en_pin(false);
        pin_in(GPIOA, RX_PIN);
        pin_in(GPIOD, TX_PIN);
        return;
    }
    pin_af7(GPIOD, TX_PIN);
    pin_af7(GPIOA, RX_PIN);
    USART2->BRR = brr();
    USART2->CR2 = 0;   // 1 stop bit
    USART2->CR3 = USART_CR3_DMAR | USART_CR3_DMAT;
    // Receive: peripheral to memory, bytes, the ring over and over.
    DMA1->HIFCR = RX_FLAGS;
    DMA1_Stream5->PAR = (uint32_t)&USART2->DR;
    DMA1_Stream5->M0AR = (uint32_t)rx;
    DMA1_Stream5->NDTR = RX_N;
    DMA1_Stream5->FCR = 0;   // direct mode
    DMA1_Stream5->CR = (4UL << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_MINC | DMA_SxCR_CIRC;
    DMA1_Stream5->CR |= DMA_SxCR_EN;
    rx_tail = 0;
    // Send: memory to peripheral, bytes, started by rs485_send.
    DMA1_Stream6->PAR = (uint32_t)&USART2->DR;
    DMA1_Stream6->FCR = 0;
    DMA1_Stream6->CR = (4UL << DMA_SxCR_CHSEL_Pos) | DMA_SxCR_MINC | DMA_SxCR_DIR_0;
    USART2->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
    en_pin(true);
}

bool rs485_send(const char *s, uint16_t n)
{
    if (!on || n == 0 || n > RS485_MAX || (DMA1_Stream6->CR & DMA_SxCR_EN) || !(USART2->SR & USART_SR_TC))
        return false;
    // The line is quiet: the baud rate set again if the clock has changed.
    uint32_t b = brr();
    if (USART2->BRR != b)
        USART2->BRR = b;
    memcpy(tx, s, n);
    DMA1->HIFCR = TX_FLAGS;
    DMA1_Stream6->M0AR = (uint32_t)tx;
    DMA1_Stream6->NDTR = n;
    USART2->SR = ~USART_SR_TC;   // TC is cleared by writing 0
    DMA1_Stream6->CR |= DMA_SxCR_EN;
    return true;
}

uint16_t rs485_read(char *buf, uint16_t max)
{
    if (!on)
        return 0;
    // An error flag (a framing error on a line coming up, an overrun) is
    // cleared by reading SR then DR; the frame it hit fails its checksum.
    if (USART2->SR & (USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        (void)USART2->SR;
        (void)USART2->DR;
    }
    uint16_t head = (uint16_t)(RX_N - DMA1_Stream5->NDTR) % RX_N, n = 0;
    while (rx_tail != head && n < max) {
        buf[n++] = rx[rx_tail];
        rx_tail = (uint16_t)((rx_tail + 1) % RX_N);
    }
    return n;
}
