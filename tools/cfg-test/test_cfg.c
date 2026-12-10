/*
 * PC test of the settings record (firmware/app/cfg.c over lib/store) against
 * a serial flash held in RAM. Run with run.sh; -v prints the events.
 *
 * Covers: the factory settings on a blank flash; a save and a restart, with
 * the record's place, magic, version and size in the flash; the two sectors
 * used in turn; values refused as a whole; Undo and Reset to factory; the
 * system settings; each older record in simulator/tests/fixtures (versions
 * 1 to 7) converted to the current record; and a corrupt record, which
 * falls back to the older good record or to the factory settings.
 */
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "cfg.h"
#include "seq.h"
#include "io.h"
#include "netaddr.h"

#ifndef FIXTURES
#error "FIXTURES: the folder of the saved records (run.sh sets it)"
#endif

/* The record in the flash (cfg.c): two 4 KB sectors, 220 bytes each. */
#define ADDR_A   0x7EA000u
#define ADDR_B   0x7EB000u
#define REC_SIZE 220u
#define VERSION  8u
#define OFF_V    16u    // the settings, 32 slots of 4 bytes

/* cfg.c's neighbours */
static seq_mode_t mode = SEQ_IDLE;
seq_mode_t seq_mode(void) { return mode; }
static io_state_t io = { .started = true, .aio_ok = true, .dio_ok = true };
const io_state_t *io_state(void) { return &io; }
void io_pt1_rpt(bool on) { io.pt1_rpt = on; }
void io_pt1_d(bool on) { io.pt1_d = on; }

/* The factory settings, as the operation manual's tables give them. */
static const int32_t factory[CFG_N] = {
    [CFG_PUMP_TO] = 20,          // 0.02 mb
    [CFG_PU_CYCLES] = 3,
    [CFG_PU_FILL_TO] = 900000,   // 900 mb
    [CFG_PU_FILL_OPEN] = 1000,   // 100 %
    [CFG_PU_SETTLE] = 5,         // s
    [CFG_LT_SP] = 10000,         // 10 mb
    [CFG_LT_BAND] = 100,         // 10 %
    [CFG_LT_BAND_MIN] = 5000,    // 5 mb
    [CFG_LT_FILL_OPEN] = 200,    // 20 %
    [CFG_LT_PULSE] = 4,          // 0.4 s
    [CFG_LT_SETTLE] = 50,        // 5 s
    [CFG_SC_OPEN] = 500,         // 50 %
    [CFG_CK_READY] = 100,        // 0.1 mb
    [CFG_CK_FAULT] = 1000,       // 1 mb
    [CFG_CK_SETTLE] = 30,        // s
    [CFG_CK_WAIT] = 5,           // s
    [CFG_CK_VAC] = 60,           // s
    [CFG_CK_STALL] = 120,        // s
    [CFG_CK_VAC_LVL] = 1000,     // 1 mb
    [CFG_CK_STALL_LVL] = 10000,  // 10 mb
};

static uint32_t rd32(uint32_t a)
{
    return host_flash[a] | host_flash[a + 1] << 8 | host_flash[a + 2] << 16 | (uint32_t)host_flash[a + 3] << 24;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

// CRC-32 (IEEE), as the record's last field holds it over the rest.
static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}

// A restart: the settings read from the flash again.
static void restart(void)
{
    host_events_clear();
    cfg_init();
}

// The number of settings in use differing from want[].
static int differ(const int32_t want[CFG_N])
{
    int n = 0;
    for (int k = 0; k < CFG_N; k++)
        if (cfg_get((cfg_key_t)k) != want[k]) {
            printf("  %s is %ld, expected %ld\n", cfg_key_name((cfg_key_t)k), (long)cfg_get((cfg_key_t)k), (long)want[k]);
            n++;
        }
    return n;
}

// Saves one setting from the screens.
static bool save1(cfg_key_t k, int32_t val, const char **why)
{
    int32_t v[CFG_N] = { 0 };
    bool set[CFG_N] = { false };
    v[k] = val;
    set[k] = true;
    return cfg_save_with(v, set, why);
}

