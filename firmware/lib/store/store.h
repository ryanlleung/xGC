#ifndef _STORE_H_
#define _STORE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief A settings record kept in the serial flash (extflash.h) so that a
 * failed or interrupted save never loses the last good one.
 *
 * The record is the product's own struct. It starts with a store_head_t
 * and its last field is a uint32_t CRC-32 (IEEE) over everything before
 * it. Little-endian, fixed layout.
 *
 * Two 4 KB sectors are used in turn: a save goes to the sector not holding
 * the newest record, is read back and compared, and only then counts as
 * saved. At start-up both sectors are read and the valid record with the
 * higher rev is the newest. A sector that is empty, holds another magic or
 * version, fails its CRC or holds a value the product cannot use is not
 * used, and why[] says so.
 *
 * An older layout loads if the product lists it in old[]: it must be the
 * same fields up to its CRC. What it lacks reads as 0, and the record is
 * then as if saved in the present version.
 */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;               // of the whole record, the CRC included
    uint32_t rev;                // 1 for the first save, +1 each save
} store_head_t;

typedef struct {
    uint32_t version;
    size_t size;                 // of that version's record, its CRC included
} store_old_t;

typedef struct {
    // Set by the product, before store_scan.
    uint32_t addr[2];            // the two sectors
    uint32_t magic, version;
    size_t size;                 // sizeof the record
    void *slot[2];               // room for each sector's record
    const store_old_t *old;      // older layouts that load, or NULL
    int n_old;
    // NULL if every value in the record can be used, else which cannot.
    const char *(*check)(const void *rec);
    // Set by store_scan and store_write.
    const char *why[2];          // NULL if slot[i] holds a usable record, else why not
    int newest;                  // the slot with the newest record, -1 if none
} store_t;

// why[i] for a sector that has never been written.
extern const char *const STORE_EMPTY;

// Reads both sectors into slot[], sets why[] and newest.
void store_scan(store_t *s);

// The newest record, or NULL with none.
const void *store_newest(const store_t *s);

// Saves rec as the next rev: sets its rev and CRC (the product fills the
// rest, the head's magic, version and size included), writes it to the
// sector not holding the newest record and reads it back. True once it is
// the newest record; false with the last good record still the newest.
// *slot_used is the sector tried (0 or 1), for the product's event.
bool store_write(store_t *s, void *rec, int *slot_used);

// 'A' or 'B', for the events.
char store_letter(int slot);

#endif // _STORE_H_
