#include <string.h>

#include "lvgl.h"        // lv_tick_get
#include "spi1.h"
#include "adswio.h"
#include "dio.h"
#include "rs485.h"
#include "rpt200.h"
#include "events.h"
#include "io.h"

/*
 * The board's I/O: the two Clicks read every 50 ms and both outputs
 * rewritten on each read. Rewriting the DIGI I/O output also restarts the
 * MAX14906's own 600 ms SPI watchdog, so if this loop stops the pilot goes
 * off by itself. The AD74412R has no such timeout: a stopped
 * loop leaves channel A (the valve command) where it was until the STM32
 * watchdog restarts the controller (about 3 to 4 s), and io_init resets the
 * chip first thing.
 *
 * A Click that misses 3 reads in a row counts as not answering (F-1, seq.c)
 * and is held off: the DIGI I/O with its outputs written off (and its
 * inputs read as open), the AD-SWIO in reset (channel A high impedance, so
 * the helium valve sees 0 V). An AD-SWIO whose ADC has stopped converting
 * for 1 s (its readings would stay as they are) or that restarted by itself
 * is held off at once; so is a DIGI I/O whose watchdog or channel modes
 * read back other than set, 3 reads in a row. Each is set up again every
 * 2 s until it answers.
 *
 * Start-up: io_init, before the screen, resets both Clicks and writes both
 * outputs off. The screen and the Ethernet start between it and the main
 * loop, which can take longer than the DIGI I/O's 600 ms watchdog, and the
 * DIGI I/O answers only once its 24 V field supply is up. So the main
 * loop's first read sets the DIGI I/O up again, and a Click not answering
 * is set up again every START_TRY_MS. The start-up ends (started) once
 * each Click has given START_READS good reads in a row with no fault
 * flagged (and, with the RPT 200 AR as the sample space gauge, it has given a good
 * reading), or after START_MS; only then do the checks run (F-1, F-2,
 * seq.c), a Click or gauge not answering is logged, and the turning-on
 * screen goes (ui.c).
 *
 * The RPT 200 AR (rpt200.c) is polled on every pass, its reading taken
 * into the state as it comes.
 */
#define POLL_MS     50
#define FAILS       3
#define RETRY_MS    2000
#define IDLE_POLLS  20     // 1 s of reads with the ADC not converting
#define START_MS    10000  // the longest start-up wait for the two Clicks
#define START_TRY_MS 250
#define START_READS 3

static io_state_t st;
static uint32_t poll_ms, aio_try_ms, dio_try_ms, start_ms;
static int aio_bad, dio_bad, aio_idle, aio_good, dio_good;
static bool polled;

const io_state_t *io_state(void) { return &st; }

// FV-1 command, 0.1 % to mV on channel A (0 to 10 V for 0 to 100 %).
static int32_t helium_mv(int16_t pm) { return (int32_t)pm * 10; }

static bool aio_start(void)
{
    bool ok = adswio_init() && adswio_set_valve(helium_mv(st.helium_pm));
    if (!ok)
        spi1_aio_reset(true);   // held in reset: channel A high impedance
    aio_bad = 0;
    aio_idle = 0;
    aio_good = 0;
    return ok;
}

static bool dio_start(void)
{
    bool ok = dio_init() && dio_set(st.pilot);
    if (!ok)
        dio_off();
    dio_bad = 0;
    return ok;
}

void io_init(void)
{
    st.pilot = false;
    st.helium_pm = 0;
    spi1_init();
    rs485_on(false);   // EN low until the sample space gauge is the RPT 200 AR
    st.dio_ok = dio_start();
    st.aio_ok = aio_start();
}

// In the start-up wait a Click is not logged: the wait's end says it.
static void aio_fail(const char *what)
{
    aio_good = 0;
    if (++aio_bad < FAILS)
        return;
    st.aio_ok = false;
    spi1_aio_reset(true);
    aio_try_ms = lv_tick_get();
    if (st.started)
        events_add("IO", "Analog I/O board (" SPI1_AIO_BUS ") %s", what);
}