// A fixture file (base64) into buf; the number of bytes.
static size_t fixture(int ver, uint8_t *buf, size_t max)
{
    char path[512];
    snprintf(path, sizeof path, "%s/cfg-v%d.b64", FIXTURES, ver);
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("FAIL cannot open %s\n", path);
        exit(1);
    }
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0, c;
    while ((c = fgetc(f)) != EOF && c != '=') {
        int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 :
                c == '+' ? 62 : c == '/' ? 63 : -1;
        if (d < 0)
            continue;
        acc = acc << 6 | (uint32_t)d;
        bits += 6;
        if (bits >= 8 && n < max) {
            bits -= 8;
            buf[n++] = (uint8_t)(acc >> bits);
        }
    }
    fclose(f);
    return n;
}

// A blank flash with rec at sector A, then a restart.
static void boot_with(const uint8_t *rec, size_t n)
{
    host_flash_blank();
    memcpy(host_flash + ADDR_A, rec, n);
    restart();
}

// A record with one setting slot changed and its CRC made good again.
static void patch(uint8_t *rec, int slot, int32_t val)
{
    wr32(rec + OFF_V + 4u * (unsigned)slot, (uint32_t)val);
    wr32(rec + REC_SIZE - 4, crc32(rec, REC_SIZE - 4));
}

static void test_factory(void)
{
    host_flash_blank();
    restart();
    CHECK(differ(factory) == 0);
    CHECK(host_event("CFG No saved settings, factory defaults"));
    CHECK(cfg_unsaved() == 0);
    CHECK(!cfg_purged());
    CHECK(strcmp(cfg_name(), "xGC") == 0);
    CHECK(!cfg_remote() && !cfg_dark() && !cfg_reeds_off());
    CHECK(cfg_pt1_model() == CFG_PT1_PCR280);
    uint32_t ip = 1, mask = 1;
    cfg_net(&ip, &mask);
    CHECK(ip == 0 && mask == 0);
    int32_t v;
    CHECK(!cfg_value(CFG_FROM_SAVED, CFG_LT_SP, &v));
    for (int k = 0; k < CFG_N; k++) {
        int32_t lo, hi;
        cfg_range((cfg_key_t)k, &lo, &hi);
        CHECK(lo <= factory[k] && factory[k] <= hi);
        CHECK(cfg_value(CFG_FROM_FACTORY, (cfg_key_t)k, &v) && v == factory[k]);
    }
    // Nothing is written until a save.
    CHECK(rd32(ADDR_A) == 0xFFFFFFFFu && rd32(ADDR_B) == 0xFFFFFFFFu);
}

