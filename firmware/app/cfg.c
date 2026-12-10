#include <stddef.h>
#include <string.h>

#include "lvgl.h"        // lv_snprintf, lv_strlcpy
#include "extflash.h"
#include "store.h"
#include "netaddr.h"
#include "ethlink.h"
#include "rtclock.h"
#include "fixed.h"
#include "events.h"
#include "seq.h"
#include "io.h"          // io_pt1_rpt
#include "gauges.h"      // gauge_text
#include "cfg.h"
#include "xgc_config.h"

/* --------------------------------------------------------------------------
 * Record. Little-endian, fixed layout, CRC32 (IEEE) over everything before
 * the crc field. One per 4 KB sector, two sectors used in turn, the higher
 * rev is the newest.
 *
 * v[] has room for CFG_SLOTS settings; the ones past CFG_N are 0. A change
 * to the list of settings takes a new version, and convert() brings each
 * older version's record to this one's slots and meaning.
 * ------------------------------------------------------------------------ */
#define CFG_ADDR_A   0x7EA000UL
#define CFG_ADDR_B   0x7EB000UL
#define CFG_MAGIC    0x53435847UL   // "GXCS"
#define CFG_VERSION  8
#define CFG_SLOTS    32
_Static_assert(CFG_N <= CFG_SLOTS, "settings slots");

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t size;               // sizeof(cfg_rec_t)
    uint32_t rev;                // 1 for the first save, +1 each save
    int32_t v[CFG_SLOTS];        // cfg_key_t order
    uint32_t purged;             // written 0: Purged is not kept (cfg.h); 0 or 1 accepted
    char saved_at[20];           // "YYYY-MM-DD HH:MM:SS", "" if the clock was not set
    char name[CFG_NAME_LEN + 4]; // NUL-terminated
    uint32_t net_ip, net_mask;   // a.b.c.d as a << 24 | ...; 0 0 = build default
    uint32_t remote;             // Network control: 0 Off, 1 On
    uint32_t dark;               // Dark mode: 0 light, 1 dark (version 1: spare, 0)
    uint32_t reeds_off;          // Disable valve switches: 0 Off, 1 On (versions 1 to 3: spare, 0)
    uint8_t pt1_model;           // the sample space gauge, cfg_pt1_t: 0 PCR 280 via OmniControl (versions 1 to 5: spare, 0)
    uint8_t spare[7];
    uint32_t crc;
} cfg_rec_t;
_Static_assert(sizeof(cfg_rec_t) == 220, "the record: 220 bytes in versions 1 to 8");
_Static_assert(offsetof(cfg_rec_t, rev) == offsetof(store_head_t, rev) && offsetof(cfg_rec_t, crc) == sizeof(cfg_rec_t) - 4,
               "a store.h record: the head first, the CRC last");

/* Factory values and ranges. Low temp's
 * pulse fill: LT_FILL_OPEN is the helium valve's one opening, LT_PULSE how
 * long one pulse holds it (0.1 s), LT_SETTLE the longest wait for a steady
 * reading after it (0.1 s) (seq.c). */
static const struct {
    const char *name;
    int32_t def, lo, hi;
} keys[CFG_N] = {
    [CFG_PUMP_TO]       = { "PUMP_TO", 20, 1, 10000 },
    [CFG_PU_CYCLES]     = { "PU_CYCLES", 3, 1, 10 },
    [CFG_PU_FILL_TO]    = { "PU_FILL_TO", 900000, 100000, 1000000 },
    [CFG_PU_FILL_OPEN]  = { "PU_FILL_OPEN", 1000, 100, 1000 },
    [CFG_PU_SETTLE]     = { "PU_SETTLE", 5, 1, 3600 },
    [CFG_LT_SP]         = { "LT_SP", 10000, 100, 100000 },
    [CFG_LT_BAND]       = { "LT_BAND", 100, 0, 900 },
    [CFG_LT_BAND_MIN]   = { "LT_BAND_MIN", 5000, 100, 50000 },
    [CFG_LT_FILL_OPEN]  = { "LT_FILL_OPEN", 200, 0, 1000 },
    [CFG_LT_PULSE]      = { "LT_PULSE", 4, 1, 300 },
    [CFG_LT_SETTLE]     = { "LT_SETTLE", 50, 10, 36000 },
    [CFG_SC_OPEN]       = { "SC_OPEN", 500, 0, 1000 },
    [CFG_CK_READY]      = { "CK_READY", 100, 1, 10000 },
    [CFG_CK_FAULT]      = { "CK_FAULT", 1000, 1, 100000 },
    [CFG_CK_SETTLE]     = { "CK_SETTLE", 30, 5, 300 },
    [CFG_CK_WAIT]       = { "CK_WAIT", 5, 1, 30 },
    [CFG_CK_VAC]        = { "CK_VAC", 60, 5, 3600 },
    [CFG_CK_STALL]      = { "CK_STALL", 120, 60, 3600 },
    [CFG_CK_VAC_LVL]    = { "CK_VAC_LVL", 1000, 1, 100000 },
    [CFG_CK_STALL_LVL]  = { "CK_STALL_LVL", 10000, 100, 100000 },
};