static void dio_fail(const char *what)
{
    dio_good = 0;
    if (++dio_bad < FAILS)
        return;
    st.dio_ok = false;
    dio_off();
    st.zso = st.zsc = st.psl = false;   // not read: never left showing their last levels
    dio_try_ms = lv_tick_get();
    if (st.started)
        events_add("IO", "Digital I/O board (" SPI1_DIO_BUS ") %s", what);
}

static uint32_t retry_ms(void) { return st.started ? RETRY_MS : START_TRY_MS; }

static void aio_poll(uint32_t now)
{
    if (!st.aio_ok) {
        if ((uint32_t)(now - aio_try_ms) < retry_ms())
            return;
        aio_try_ms = now;
        if (!aio_start())
            return;
        st.aio_ok = true;
        if (st.started)
            events_add("IO", "Analog I/O board (" SPI1_AIO_BUS ") answering again");
    }
    int32_t a, b;
    uint16_t alert;
    bool converting;
    if (!adswio_read(&a, &b, &alert, &converting)) {
        aio_fail("not answering");
        return;
    }
    // A garbled frame is dropped by the chip and tried again (adswio.c), so
    // its two bits are not an alert.
    st.aio_alert = alert & (uint16_t)~ADSWIO_ALERT_LINK;
    if (alert & ADSWIO_ALERT_RESET) {
        // The chip restarted by itself (a supply dip): its channels are back
        // to high impedance. Counted as not answering until set up again.
        aio_bad = FAILS - 1;
        aio_fail("restarted by itself");
        return;
    }
    // Continuous conversions keep the ADC busy: not busy for a second means
    // they have stopped and the results are old.
    aio_idle = converting ? 0 : aio_idle + 1;
    if (aio_idle >= IDLE_POLLS) {
        aio_bad = FAILS - 1;
        aio_fail("ADC stopped converting");
        return;
    }
    if (!adswio_set_valve(helium_mv(st.helium_pm))) {
        aio_fail("did not take the helium valve output");
        return;
    }
    aio_bad = 0;
    aio_good = !converting ? 0 : aio_good < START_READS ? aio_good + 1 : START_READS;
    st.mv[IO_PT1] = a;
    st.mv[IO_PT2] = b;
    st.reads++;
}

static void dio_poll(uint32_t now)
{
    if (!st.dio_ok) {
        if ((uint32_t)(now - dio_try_ms) < retry_ms())
            return;
        dio_try_ms = now;
        if (!dio_start())
            return;
        st.dio_ok = true;
        if (st.started)
            events_add("IO", "Digital I/O board (" SPI1_DIO_BUS ") answering again");
    }
    uint8_t lv, f;
    if (!dio_read(&lv, &f) || !dio_set(st.pilot)) {
        dio_fail("not answering");
        return;
    }
    // Its watchdog and channel modes gone (a dip in the field supply): set
    // up again, so the watchdog is never left off.
    if (!dio_settings_ok()) {
        dio_fail("settings lost, set up again");
        return;
    }
    dio_bad = 0;
    st.zsc = (lv & 0x02) != 0;   // channel 2
    st.zso = (lv & 0x04) != 0;   // channel 3
    st.psl = (lv & 0x08) != 0;   // channel 4
    st.dio_fault = f;
    dio_good = f ? 0 : dio_good < START_READS ? dio_good + 1 : START_READS;
}