static void test_save_load(void)
{
    const char *why = NULL;
    int32_t want[CFG_N];
    memcpy(want, factory, sizeof want);
    host_flash_blank();
    restart();

    // A save from the screens: several settings at once.
    int32_t v[CFG_N] = { 0 };
    bool set[CFG_N] = { false };
    v[CFG_PUMP_TO] = want[CFG_PUMP_TO] = 50;            set[CFG_PUMP_TO] = true;
    v[CFG_LT_SP] = want[CFG_LT_SP] = 20000;             set[CFG_LT_SP] = true;
    v[CFG_CK_WAIT] = want[CFG_CK_WAIT] = 8;             set[CFG_CK_WAIT] = true;
    v[CFG_CK_STALL_LVL] = want[CFG_CK_STALL_LVL] = 20000; set[CFG_CK_STALL_LVL] = true;
    CHECK(cfg_save_with(v, set, &why));
    CHECK(differ(want) == 0 && cfg_unsaved() == 0);
    CHECK(host_event("CFG Settings saved 2026-01-01 00:00:00 (slot A)"));
    // The record in the flash: sector A, the magic "GXCS", version 8, 220
    // bytes, rev 1, a good CRC; sector B blank.
    CHECK(memcmp(host_flash + ADDR_A, "GXCS", 4) == 0);
    CHECK(rd32(ADDR_A + 4) == VERSION && rd32(ADDR_A + 8) == REC_SIZE && rd32(ADDR_A + 12) == 1);
    CHECK(rd32(ADDR_A + REC_SIZE - 4) == crc32(host_flash + ADDR_A, REC_SIZE - 4));
    CHECK((int32_t)rd32(ADDR_A + OFF_V + 4 * CFG_LT_SP) == 20000);
    CHECK(rd32(ADDR_B) == 0xFFFFFFFFu);
    uint32_t rev = 0;
    const char *at = NULL;
    CHECK(cfg_rev(CFG_FROM_SAVED, &rev, &at) && rev == 1 && strcmp(at, "2026-01-01 00:00:00") == 0);

    // A restart loads it.
    restart();
    CHECK(differ(want) == 0 && cfg_unsaved() == 0);
    CHECK(host_event("CFG Settings saved 2026-01-01 00:00:00 loaded (slot A)"));

    // The next save goes to sector B as rev 2 and leaves sector A.
    want[CFG_PU_CYCLES] = 5;
    CHECK(save1(CFG_PU_CYCLES, 5, &why));
    CHECK(rd32(ADDR_B + 4) == VERSION && rd32(ADDR_B + 12) == 2 && rd32(ADDR_A + 12) == 1);
    restart();
    CHECK(differ(want) == 0);
    CHECK(host_event("loaded (slot B)"));
    // The third goes back to sector A as rev 3.
    want[CFG_PU_CYCLES] = 6;
    CHECK(save1(CFG_PU_CYCLES, 6, &why));
    CHECK(rd32(ADDR_A + 12) == 3 && rd32(ADDR_B + 12) == 2);
    restart();
    CHECK(differ(want) == 0 && host_event("loaded (slot A)"));

    // A value outside its range, or a pair that cannot work, is refused as
    // a whole: nothing in use changes and nothing is written.
    memset(set, 0, sizeof set);
    v[CFG_PUMP_TO] = 30;      set[CFG_PUMP_TO] = true;
    v[CFG_CK_WAIT] = 31;      set[CFG_CK_WAIT] = true;    // 1 to 30 s
    CHECK(!cfg_save_with(v, set, &why) && why != NULL);
    CHECK(differ(want) == 0 && rd32(ADDR_A + 12) == 3 && rd32(ADDR_B + 12) == 2);
    CHECK(!save1(CFG_LT_BAND_MIN, want[CFG_LT_SP], &why) && strcmp(why, "Band min must be below Setpoint") == 0);
    CHECK(!save1(CFG_CK_FAULT, want[CFG_CK_READY] - 1, &why) && strcmp(why, "Pump line alarm under the Ready level") == 0);
    CHECK(differ(want) == 0);
    for (int k = 0; k < CFG_N; k++) {
        int32_t lo, hi;
        cfg_range((cfg_key_t)k, &lo, &hi);
        CHECK(!save1((cfg_key_t)k, lo - 1, &why));
        CHECK(!save1((cfg_key_t)k, hi + 1, &why));
    }
    CHECK(differ(want) == 0 && rd32(ADDR_A + 12) == 3 && rd32(ADDR_B + 12) == 2);

    // A value in use and not saved: counted, gone after a restart, and
    // Undo puts the saved one back.
    memset(set, 0, sizeof set);
    v[CFG_SC_OPEN] = 300;     set[CFG_SC_OPEN] = true;
    CHECK(cfg_apply_with(v, set, &why) && cfg_get(CFG_SC_OPEN) == 300 && cfg_unsaved() == 1);
    CHECK(cfg_undo(&why) && cfg_get(CFG_SC_OPEN) == want[CFG_SC_OPEN] && cfg_unsaved() == 0);
    CHECK(cfg_apply_with(v, set, &why) && cfg_unsaved() == 1);
    restart();
    CHECK(differ(want) == 0 && cfg_unsaved() == 0);

    // The settings saved at once: the setpoint, the cycles, the flow.
    CHECK(cfg_set_setpoint(15000, &why) && cfg_set_cycles(2, &why) && cfg_set_sc_open(250, &why));
    CHECK(!cfg_set_setpoint(want[CFG_LT_BAND_MIN], &why) && !cfg_set_cycles(11, &why) && !cfg_set_sc_open(1001, &why));
    want[CFG_LT_SP] = 15000;
    want[CFG_PU_CYCLES] = 2;
    want[CFG_SC_OPEN] = 250;
    restart();
    CHECK(differ(want) == 0);

    // The system settings.
    uint32_t ip = 0, mask = 0, ip2 = 0, mask2 = 0;
    CHECK(netaddr_parse("192.168.1.150", &ip) && netaddr_parse("255.255.255.0", &mask));
    CHECK(cfg_set_name("Cryostat 2", &why) && cfg_set_net(ip, mask, &why));
    CHECK(!cfg_set_name("A name of 17 char", &why) && !cfg_set_net(ip, 0x00FF00FFu, &why));
    cfg_set_remote(true);
    cfg_set_dark(true);
    CHECK(cfg_set_reeds_off(true, &why) && cfg_set_pt1_model(CFG_PT1_RPT200, &why));
    CHECK(cfg_net_restart_due() && cfg_unsaved() == 6);
    CHECK(cfg_save_system(&why) && cfg_unsaved() == 0);
    restart();
    cfg_net(&ip2, &mask2);
    CHECK(strcmp(cfg_name(), "Cryostat 2") == 0 && ip2 == ip && mask2 == mask && !cfg_net_restart_due());
    CHECK(cfg_remote() && cfg_dark() && cfg_reeds_off() && cfg_pt1_model() == CFG_PT1_RPT200 && io.pt1_rpt);
    CHECK(differ(want) == 0);
    // Purged is not kept.
    cfg_set_purged(true);
    CHECK(cfg_save_system(&why));
    restart();
    CHECK(!cfg_purged());

    // Reset to factory: only in Idle. The mode and check settings go to
    // factory and the valve switches are in use; the name, the address,
    // Network control, Dark mode and the gauge stay. It is saved.
    mode = SEQ_PURGE;
    CHECK(!cfg_reset_factory(&why) && strcmp(why, "Go to Idle first") == 0 && differ(want) == 0);
    CHECK(!cfg_set_reeds_off(false, &why) && !cfg_set_pt1_model(CFG_PT1_PCR280, &why));
    mode = SEQ_IDLE;
    CHECK(cfg_reset_factory(&why));
    CHECK(differ(factory) == 0 && !cfg_reeds_off());
    restart();
    CHECK(differ(factory) == 0 && !cfg_reeds_off());
    CHECK(strcmp(cfg_name(), "Cryostat 2") == 0 && cfg_remote() && cfg_dark() && cfg_pt1_model() == CFG_PT1_RPT200);
}