#define FACTORY_NAME "xGC"

static int32_t live[CFG_N];
static bool purged;
static char cname[CFG_NAME_LEN + 1] = FACTORY_NAME;
// Live Ethernet address (unsaved until a save, like the name), and the one
// loaded at start-up, which the Ethernet link uses until the next restart.
static uint32_t net_ip, net_mask, net_boot_ip, net_boot_mask;
static bool remote_on, dark_on, reeds_off;
static cfg_pt1_t pt1_model;

static cfg_rec_t slot[2];        // as read from each sector (store.c)
static uint32_t slot_ver[2];     // the version slot i holds in flash (convert)
static const char *values_check(const void *rec);
// Versions 1 to 7: the same size and fields, v[] in their own order and
// units (convert).
static const store_old_t old_versions[] = { { 1, sizeof(cfg_rec_t) }, { 2, sizeof(cfg_rec_t) }, { 3, sizeof(cfg_rec_t) },
                                             { 4, sizeof(cfg_rec_t) }, { 5, sizeof(cfg_rec_t) }, { 6, sizeof(cfg_rec_t) },
                                             { 7, sizeof(cfg_rec_t) } };
static store_t st = {
    .addr = { CFG_ADDR_A, CFG_ADDR_B },
    .magic = CFG_MAGIC,
    .version = CFG_VERSION,
    .size = sizeof(cfg_rec_t),
    .slot = { &slot[0], &slot[1] },
    .old = old_versions,
    .n_old = sizeof old_versions / sizeof old_versions[0],
    .check = values_check,
    .newest = -1,
};
#define newest (st.newest)       // slot with the newest valid record, -1 none
static cfg_rec_t factory;        // start-up values before any record is loaded
static cfg_rec_t scratch;        // the live settings, captured
static cfg_rec_t cand;           // a record being checked or written
static bool flash_ok;

// When a record was saved, for the events: "2026-11-17 14:32:05", or
// "with no date" if the clock was not set.
static const char *when(const cfg_rec_t *r)
{
    static char b[24];
    if (!r->saved_at[0])
        return "with no date";
    lv_snprintf(b, sizeof b, "%.19s", r->saved_at);
    return b;
}

static void head(cfg_rec_t *r)
{
    memset(r, 0, sizeof *r);
    r->magic = CFG_MAGIC;
    r->version = CFG_VERSION;
    r->size = sizeof *r;
}

// The live settings.
static void capture(cfg_rec_t *r)
{
    head(r);
    memcpy(r->v, live, sizeof live);
    r->purged = 0;
    lv_strlcpy(r->name, cname, sizeof r->name);
    r->net_ip = net_ip;
    r->net_mask = net_mask;
    r->remote = remote_on;
    r->dark = dark_on;
    r->reeds_off = reeds_off;
    r->pt1_model = (uint8_t)pt1_model;
}

// Settings checked against each other, on every change and save, not on
// loading a record. Low temp adds helium under the setpoint less the band
// (at least the band minimum): a minimum at or above the setpoint would
// never add any. A mode starts with the pump line at or under the ready
// level: a fault level under it would raise F-5 on a pump that started
// ready.
static const char *pairs_why(const int32_t *v)
{
    if (v[CFG_LT_BAND_MIN] >= v[CFG_LT_SP])
        return "Band min must be below Setpoint";
    if (v[CFG_CK_FAULT] < v[CFG_CK_READY])
        return "Pump line alarm under the Ready level";
    return NULL;
}