// The start-up wait's end: both Clicks reading well, or START_MS gone.
static void start_end(uint32_t now)
{
    uint32_t took = now - start_ms;
    bool rpt = !st.pt1_rpt || st.rpt_ok;
    if (took < START_MS && !(st.aio_ok && st.dio_ok && aio_good >= START_READS && dio_good >= START_READS && rpt))
        return;
    st.started = true;
    if (!st.aio_ok)
        events_add("IO", "Analog I/O board (" SPI1_AIO_BUS ") not answering at start-up");
    if (!st.dio_ok)
        events_add("IO", "Digital I/O board (" SPI1_DIO_BUS ") not answering at start-up");
    if (!rpt)
        events_add("IO", "RPT 200 (RS-485, " RS485_BUS ") %s at start-up", rpt200_why());
    if (st.aio_ok && st.dio_ok && rpt && took >= START_TRY_MS)
        events_add("IO", st.pt1_rpt ? "Both I/O boards and the RPT 200 answering, %lu.%lu s after start-up"
                                    : "Both I/O boards answering, %lu.%lu s after start-up", (unsigned long)(took / 1000),
                   (unsigned long)(took % 1000 / 100));
}

// The RPT 200 AR, every pass: its replies taken as they come in.
// The gauge's own error code (parameter 303) is logged as it changes.
static char rpt_err[8];

static void rpt_poll(uint32_t now)
{
    if (!st.pt1_rpt)
        return;
    rpt200_poll(now);
    st.rpt_ok = rpt200_ok();
    if (st.rpt_ok) {
        st.rpt_mbar = rpt200_mbar();
        st.rpt_over = rpt200_over();
    }
    const char *e = rpt200_error();
    if (strcmp(e, rpt_err) != 0) {
        bool first = rpt_err[0] == '\0';
        strncpy(rpt_err, e, sizeof rpt_err - 1);
        if (e[0] && !(first && strcmp(e, "000000") == 0))
            events_add("IO", "RPT 200 error code (parameter 303): %s", e);
    }
}

void io_pt1_rpt(bool on)
{
    if (on == st.pt1_rpt)
        return;
    st.pt1_rpt = on;
    st.rpt_ok = false;
    st.rpt_over = false;
    rpt200_reset();
    rpt_err[0] = '\0';   // the next error code read is the first again
    rs485_on(on);
}

void io_pt1_d(bool on)
{
    if (on == st.pt1_d)
        return;
    st.pt1_d = on;
    adswio_pt1_d(on);
    st.mv[IO_PT1] = 0;   // the other channel's reading is not this gauge's
    if (!st.aio_ok)
        return;          // set up with the new channel when it next answers
    if (!aio_start()) {
        st.aio_ok = false;
        aio_try_ms = lv_tick_get();
        if (st.started)
            events_add("IO", "Analog I/O board (" SPI1_AIO_BUS ") not answering");
    }
}

void io_poll(void)
{
    uint32_t now = lv_tick_get();
    rpt_poll(now);
    if (polled && (uint32_t)(now - poll_ms) < POLL_MS)
        return;
    if (!polled) {
        // The main loop's first read: the DIGI I/O set up again (its
        // watchdog may have run out since io_init), a Click not answering
        // tried again at once.
        start_ms = now;
        if (st.dio_ok)
            st.dio_ok = dio_start();
        dio_try_ms = aio_try_ms = now - START_TRY_MS;
    }
    polled = true;
    poll_ms = now;
    dio_poll(now);
    aio_poll(now);
    if (!st.started)
        start_end(now);
}

void io_out(bool pilot, int16_t helium_pm)
{
    if (helium_pm < 0) helium_pm = 0;
    if (helium_pm > 1000) helium_pm = 1000;
    bool p = pilot != st.pilot, h = helium_pm != st.helium_pm;
    st.pilot = pilot;
    st.helium_pm = helium_pm;
    // Off first, so the two are never both on between the writes.
    if (h && helium_pm == 0 && st.aio_ok && !adswio_set_valve(0))
        aio_fail("did not take the helium valve output");
    if (p && st.dio_ok && !dio_set(pilot))
        dio_fail("did not take the pump valve output");
    if (h && helium_pm != 0 && st.aio_ok && !adswio_set_valve(helium_mv(helium_pm)))
        aio_fail("did not take the helium valve output");
}