/* Each older record (simulator/tests/fixtures), what it must load as, and
 * the event it must give. Each was saved with every setting off its factory
 * value, except version 1 (Low temp band 0.8 mb, 2 cycles, the opening cap
 * 70 %). */
static const struct {
    int ver;
    int32_t want[CFG_N];
    const char *event;
} old[] = {
    { 1, { 20, 2, 900000, 1000, 5, 10000, 0, 800, 700, 4, 50, 500, 100, 1000, 30, 5, 60, 120, 1000, 10000 },
      "CFG Version 1 record: Low temp opening from the cap; pulse, settle times at factory" },
    { 2, { 30, 4, 800000, 900, 15, 12000, 0, 700, 300, 8, 900, 400, 150, 1000, 40, 6, 60, 120, 1000, 10000 },
      "CFG Version 2 record: Sample change opening from its hold opening" },
    { 3, { 30, 4, 800000, 900, 15, 12000, 0, 2000, 300, 8, 900, 400, 150, 1000, 40, 6, 60, 120, 1000, 10000 },
      "CFG Version 3 record: Sample change opening from its hold opening" },
    { 4, { 30, 4, 800000, 900, 15, 12000, 150, 2000, 300, 8, 70, 400, 150, 1000, 40, 6, 60, 120, 1000, 10000 },
      "CFG Version 4 record: Sample change opening from its hold opening" },
    { 5, { 30, 4, 800000, 900, 15, 12000, 150, 2000, 300, 8, 75, 400, 150, 1000, 40, 6, 60, 120, 1000, 10000 },
      "CFG Version 5 record: Sample change opening from its hold opening" },
    { 6, { 30, 4, 800000, 900, 1, 12000, 150, 2000, 300, 8, 10, 400, 150, 1000, 40, 6, 60, 120, 1000, 10000 },
      "CFG Version 6 record: Fault level 1.00 mbar" },
    { 7, { 30, 4, 800000, 900, 15, 12000, 150, 2000, 300, 8, 75, 400, 150, 2000, 40, 6, 60, 120, 2000, 10000 },
      "CFG Version 7 record: pumped down level 2.00 mbar, pumping down 10.0 mbar" },
};