// NULL if every value can be applied, else the first that cannot.
static const char *values_why(const cfg_rec_t *r)
{
    for (int k = 0; k < CFG_N; k++)
        if (r->v[k] < keys[k].lo || r->v[k] > keys[k].hi)
            return keys[k].name;
    for (int k = CFG_N; k < CFG_SLOTS; k++)
        if (r->v[k] != 0)
            return "SLOT";
    if (r->purged > 1)
        return "PURGED";
    if (!cfg_name_ok(r->name))
        return "NAME";
    if (netaddr_why(r->net_ip, r->net_mask))
        return "NET IP";
    if (r->remote > 1)
        return "REMOTE";
    if (r->dark > 1)
        return "DARK";
    if (r->reeds_off > 1)
        return "REEDS OFF";
    if (r->pt1_model >= CFG_PT1_N)
        return "PT1 MODEL";
    return NULL;
}

/* Version 5's slots. Versions 1 to 4 come to these first (to_v5), then
 * versions 1 to 5 to this one's (v5_slot). Version 6 has this version's
 * slots without the fault level and the two alarm times after the valve
 * switch wait (v6_slot). */
enum {
    V5_PUMP_TO, V5_PU_CYCLES, V5_PU_FILL_TO, V5_PU_FILL_OPEN, V5_PU_SETTLE, V5_LT_SP, V5_LT_BAND, V5_LT_BAND_MIN,
    V5_LT_FILL_OPEN, V5_LT_PULSE, V5_LT_SETTLE, V5_SC_FILL_TO, V5_SC_HOLD, V5_SC_SHUT_ABOVE, V5_CK_READY,
    V5_CK_SETTLE, V5_CK_WAIT, V5_N
};

/* Each setting's slot in a version 5 record. Sample change has one
 * setting, its opening, which is version 5's hold opening; version 5's
 * Sample change fill to and shut above are dropped. The fault level, the
 * vacuum alarm time and the pump-down alarm time have none (convert). */
#define NO_SLOT 0xFF
static const uint8_t v5_slot[CFG_N] = {
    [CFG_PUMP_TO] = V5_PUMP_TO, [CFG_PU_CYCLES] = V5_PU_CYCLES, [CFG_PU_FILL_TO] = V5_PU_FILL_TO,
    [CFG_PU_FILL_OPEN] = V5_PU_FILL_OPEN, [CFG_PU_SETTLE] = V5_PU_SETTLE, [CFG_LT_SP] = V5_LT_SP,
    [CFG_LT_BAND] = V5_LT_BAND, [CFG_LT_BAND_MIN] = V5_LT_BAND_MIN, [CFG_LT_FILL_OPEN] = V5_LT_FILL_OPEN,
    [CFG_LT_PULSE] = V5_LT_PULSE, [CFG_LT_SETTLE] = V5_LT_SETTLE, [CFG_SC_OPEN] = V5_SC_HOLD,
    [CFG_CK_READY] = V5_CK_READY, [CFG_CK_FAULT] = NO_SLOT, [CFG_CK_SETTLE] = V5_CK_SETTLE,
    [CFG_CK_WAIT] = V5_CK_WAIT, [CFG_CK_VAC] = NO_SLOT, [CFG_CK_STALL] = NO_SLOT,
    [CFG_CK_VAC_LVL] = NO_SLOT, [CFG_CK_STALL_LVL] = NO_SLOT,
};

// Each setting's slot in a version 6 record: this order without the fault
// level, up to the valve switch wait.
static int v6_slot(int k)
{
    return k < CFG_CK_FAULT ? k : k == CFG_CK_FAULT || k > CFG_CK_WAIT ? NO_SLOT : k - 1;
}

/* Each version 5 slot's in a version 2 record: Pump to is version 2's Purge
 * pump to; the Low temp band (mbar) goes through band_from_mbar. Version
 * 2's other slots (0, 1, 2, 7, 8, 14 and 21) hold settings dropped since. */
