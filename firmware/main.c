#include <string.h>
/**
 * @file main.c
 * @brief The exchange gas controller (xGC) on the Mikromedia 4:
 * start-up and the main loop.
 */

#ifdef PREINIT_SUPPORTED
#include "preinit.h"
#endif

#ifdef __GNUC__
#include "delays.h"
#endif

#include "display_lvgl.h"
#include "lv_port_indev.h"
#include "1ms_Timer.h"
#include "xgc_config.h"
#include "link.h"
#include "sysinfo.h"
#include "rtclock.h"
#include "tick.h"
#include "events.h"
#include "io.h"
#include "outputs.h"
#include "cfg.h"
#include "seq.h"
#include "hours.h"
#include "trendlog.h"
#include "textport.h"
#include "ui.h"
#if XGC_LINK_ETHERNET   // 0: a host build (the simulator compiles this file)
#include "ethlink.h"
#endif


/**
 * @brief Initializes board peripherals for display, touch, and LVGL timing.
 */
void board_init()
{
    lv_init();
    // The LVGL heap is the 64 KB in CCM only: main SRAM is left for the
    // stack and the network buffers.
    lv_port_disp_init();
    lv_port_indev_init();

    // Configure 1ms timer interrupt for LVGL tick updates.
    timerInit();
}

/**
 * @brief Initializes the LVGL application and loads the main screen.
 */
void application_init()
{
    // Why the last reset happened (before anything else touches RCC).
    sysinfo_init();
    // Both Clicks reset and both outputs written off, before the screen
    // the pump valve pilot written off first.
    io_init();
    rtclock_init();

    // Initialize board peripherals and LVGL drivers.
    board_init();
    ui_splash();
    lv_port_disp_light();

    // Saved settings and Purged (factory defaults if none), then Idle with
    // both outputs off. Nothing moves at start-up.
    cfg_init();
    // The run time kept over the controller's life (hours.h).
    hours_init();
    seq_init();
    events_add("SYS", "Started, xGC %s (%s reset): Off, both valves off", XGC_FW_VERSION, sysinfo_reset_reason());

    ui_init();

    // Draw the screen once first, so a link start-up fault cannot leave it blank.
    lv_timer_handler();

    // Text port over Ethernet (sets SYSCLK 150 MHz and the 50 MHz RMII clock).
    link_init();
}

/**
 * @brief Independent watchdog: resets the MCU if the main loop stops for
 * more than ~3-4 s (LSI 32 kHz nominal, 17-47 kHz; /64, reload 2000).
 * Covers hangs such as LV_ASSERT's while(1), HardFault and unbounded
 * hardware waits. Started after init; a software-started IWDG is stopped
 * by the reset it causes, so mikroBootloader is unaffected.
 */
static void watchdog_start(void)
{
    IWDG->KR = 0x5555;      // unlock PR/RLR
    IWDG->PR = 4;           // /64
    IWDG->RLR = 2000;
    IWDG->KR = 0xAAAA;      // reload
    IWDG->KR = 0xCCCC;      // start
}

static inline void watchdog_kick(void)
{
    IWDG->KR = 0xAAAA;
}

/**
 * @brief One pass of the main loop (the simulator runs the same, one pass
 * per simulated millisecond).
 */
void main_pass(void)
{
    (void)tick_ms();   // every pass, so no wrap of the 1 ms tick is missed
    link_task();
    touch_poll();
    rtclock_poll();
    io_poll();
    out_task();
    seq_task();
    // Saved at once as OFF is reached after Shut down (every start is OFF:
    // that one saves nothing).
    hours_task(seq_off());
    trend_task();
    // The text port (lib/net/textport.c, the commands in remote.c): no
    // echo, one reply line, the EVENT? lines as the link has room.
    textport_task();
    lv_timer_handler();
}

/**
 * @brief Application entry point.
 *
 * Initializes the MCU and LVGL environment, then enters
 * the main event loop for GUI processing.
 */
int main(void)
{
    /* Do not remove this line — it ensures correct MCU initialization. */
#ifdef PREINIT_SUPPORTED
    preinit();
#endif

    // Initialize the application.
    application_init();
    watchdog_start();

    while (1)
    {
        main_pass();
        watchdog_kick();
        Delay_ms(1);
    }

    return 0;
}

/**
 * @brief 1ms interrupt routine for the LVGL tick (and the CycloneTCP tick).
 *
 * Touch is polled from the main loop (touch_poll, touchpad_read() in
 * lv_port_indev.c), not here.
 */
static volatile uint32_t msCount = 0;

#if XGC_LINK_ETHERNET
extern volatile uint32_t systemTicks;   // CycloneTCP time base, 1 ms
#endif

INTERRUPT_ROUTINE
{
    msCount++;
#if XGC_LINK_ETHERNET
    systemTicks++;
#endif

    if (5 == msCount) {
        msCount = 0;
        lv_tick_inc(5);
    }

    CLEAR_FLAG;
}