static void test_old_records(void)
{
    static uint8_t rec[8192];
    const char *why = NULL;
    for (size_t i = 0; i < sizeof old / sizeof old[0]; i++) {
        int32_t want[CFG_N];
        memcpy(want, old[i].want, sizeof want);
        size_t n = fixture(old[i].ver, rec, sizeof rec);
        CHECK(n >= REC_SIZE);
        CHECK(memcmp(rec, "GXCS", 4) == 0 && rec[4] == old[i].ver && rec[8] == REC_SIZE);
        boot_with(rec, n);
        // Loaded and converted; its Purged is not taken.
        if (differ(want))
            printf("  (version %d record)\n", old[i].ver);
        CHECK(differ(want) == 0);
        CHECK(host_event("CFG Settings saved") && host_event("loaded (slot A)"));
        CHECK(!host_event("Saved record not used"));
        CHECK(host_event(old[i].event));
        CHECK(!cfg_purged());
        CHECK(cfg_unsaved() == 0);
        // The flash still holds the old record until a save; the save
        // writes the current version to the other sector, with the slots
        // past the settings 0.
        CHECK(rd32(ADDR_A + 4) == (uint32_t)old[i].ver);
        want[CFG_LT_BAND] = 120;
        CHECK(save1(CFG_LT_BAND, 120, &why));
        CHECK(rd32(ADDR_B + 4) == VERSION && rd32(ADDR_B + 8) == REC_SIZE);
        bool zero = true;
        for (unsigned k = CFG_N; k < 32; k++)
            zero = zero && rd32(ADDR_B + OFF_V + 4 * k) == 0;
        CHECK(zero);
        restart();
        CHECK(differ(want) == 0);
        CHECK(host_event("loaded (slot B)") && !host_event(" record: "));
    }

    // Version 2 with Purge settle and the Low temp band at that version's
    // factory values (10 s, 0.5 mb): they take the current factory values.
    fixture(2, rec, sizeof rec);
    patch(rec, 22, 10);
    patch(rec, 10, 500);
    boot_with(rec, REC_SIZE);
    CHECK(cfg_get(CFG_PU_SETTLE) == 5 && cfg_get(CFG_LT_BAND) == 100 && cfg_get(CFG_LT_BAND_MIN) == 5000 &&
          cfg_get(CFG_PUMP_TO) == 30);
    // Version 3 with the band at its factory 5 mb: the same.
    fixture(3, rec, sizeof rec);
    patch(rec, 6, 5000);
    boot_with(rec, REC_SIZE);
    CHECK(cfg_get(CFG_LT_BAND) == 100 && cfg_get(CFG_LT_BAND_MIN) == 5000 && cfg_get(CFG_CK_WAIT) == 6);
    // Version 6 with the Ready level at 5 mb, above the factory pump line
    // alarm level: the alarm level takes it, and the pumped down level.
    fixture(6, rec, sizeof rec);
    patch(rec, 12, 5000);
    boot_with(rec, REC_SIZE);
    CHECK(cfg_get(CFG_CK_READY) == 5000 && cfg_get(CFG_CK_FAULT) == 5000 && cfg_get(CFG_CK_VAC_LVL) == 5000 &&
          cfg_get(CFG_CK_STALL_LVL) == 10000);
    // Version 6 holds settles under 1 s: 1 s in use, and an event.
    fixture(6, rec, sizeof rec);
    boot_with(rec, REC_SIZE);
    CHECK(host_event("CFG Settle under 1 s in the saved settings: 1 s in use"));
    // Version 7 with its alarm level at 50 mb: every alarm level 50 mb.
    fixture(7, rec, sizeof rec);
    patch(rec, 13, 50000);
    boot_with(rec, REC_SIZE);
    CHECK(cfg_get(CFG_CK_FAULT) == 50000 && cfg_get(CFG_CK_VAC_LVL) == 50000 && cfg_get(CFG_CK_STALL_LVL) == 50000);
}