static const uint8_t v2_slot[V5_N] = {
    [V5_PUMP_TO] = 4, [V5_PU_CYCLES] = 3, [V5_PU_FILL_TO] = 5,
    [V5_PU_FILL_OPEN] = 6, [V5_PU_SETTLE] = 22, [V5_LT_SP] = 9, [V5_LT_BAND] = 10, [V5_LT_BAND_MIN] = 10,
    [V5_LT_FILL_OPEN] = 11, [V5_LT_PULSE] = 12, [V5_LT_SETTLE] = 13, [V5_SC_FILL_TO] = 15,
    [V5_SC_HOLD] = 16, [V5_SC_SHUT_ABOVE] = 17, [V5_CK_READY] = 18, [V5_CK_SETTLE] = 19,
    [V5_CK_WAIT] = 20,
};

/* A Low temp band saved in mbar (versions 1 to 3): at that version's
 * factory value, the factory band and minimum; any other, the same band as
 * a minimum with the percent at 0. */
static void band_from_mbar(int32_t *v, int32_t mbar, int32_t factory_mbar)
{
    bool fac = mbar == factory_mbar;
    v[V5_LT_BAND] = fac ? keys[CFG_LT_BAND].def : 0;
    v[V5_LT_BAND_MIN] = fac ? keys[CFG_LT_BAND_MIN].def : mbar;
}

/* A version 1 to 4 record's settings, old, in version 5's slots and
 * meaning. Versions 2 to 4 hold Low temp settle in whole seconds.
 * Version 4: the same slots.
 * Version 3: the same slots up to the Low temp band, which it holds in mbar
 * (factory 5 mbar); the band minimum is version 5's slot 7, and the
 * settings after it one slot on.
 * Version 2: each setting from its version 2 slot. Purge settle at the
 * version 2 factory 10 s takes the factory value; the band's version 2
 * factory is 0.5 mbar.
 * Version 1 uses the same slots, with these differences: its Purge pump to
 * at its factory 0.100 mbar takes Pump to's factory value; slots 11 to 13 are the
 * Low temp P law (KP, crack, cap), of which the cap is the fill opening
 * (its factory 60 % takes the factory value) and pulse and settle take
 * their factory values; it has no Purge settle (slot 22) or Dark mode. */
static void to_v5(int32_t *v, const int32_t *old, uint32_t ver)
{
    if (ver == 4) {
        memcpy(v, old, V5_N * sizeof *v);
        v[V5_LT_SETTLE] *= 10;
        return;
    }
    if (ver == 3) {
        for (int k = 0; k < V5_N; k++)
            v[k] = k < V5_LT_BAND_MIN ? old[k] : old[k - 1];
        band_from_mbar(v, old[V5_LT_BAND], 5000);
        v[V5_LT_SETTLE] *= 10;
        return;
    }
    for (int k = 0; k < V5_N; k++)
        v[k] = old[v2_slot[k]];
    band_from_mbar(v, old[10], 500);
    if (v[V5_PU_SETTLE] == 10)
        v[V5_PU_SETTLE] = keys[CFG_PU_SETTLE].def;
    v[V5_LT_SETTLE] *= 10;
    if (ver != 1)
        return;
    if (v[V5_PUMP_TO] == 100)
        v[V5_PUMP_TO] = keys[CFG_PUMP_TO].def;
    v[V5_LT_FILL_OPEN] = old[13] == 600 ? keys[CFG_LT_FILL_OPEN].def : old[13];
    v[V5_LT_PULSE] = keys[CFG_LT_PULSE].def;
    v[V5_LT_SETTLE] = keys[CFG_LT_SETTLE].def;
    v[V5_PU_SETTLE] = keys[CFG_PU_SETTLE].def;
}

// Each setting's slot in a version 7 record: this order without the two
// alarm levels at its end.
static int v7_slot(int k)
{
    return k <= CFG_CK_STALL ? k : NO_SLOT;
}

