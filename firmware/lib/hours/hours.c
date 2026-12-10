#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "lib_config.h"
#include "extflash.h"
#include "fixed.h"
#include "tick.h"
#include "events.h"
#include "hours.h"

#ifndef LIB_HOURS_ADDR
#error "lib_config.h: LIB_HOURS_ADDR, the first of the two 4 KB sectors of the run time"
#endif

/* --------------------------------------------------------------------------
 * A log of 16-byte entries over two 4 KB sectors, the newest the good entry
 * with the highest seq. Each save goes in the next slot; a full sector moves
 * the log to the other one, which is erased first, so the newest entries
 * are in flash at every moment. Read back after writing.
 *
 * Wear: at one save each HOURS_SAVE_MIN (10) minutes a sector is erased once in 256 x 2
 * saves, about 100 times a year (the SST26 is rated for 100,000).
 * ------------------------------------------------------------------------ */
#define HR_BASE    ((uint32_t)LIB_HOURS_ADDR)
#define HR_SECTORS 2
#define HR_SECTOR  4096UL
#define HR_MAGIC   0x534E5552UL   // "RUNS"

typedef struct {
    uint32_t seq;        // +1 each entry, never 0 or 0xFFFFFFFF
    uint32_t minutes;    // whole minutes run
    uint32_t magic;
    uint32_t crc;
} hr_entry_t;
_Static_assert(sizeof(hr_entry_t) == 16, "16-byte entries");
#define HR_PER (HR_SECTOR / sizeof(hr_entry_t))

static bool ok;                // flash found
static uint32_t sector, at;    // where the next entry goes
static uint32_t seq;           // of the newest good entry, 0 none
static uint32_t base_min;      // the saved total at power-up
static uint64_t boot_ms;       // tick_ms() at power-up
static uint32_t saved_min;     // the total last saved
static bool was_off;
static bool warned;            // save failure logged
static uint32_t tried_min;     // the total of the last save tried

static uint32_t addr(uint32_t s, uint32_t i)
{
    return HR_BASE + s * HR_SECTOR + i * sizeof(hr_entry_t);
}

static bool good(const hr_entry_t *e)
{
    return e->seq != 0 && e->seq != 0xFFFFFFFFUL && e->magic == HR_MAGIC &&
           e->crc == crc32_ieee(e, offsetof(hr_entry_t, crc));
}

static bool erased(const hr_entry_t *e)
{
    const uint8_t *b = (const uint8_t *)e;
    for (size_t i = 0; i < sizeof *e; i++)
        if (b[i] != 0xFF)
            return false;
    return true;
}

uint32_t hours_minutes(void)
{
    return base_min + (uint32_t)((tick_ms() - boot_ms) / 60000u);
}

void hours_init(void)
{
    static hr_entry_t buf[16];
    // As after a reset, also when called again (the host tests).
    ok = extflash_init();
    sector = at = seq = base_min = saved_min = 0;
    warned = false;
    tried_min = 0xFFFFFFFFUL;
    was_off = true;
    boot_ms = tick_ms();
    if (!ok)
        return;
    // Every slot is read: a torn write leaves a spoilt slot with the next
    // entry after it. The next entry goes after the last slot used in the
    // sector holding the newest.
    for (uint32_t s = 0; s < HR_SECTORS; s++) {
        uint32_t used = 0;
        bool newer = false;
        for (uint32_t i = 0; i < HR_PER; i++) {
            if (i % 16 == 0)
                extflash_read(addr(s, i), buf, sizeof buf);
            const hr_entry_t *e = &buf[i % 16];
            if (erased(e))
                continue;
            used = i + 1;
            if (good(e) && e->seq > seq) {
                seq = e->seq;
                base_min = e->minutes;
                newer = true;
            }
        }
        if (newer) {
            sector = s;
            at = used;
        }
    }
    saved_min = base_min;
}

static bool save(uint32_t minutes)
{
    if (at >= HR_PER) {
        sector = (sector + 1) % HR_SECTORS;
        at = 0;
    }
    if (at == 0 && !extflash_erase_4k(addr(sector, 0)))
        return false;
    hr_entry_t e = { seq + 1, minutes, HR_MAGIC, 0 };
    if (e.seq == 0xFFFFFFFFUL)
        e.seq = 1;
    e.crc = crc32_ieee(&e, offsetof(hr_entry_t, crc));
    hr_entry_t back;
    uint32_t a = addr(sector, at);
    at++;                       // the slot is used whatever happens
    extflash_write(a, &e, sizeof e);
    extflash_read(a, &back, sizeof back);
    if (memcmp(&e, &back, sizeof e) != 0)
        return false;
    seq = e.seq;
    saved_min = minutes;
    return true;
}

void hours_task(bool off)
{
    if (!ok)
        return;
    uint32_t m = hours_minutes();
    bool shut = off && !was_off;
    was_off = off;
    if (m == saved_min || m == tried_min || (!shut && m - saved_min < HOURS_SAVE_MIN))
        return;
    tried_min = m;   // a failed save is tried again a minute later
    if (save(m)) {
        warned = false;
    } else if (!warned) {
        warned = true;
        events_add("CFG", "Run time could not be written (flash)");
    }
}