static void test_corrupt(void)
{
    const char *why = NULL;
    static uint8_t a[REC_SIZE], b[REC_SIZE];
    // Two good records: rev 1 in sector A (Pump to 0.05 mb), rev 2 in B
    // (Pump to 0.07 mb).
    host_flash_blank();
    restart();
    CHECK(save1(CFG_PUMP_TO, 50, &why) && save1(CFG_PUMP_TO, 70, &why));
    memcpy(a, host_flash + ADDR_A, REC_SIZE);
    memcpy(b, host_flash + ADDR_B, REC_SIZE);
    restart();
    CHECK(cfg_get(CFG_PUMP_TO) == 70);

    // One bit of the newest record wrong, in each part of it in turn: the
    // older record loads, and an event names the sector not used.
    static const unsigned at[] = { 0, 5, 9, 13, OFF_V, OFF_V + 4 * CFG_LT_SP, 150, 170, 200, REC_SIZE - 1 };
    for (size_t i = 0; i < sizeof at / sizeof at[0]; i++) {
        memcpy(host_flash + ADDR_B, b, REC_SIZE);
        host_flash[ADDR_B + at[i]] ^= 0x04;
        restart();
        CHECK(cfg_get(CFG_PUMP_TO) == 50);
        CHECK(host_event("CFG Saved record not used (slot B)") && host_event("loaded (slot A)"));
    }

    // Both records wrong: the factory settings, an event for each sector.
    memcpy(host_flash + ADDR_A, a, REC_SIZE);
    memcpy(host_flash + ADDR_B, b, REC_SIZE);
    host_flash[ADDR_A + 40] ^= 0x80;
    host_flash[ADDR_B + 40] ^= 0x80;
    restart();
    CHECK(differ(factory) == 0 && cfg_unsaved() == 0);
    CHECK(host_event("CFG Saved record not used (slot A)") && host_event("CFG Saved record not used (slot B)"));
    CHECK(host_event("CFG No saved settings, factory defaults"));
    int32_t v;
    CHECK(!cfg_value(CFG_FROM_SAVED, CFG_PUMP_TO, &v));

    // A record with a good CRC and a value outside its range: not used.
    host_flash_blank();
    memcpy(host_flash + ADDR_A, a, REC_SIZE);
    patch(host_flash + ADDR_A, CFG_CK_WAIT, 31);
    restart();
    CHECK(differ(factory) == 0 && host_event("CFG Saved record not used (slot A)"));
    // A good CRC and a version this firmware does not know: not used.
    memcpy(host_flash + ADDR_A, a, REC_SIZE);
    wr32(host_flash + ADDR_A + 4, VERSION + 1);
    wr32(host_flash + ADDR_A + REC_SIZE - 4, crc32(host_flash + ADDR_A, REC_SIZE - 4));
    restart();
    CHECK(differ(factory) == 0 && host_event("CFG Saved record not used (slot A)"));
    // Another magic: not used.
    memcpy(host_flash + ADDR_A, a, REC_SIZE);
    host_flash[ADDR_A] = 'X';
    restart();
    CHECK(differ(factory) == 0 && host_event("CFG No saved settings, factory defaults"));

    // A save after a corrupt record works and loads.
    CHECK(save1(CFG_PUMP_TO, 90, &why));
    restart();
    CHECK(cfg_get(CFG_PUMP_TO) == 90 && host_event("CFG Settings saved"));
}

int main(int argc, char **argv)
{
    host_verbose = argc > 1 && strcmp(argv[1], "-v") == 0;
    test_factory();
    test_save_load();
    test_old_records();
    test_corrupt();
    return host_result("Settings record");
}