// A version 1 to 7 record in this version's meaning. The settings new in
// version 7 take their factory values: the vacuum and pump-down alarm
// times, and the fault level, or the ready level if that is higher
// (pairs_why). Version 7's one fault level is both the pump line's and
// the pumped down alarm's level, and the pumping down alarm's when above
// its fixed 10 mbar: version 8 takes it as each, so each alarm acts the
// same (the pumping down level at 10 mbar or the fault level if higher).
static void convert(cfg_rec_t *r, uint32_t ver)
{
    int32_t old[CFG_SLOTS], v5[V5_N];
    memcpy(old, r->v, sizeof old);
    memset(r->v, 0, sizeof r->v);
    if (ver < 5)
        to_v5(v5, old, ver);
    else if (ver == 5)
        memcpy(v5, old, sizeof v5);
    for (int k = 0; k < CFG_N; k++) {
        int slot = ver == 7 ? v7_slot(k) : ver == 6 ? v6_slot(k) : v5_slot[k];
        r->v[k] = slot == NO_SLOT ? keys[k].def : ver >= 6 ? old[slot] : v5[slot];
    }
    if (r->v[CFG_CK_FAULT] < r->v[CFG_CK_READY])
        r->v[CFG_CK_FAULT] = r->v[CFG_CK_READY];
    r->v[CFG_CK_VAC_LVL] = r->v[CFG_CK_FAULT];
    r->v[CFG_CK_STALL_LVL] = r->v[CFG_CK_FAULT] > 10000 ? r->v[CFG_CK_FAULT] : 10000;
    if (ver == 1)
        r->dark = 0;
}

// Purge settle and Low temp settle take 1 s at the least. A record holding
// less loads with 1 s in its place; the start-up says so.
static bool settle_up[2];
static void settle_min(cfg_rec_t *r, int i)
{
    static const cfg_key_t k2[2] = { CFG_PU_SETTLE, CFG_LT_SETTLE };
    settle_up[i] = false;
    for (int j = 0; j < 2; j++)
        if (r->v[k2[j]] >= 0 && r->v[k2[j]] < keys[k2[j]].lo) {
            r->v[k2[j]] = keys[k2[j]].lo;
            settle_up[i] = true;
        }
}

// For store.c: a record whose CRC is right. Its texts are ended first. The
// store hands an older layout over as the present version, so the version
// a sector holds is read from the flash itself.
static const char *values_check(const void *rec)
{
    cfg_rec_t *r = (cfg_rec_t *)rec;
    int i = r == &slot[1] ? 1 : 0;
    uint32_t ver = CFG_VERSION;
    extflash_read(st.addr[i] + offsetof(cfg_rec_t, version), &ver, sizeof ver);
    slot_ver[i] = ver;
    if (ver < CFG_VERSION)
        convert(r, ver);
    settle_min(r, i);
    r->name[sizeof r->name - 1] = '\0';
    r->saved_at[sizeof r->saved_at - 1] = '\0';
    return values_why(r);
}

// What the live settings count as unsaved against.
static const cfg_rec_t *base(void)
{
    return newest >= 0 ? &slot[newest] : &factory;
}

// Counts the settings in live differing from b.
static int diff(const cfg_rec_t *a, const cfg_rec_t *b)
{
    int count = 0;
    for (int k = 0; k < CFG_N; k++)
        count += a->v[k] != b->v[k];
    count += strcmp(a->name, b->name) != 0;
    count += a->net_ip != b->net_ip || a->net_mask != b->net_mask;
    count += a->remote != b->remote;
    count += a->dark != b->dark;
    count += a->reeds_off != b->reeds_off;
    count += a->pt1_model != b->pt1_model;
    return count;
}

int cfg_unsaved(void)
{
    capture(&scratch);
    return diff(&scratch, base());
}

// Puts a checked record in use.
static void apply(const cfg_rec_t *r)
{
    memcpy(live, r->v, sizeof live);
    lv_strlcpy(cname, r->name, sizeof cname);
    net_ip = r->net_ip;
    net_mask = r->net_mask;
    if ((r->remote != 0) != remote_on) {
        remote_on = r->remote != 0;
        events_add("NET", remote_on ? "Network control on (settings loaded)" : "Network control off (settings loaded)");
    }
    dark_on = r->dark != 0;
    if ((r->reeds_off != 0) != reeds_off) {
        reeds_off = r->reeds_off != 0;
        events_add("IO", reeds_off ? "Valve switches disabled (settings loaded): the pump valve taken as commanded"
                                   : "Valve switches in use (settings loaded)");
    }
    if (r->pt1_model != pt1_model) {
        pt1_model = (cfg_pt1_t)r->pt1_model;
        events_add("IO", "Sample space gauge %s: %s (settings loaded)", cfg_pt1_tag(pt1_model), cfg_pt1_name(pt1_model));
        io_pt1_rpt(pt1_model == CFG_PT1_RPT200);
        io_pt1_d(pt1_model == CFG_PT1_PCR280_D);
    }
}

