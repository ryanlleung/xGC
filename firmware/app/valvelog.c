#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "extflash.h"
#include "fixed.h"       // crc32_ieee
#include "events.h"
#include "valvelog.h"

/* --------------------------------------------------------------------------
 * A log of 32-byte entries over two 4 KB sectors, the newest the good entry
 * with the highest seq. Each save goes in the next slot; a full sector moves
 * the log to the other one, which is erased first, so the newest entry is
 * in flash at every moment. Read back after writing.
 *
 * Wear: one entry per timed move of the pump valve, a sector erased once in
 * 128 x 2 moves. At 100 moves a day that is about 140 erases a year (the
 * SST26 is rated for 100,000).
 * ------------------------------------------------------------------------ */
#define VL_BASE    0x7E6000UL
#define VL_SECTORS 2
#define VL_SECTOR  4096UL
#define VL_MAGIC   0x4B4F4F54UL   // "TOOK"

typedef struct {
    uint32_t seq;          // +1 each entry, never 0 or 0xFFFFFFFF
    uint32_t magic;
    int32_t took_ms[2];    // shut, open; -1 none yet
    uint32_t spare[3];     // 0
    uint32_t crc;
} vl_entry_t;
_Static_assert(sizeof(vl_entry_t) == 32, "32-byte entries");
#define VL_PER (VL_SECTOR / sizeof(vl_entry_t))

static bool ok;                // flash found
static uint32_t sector, at;    // where the next entry goes
static uint32_t seq;           // of the newest good entry, 0 none
static bool warned;            // save failure logged

static uint32_t addr(uint32_t s, uint32_t i)
{
    return VL_BASE + s * VL_SECTOR + i * sizeof(vl_entry_t);
}

static bool good(const vl_entry_t *e)
{
    return e->seq != 0 && e->seq != 0xFFFFFFFFUL && e->magic == VL_MAGIC &&
           e->crc == crc32_ieee(e, offsetof(vl_entry_t, crc));
}

static bool erased(const vl_entry_t *e)
{
    const uint8_t *b = (const uint8_t *)e;
    for (size_t i = 0; i < sizeof *e; i++)
        if (b[i] != 0xFF)
            return false;
    return true;
}

void valvelog_init(int32_t took_ms[2])
{
    static vl_entry_t buf[8];
    took_ms[0] = took_ms[1] = -1;
    ok = extflash_init();
    sector = at = seq = 0;
    warned = false;
    if (!ok)
        return;
    // Every slot is read: a torn write leaves a spoilt slot with the next
    // entry after it. The next entry goes after the last slot used in the
    // sector holding the newest.
    for (uint32_t s = 0; s < VL_SECTORS; s++) {
        uint32_t used = 0;
        bool newer = false;
        for (uint32_t i = 0; i < VL_PER; i++) {
            if (i % 8 == 0)
                extflash_read(addr(s, i), buf, sizeof buf);
            const vl_entry_t *e = &buf[i % 8];
            if (erased(e))
                continue;
            used = i + 1;
            if (good(e) && e->seq > seq) {
                seq = e->seq;
                took_ms[0] = e->took_ms[0];
                took_ms[1] = e->took_ms[1];
                newer = true;
            }
        }
        if (newer) {
            sector = s;
            at = used;
        }
    }
}

static bool save(const int32_t took_ms[2])
{
    if (at >= VL_PER) {
        sector = (sector + 1) % VL_SECTORS;
        at = 0;
    }
    if (at == 0 && !extflash_erase_4k(addr(sector, 0)))
        return false;
    vl_entry_t e = { seq + 1, VL_MAGIC, { took_ms[0], took_ms[1] }, { 0, 0, 0 }, 0 };
    if (e.seq == 0xFFFFFFFFUL)
        e.seq = 1;
    e.crc = crc32_ieee(&e, offsetof(vl_entry_t, crc));
    vl_entry_t back;
    uint32_t a = addr(sector, at);
    at++;                       // the slot is used whatever happens
    extflash_write(a, &e, sizeof e);
    extflash_read(a, &back, sizeof back);
    if (memcmp(&e, &back, sizeof e) != 0)
        return false;
    seq = e.seq;
    return true;
}

void valvelog_save(const int32_t took_ms[2])
{
    if (!ok)
        return;
    if (save(took_ms)) {
        warned = false;
    } else if (!warned) {
        warned = true;
        events_add("CFG", "Pump valve times could not be written (flash)");
    }
}
