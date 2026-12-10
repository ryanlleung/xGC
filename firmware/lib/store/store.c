#include <string.h>

#include "extflash.h"
#include "fixed.h"
#include "store.h"

const char *const STORE_EMPTY = "empty";

char store_letter(int slot) { return slot == 0 ? 'A' : 'B'; }

static uint32_t crc_at(const void *rec, size_t size)
{
    uint32_t c;
    memcpy(&c, (const uint8_t *)rec + size - 4, 4);
    return c;
}

static void crc_set(void *rec, size_t size)
{
    uint32_t c = crc32_ieee(rec, size - 4);
    memcpy((uint8_t *)rec + size - 4, &c, 4);
}

// Reads one sector into slot[i]; NULL if usable, else why not.
static const char *read_slot(store_t *s, int i)
{
    store_head_t *r = s->slot[i];
    uint32_t head[3];              // magic, version, size
    extflash_read(s->addr[i], head, sizeof head);
    if (head[0] == 0xFFFFFFFFUL)
        return STORE_EMPTY;
    if (head[0] != s->magic)
        return "not a settings record";
    size_t old = 0;
    for (int k = 0; k < s->n_old; k++)
        if (head[1] == s->old[k].version && head[2] == s->old[k].size)
            old = s->old[k].size;
    if (old) {
        // An older version: the same fields up to its CRC, read as the
        // present version with what it lacks 0.
        extflash_read(s->addr[i], r, old);
        if (crc_at(r, old) != crc32_ieee(r, old - 4))
            return "CRC mismatch";
        memset((uint8_t *)r + old - 4, 0, s->size - (old - 4));
        r->version = s->version;
        r->size = (uint32_t)s->size;
        crc_set(r, s->size);
    } else if (head[1] != s->version || head[2] != s->size) {
        return "not a settings record of this version";
    } else {
        extflash_read(s->addr[i], r, s->size);
        if (crc_at(r, s->size) != crc32_ieee(r, s->size - 4))
            return "CRC mismatch";
    }
    if (s->check(r))
        return "value out of range";
    return NULL;
}

void store_scan(store_t *s)
{
    s->newest = -1;
    for (int i = 0; i < 2; i++) {
        s->why[i] = read_slot(s, i);
        if (!s->why[i] &&
            (s->newest < 0 || ((const store_head_t *)s->slot[i])->rev > ((const store_head_t *)s->slot[s->newest])->rev))
            s->newest = i;
    }
}

const void *store_newest(const store_t *s)
{
    return s->newest >= 0 ? s->slot[s->newest] : NULL;
}

static bool verify(uint32_t addr, const void *buf, size_t len)
{
    uint8_t b[64];
    const uint8_t *p = buf;
    for (size_t o = 0; o < len; o += sizeof b) {
        size_t n = len - o < sizeof b ? len - o : sizeof b;
        extflash_read(addr + o, b, n);
        if (memcmp(b, p + o, n) != 0)
            return false;
    }
    return true;
}

bool store_write(store_t *s, void *rec, int *slot_used)
{
    store_head_t *h = rec;
    h->rev = s->newest >= 0 ? ((const store_head_t *)s->slot[s->newest])->rev + 1 : 1;
    crc_set(rec, s->size);
    int t = s->newest == 0 ? 1 : 0;
    *slot_used = t;
    bool ok = extflash_erase_4k(s->addr[t]) &&
              extflash_write(s->addr[t], rec, s->size) &&
              verify(s->addr[t], rec, s->size);
    if (!ok) {
        store_scan(s);
        return false;
    }
    memcpy(s->slot[t], rec, s->size);
    s->why[t] = NULL;
    s->newest = t;
    return true;
}