/* --------------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------------ */
void cfg_init(void)
{
    for (int k = 0; k < CFG_N; k++)
        live[k] = keys[k].def;
    purged = false;
    lv_strlcpy(cname, FACTORY_NAME, sizeof cname);
    net_ip = net_mask = 0;
    remote_on = false;
    dark_on = false;
    reeds_off = false;
    pt1_model = CFG_PT1_PCR280;
    capture(&factory);
    flash_ok = extflash_init();
    if (!flash_ok) {
        events_add("CFG", "Serial flash not found, factory defaults");
        return;
    }
    store_scan(&st);
    for (int i = 0; i < 2; i++)
        if (st.why[i] && st.why[i] != STORE_EMPTY)
            events_add("CFG", "Saved record not used (slot %c): %s", store_letter(i), st.why[i]);
    if (newest < 0) {
        net_boot_ip = net_boot_mask = 0;
        events_add("CFG", "No saved settings, factory defaults");
        return;
    }
    apply(&slot[newest]);
    net_boot_ip = net_ip;
    net_boot_mask = net_mask;
    events_add("CFG", "Settings saved %s loaded (slot %c)", when(&slot[newest]), store_letter(newest));
    if (slot_ver[newest] == 1)
        events_add("CFG", "Version 1 record: Low temp opening from the cap; pulse, settle times at factory");
    if (slot_ver[newest] < 6)
        events_add("CFG", "Version %lu record: Sample change opening from its hold opening", (unsigned long)slot_ver[newest]);
    if (slot_ver[newest] < 7) {
        char a[16];
        events_add("CFG", "Version %lu record: Fault level %s mbar", (unsigned long)slot_ver[newest],
                   gauge_text(a, sizeof a, (float)live[CFG_CK_FAULT] / 1000.0f));
    }
    if (slot_ver[newest] < CFG_VERSION) {
        char a[16], b[16];
        events_add("CFG", "Version %lu record: pumped down level %s mbar, pumping down %s mbar",
                   (unsigned long)slot_ver[newest], gauge_text(a, sizeof a, (float)live[CFG_CK_VAC_LVL] / 1000.0f),
                   gauge_text(b, sizeof b, (float)live[CFG_CK_STALL_LVL] / 1000.0f));
    }
    if (settle_up[newest])
        events_add("CFG", "Settle under 1 s in the saved settings: 1 s in use");
}

// Writes the record in cand as the next rev. why is for the screens.
static bool write_cand(const char *what, const char **why)
{
    if (!flash_ok) {
        *why = "serial flash not found, nothing saved";
        return false;
    }
    if (values_why(&cand) != NULL) {
        *why = "a value is out of range, nothing saved";
        return false;
    }
    lv_strlcpy(cand.saved_at, rtclock_iso(), sizeof cand.saved_at);
    int t;
    if (!store_write(&st, &cand, &t)) {
        events_add("CFG", "Save failed (slot %c), nothing saved", store_letter(t));
        *why = "flash write failed, nothing saved";
        return false;
    }
    if (what)
        events_add("CFG", "%s saved %s (slot %c)", what, when(&cand), store_letter(t));
    return true;
}

static const cfg_rec_t *source(cfg_from_t from)
{
    switch (from) {
    case CFG_FROM_LIVE:    capture(&scratch); return &scratch;
    case CFG_FROM_SAVED:   return newest >= 0 ? &slot[newest] : NULL;
    case CFG_FROM_BASE:    return base();
    case CFG_FROM_FACTORY: return &factory;
    }
    return NULL;
}

int32_t cfg_get(cfg_key_t k)
{
    return (int)k >= 0 && k < CFG_N ? live[k] : 0;
}

bool cfg_value(cfg_from_t from, cfg_key_t k, int32_t *v)
{
    // k from the simulator's test hook can be anything: no key, no value.
    if ((int)k < 0 || k >= CFG_N)
        return false;
    const cfg_rec_t *r = source(from);
    if (!r)
        return false;
    *v = r->v[k];
    return true;
}

bool cfg_rev(cfg_from_t from, uint32_t *rev, const char **saved_at)
{
    const cfg_rec_t *r = from == CFG_FROM_SAVED ? source(from) : NULL;
    if (!r)
        return false;
    *rev = r->rev;
    *saved_at = r->saved_at;
    return true;
}

void cfg_range(cfg_key_t k, int32_t *lo, int32_t *hi)
{
    *lo = 0;
    *hi = 0;
    if ((int)k >= 0 && k < CFG_N) {
        *lo = keys[k].lo;
        *hi = keys[k].hi;
    }
}

const char *cfg_key_name(cfg_key_t k)
{
    return (int)k >= 0 && k < CFG_N ? keys[k].name : "";
}

// The live values with v[k] for each set[k], checked together, into cand.
static bool candidate(const int32_t v[CFG_N], const bool set[CFG_N], const char **why)
{
    capture(&cand);
    for (int k = 0; k < CFG_N; k++) {
        if (!set[k])
            continue;
        if (v[k] < keys[k].lo || v[k] > keys[k].hi) {
            *why = "a value is out of range, nothing changed";
            return false;
        }
        cand.v[k] = v[k];
    }
    if ((*why = pairs_why(cand.v)) != NULL)
        return false;
    if (values_why(&cand)) {
        *why = "a value is out of range, nothing changed";
        return false;
    }
    return true;
}

bool cfg_save_with(const int32_t v[CFG_N], const bool set[CFG_N], const char **why)
{
    if (!candidate(v, set, why))
        return false;
    // Written first, then put in use: a failed write changes nothing.
    if (!write_cand("Settings", why))
        return false;
    apply(&cand);
    return true;
}

bool cfg_apply_with(const int32_t v[CFG_N], const bool set[CFG_N], const char **why)
{
    if (!candidate(v, set, why))
        return false;
    apply(&cand);
    return true;
}

const char *cfg_undo_why(void)
{
    return NULL;   // the sequences read the settings live: Undo can run in any mode
}

bool cfg_undo(const char **why)
{
    if ((*why = cfg_undo_why()) != NULL)
        return false;
    apply(base());
    events_add("CFG", newest >= 0 ? "Undo: settings saved %s back in use" : "Undo: start-up settings back in use",
               when(base()));
    return true;
}

bool cfg_reset_factory(const char **why)
{
    if (seq_mode() != SEQ_IDLE) {
        *why = "Go to Idle first";
        return false;
    }
    capture(&cand);   // Purged, the name, the address, Network control, Dark mode and the sample space gauge's model stay
    memcpy(cand.v, factory.v, sizeof cand.v);
    cand.reeds_off = 0;   // the valve switches in use, a pump setting
    if (!write_cand(NULL, why))
        return false;
    apply(&cand);
    events_add("CFG", "Reset to factory: mode and pump settings, valve switches in use");
    return true;
}

// The record as last saved, with what is saved at once (the setpoint from
// the text port, the Purge cycles from the Mode page, the system settings)
// changed in cand.
static void cand_base(void)
{
    cand = *base();
    cand.magic = CFG_MAGIC;
    cand.version = CFG_VERSION;
    cand.size = sizeof cand;
    cand.purged = 0;
}

bool cfg_purged(void) { return purged; }

void cfg_set_purged(bool on) { purged = on; }

bool cfg_set_setpoint(int32_t mmbar, const char **why)
{
    if (mmbar < keys[CFG_LT_SP].lo || mmbar > keys[CFG_LT_SP].hi) {
        *why = "Outside 0.1 to 100 mbar";
        return false;
    }
    if (mmbar <= live[CFG_LT_BAND_MIN] || mmbar <= base()->v[CFG_LT_BAND_MIN]) {
        *why = "Setpoint must be above Band min";
        return false;
    }
    cand_base();
    cand.v[CFG_LT_SP] = mmbar;
    if (!write_cand(NULL, why))
        return false;
    live[CFG_LT_SP] = mmbar;
    return true;
}

bool cfg_set_cycles(int32_t n, const char **why)
{
    if (n < keys[CFG_PU_CYCLES].lo || n > keys[CFG_PU_CYCLES].hi) {
        *why = "Outside 1 to 10";
        return false;
    }
    cand_base();
    cand.v[CFG_PU_CYCLES] = n;
    if (!write_cand(NULL, why))
        return false;
    live[CFG_PU_CYCLES] = n;
    return true;
}

bool cfg_set_sc_open(int32_t pm, const char **why)
{
    if (pm < keys[CFG_SC_OPEN].lo || pm > keys[CFG_SC_OPEN].hi) {
        *why = "Outside 0 to 100 %";
        return false;
    }
    cand_base();
    cand.v[CFG_SC_OPEN] = pm;
    if (!write_cand(NULL, why))
        return false;
    live[CFG_SC_OPEN] = pm;
    return true;
}

bool cfg_save_system(const char **why)
{
    cand_base();
    lv_strlcpy(cand.name, cname, sizeof cand.name);
    cand.net_ip = net_ip;
    cand.net_mask = net_mask;
    cand.remote = remote_on;
    cand.dark = dark_on;
    cand.reeds_off = reeds_off;
    cand.pt1_model = (uint8_t)pt1_model;
    return write_cand("System settings", why);
}

/* --------------------------------------------------------------------------
 * Name, address, Network control
 * ------------------------------------------------------------------------ */
bool cfg_name_ok(const char *n)
{
    for (size_t i = 0; i <= CFG_NAME_LEN; i++) {
        if (n[i] == '\0')
            return true;
        if (n[i] < 0x20 || n[i] > 0x7E)
            return false;
    }
    return false;   // too long
}

const char *cfg_name(void) { return cname; }
const char *cfg_factory_name(void) { return FACTORY_NAME; }

bool cfg_set_name(const char *n, const char **why)
{
    if (!cfg_name_ok(n)) {
        *why = "name: up to 16 letters, digits, spaces or signs";
        return false;
    }
    lv_strlcpy(cname, n, sizeof cname);
    return true;
}

void cfg_net(uint32_t *ip, uint32_t *mask) { *ip = net_ip; *mask = net_mask; }

bool cfg_set_net(uint32_t ip, uint32_t mask, const char **why)
{
    if ((*why = netaddr_why(ip, mask)) != NULL)
        return false;
    net_ip = ip;
    net_mask = mask;
    return true;
}

// The address the link starts on (ethlink.h): the one loaded at start-up.
void ethlink_boot_addr(char ip[16], char mask[16])
{
    netaddr_boot(ip, mask, net_boot_ip, net_boot_mask);
}

bool cfg_net_restart_due(void) { return net_ip != net_boot_ip || net_mask != net_boot_mask; }

bool cfg_remote(void) { return remote_on; }

void cfg_set_remote(bool on)
{
    if (on == remote_on)
        return;
    remote_on = on;
    events_add("NET", on ? "Network control on (screen): the text port can set" :
                           "Network control off (screen): the text port can only read");
}

bool cfg_dark(void) { return dark_on; }

void cfg_set_dark(bool on) { dark_on = on; }

bool cfg_reeds_off(void) { return reeds_off; }

cfg_pt1_t cfg_pt1_model(void) { return pt1_model; }

const char *cfg_pt1_tag(cfg_pt1_t m)
{
    return m == CFG_PT1_RPT200 ? "PT-4" : m == CFG_PT1_PCR280_D ? "PT-2" : "PT-3";
}

const char *cfg_pt1_name(cfg_pt1_t m)
{
    return m == CFG_PT1_RPT200 ? "RPT 200 AR" : m == CFG_PT1_PCR280_D ? "PCR 280 direct" : "PCR 280 via OmniControl";
}

bool cfg_set_pt1_model(cfg_pt1_t m, const char **why)
{
    if (seq_mode() != SEQ_IDLE) {
        *why = "Go to Idle first";
        return false;
    }
    if (m >= CFG_PT1_N) {
        *why = "No such gauge";
        return false;
    }
    if (m == pt1_model)
        return true;
    pt1_model = m;
    events_add("IO", "Sample space gauge %s: %s (screen)", cfg_pt1_tag(m), cfg_pt1_name(m));
    io_pt1_rpt(m == CFG_PT1_RPT200);
    io_pt1_d(m == CFG_PT1_PCR280_D);
    return true;
}

bool cfg_set_reeds_off(bool on, const char **why)
{
    if (seq_mode() != SEQ_IDLE) {
        *why = "Go to Idle first";
        return false;
    }
    if (on == reeds_off)
        return true;
    reeds_off = on;
    events_add("IO", on ? "Valve switches disabled (screen): the pump valve taken as commanded" :
                          "Valve switches in use (screen)");
    return true;
}
