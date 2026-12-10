#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "rtclock.h"
#include "tick.h"
#include "uikit.h"


/* --------------------------------------------------------------------------
 * Fonts: tabular digits. Every digit takes the width of the widest, so a
 * right-aligned reading does not shift as it changes.
 * ------------------------------------------------------------------------ */
lv_font_t ui_num_12, ui_num_16, ui_num_26, ui_num_40;

static bool num_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter, uint32_t next)
{
    const lv_font_t *base = font->user_data;
    if (!base->get_glyph_dsc(base, dsc, letter, next))
        return false;
    if (letter >= '0' && letter <= '9') {
        int32_t widest = 0;
        lv_font_glyph_dsc_t d;
        for (uint32_t c = '0'; c <= '9'; c++)
            if (base->get_glyph_dsc(base, &d, c, 0) && d.adv_w > widest)
                widest = d.adv_w;
        dsc->ofs_x += (widest - dsc->adv_w) / 2;
        dsc->adv_w = widest;
    }
    return true;
}

static void num_font(lv_font_t *f, const lv_font_t *base)
{
    *f = *base;
    f->get_glyph_dsc = num_glyph_dsc;
    f->kerning = LV_FONT_KERNING_NONE;
    f->user_data = (void *)base;
}

/* --------------------------------------------------------------------------
 * Styles
 * ------------------------------------------------------------------------ */
#define UI_EDGE    UI_PICK(0xAEB9C4, 0x0B0F13)

bool ui_dark;   // the colour set (uikit.h)

static lv_style_t st_btn, st_btn_pr, st_btn_dis, st_act, st_act_pr, st_act_small,
                  st_dark, st_dark_pr, st_card, st_stop_op, st_stop_op_pr,
                  st_out, st_out_pr;
#define ST_DIS LV_STATE_USER_1   // greyed, still clickable so it can say why

static void styles_init(void)
{
    // Again on a change of colour set: reset first, so nothing is kept.
    static bool done;
    if (done) {
        lv_style_t *all[] = { &st_btn, &st_btn_pr, &st_btn_dis, &st_act, &st_act_pr, &st_act_small, &st_dark,
                              &st_dark_pr, &st_card, &st_stop_op, &st_stop_op_pr, &st_out, &st_out_pr };
        for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++)
            lv_style_reset(all[i]);
    }
    done = true;
    lv_style_init(&st_btn);
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_bg_color(&st_btn, UI_CARD);
    lv_style_set_radius(&st_btn, 6);
    lv_style_set_border_side(&st_btn, LV_BORDER_SIDE_BOTTOM);   // the raised edge
    lv_style_set_border_width(&st_btn, 2);
    lv_style_set_border_color(&st_btn, UI_EDGE);
    lv_style_set_text_color(&st_btn, UI_TEXT);
    lv_style_set_text_font(&st_btn, &ui_font_16);

    lv_style_init(&st_btn_pr);
    lv_style_set_bg_color(&st_btn_pr, UI_PRESS);
    lv_style_set_border_width(&st_btn_pr, 0);

    lv_style_init(&st_btn_dis);
    lv_style_set_bg_color(&st_btn_dis, UI_DIS_BG);
    lv_style_set_text_color(&st_btn_dis, UI_DIS_TX);
    lv_style_set_border_width(&st_btn_dis, 0);

    lv_style_init(&st_act);
    lv_style_set_bg_color(&st_act, UI_BLUE);
    lv_style_set_text_color(&st_act, lv_color_white());
    lv_style_set_border_width(&st_act, 0);
    lv_style_init(&st_act_pr);
    lv_style_set_bg_color(&st_act_pr, UI_PICK(0x24475F, 0x245780));
    lv_style_init(&st_act_small);
    lv_style_set_text_color(&st_act_small, UI_PICK(0xD5E2EC, 0xC8DCEC));

    // STOP, in every state and on every screen: white with a red edge and
    // a red word, which reads at an angle where a red fill washes out.
    lv_style_init(&st_stop_op);
    lv_style_set_bg_color(&st_stop_op, UI_CARD);
    lv_style_set_text_color(&st_stop_op, UI_FAULT);
    lv_style_set_border_side(&st_stop_op, LV_BORDER_SIDE_FULL);
    lv_style_set_border_width(&st_stop_op, 3);
    lv_style_set_border_color(&st_stop_op, UI_FAULT);
    lv_style_set_pad_all(&st_stop_op, -3);      // the word keeps its place
    lv_style_init(&st_stop_op_pr);
    lv_style_set_bg_color(&st_stop_op_pr, UI_PICK(0xF6D5D5, 0x3A1E21));

    // Switch to MANUAL in AUTO: Start AUTO's colours
    // the other way round, edged as STOP outside AUTO.
    lv_style_init(&st_out);
    lv_style_set_bg_color(&st_out, UI_CARD);
    lv_style_set_text_color(&st_out, UI_BLUE_INK);
    lv_style_set_border_side(&st_out, LV_BORDER_SIDE_FULL);
    lv_style_set_border_width(&st_out, 3);
    lv_style_set_border_color(&st_out, UI_BLUE_INK);
    lv_style_set_pad_all(&st_out, -3);      // the word keeps its place
    lv_style_init(&st_out_pr);
    lv_style_set_bg_color(&st_out_pr, UI_PICK(0xD5E2EC, 0x1F3A52));

    lv_style_init(&st_dark);
    lv_style_set_bg_color(&st_dark, UI_HEAD);
    lv_style_set_text_color(&st_dark, lv_color_white());
    lv_style_set_radius(&st_dark, 0);
    lv_style_set_border_width(&st_dark, 0);
    lv_style_init(&st_dark_pr);
    lv_style_set_bg_color(&st_dark_pr, UI_PICK(0x3C4856, 0x2A333C));

    lv_style_init(&st_card);
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_bg_color(&st_card, UI_CARD);
    lv_style_set_radius(&st_card, 6);
    lv_style_set_border_color(&st_card, UI_FAULT);   // alarm edge, width 0 until set
    lv_style_set_border_width(&st_card, 0);
}

void uikit_restyle(void)
{
    styles_init();
}

void uikit_init(void)
{
    num_font(&ui_num_12, &ui_font_12);
    num_font(&ui_num_16, &ui_font_16);
    num_font(&ui_num_26, &ui_font_26);
    num_font(&ui_num_40, &ui_font_40);
    styles_init();
}

lv_obj_t *ui_box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

lv_obj_t *ui_card(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *o = ui_box(parent);
    lv_obj_add_style(o, &st_card, 0);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

void ui_card_style(lv_obj_t *o)
{
    lv_obj_add_style(o, &st_card, 0);
}

lv_obj_t *ui_label(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, const lv_font_t *font,
                   lv_color_t color, lv_text_align_t align, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    if (w > 0) {
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    }
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, align, 0);
    lv_label_set_text(l, text);
    return l;
}

void ui_set_text(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text) != 0)
        lv_label_set_text(l, text);
}

void ui_set_color(lv_obj_t *o, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_text_color(o, LV_PART_MAIN), c))
        lv_obj_set_style_text_color(o, c, 0);
}

lv_obj_t *ui_info(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *caption)
{
    lv_obj_t *c = ui_card(parent, x, y, w, h);
    // 12 px inner padding, as the buttons (common HMI template).
    ui_label(c, 12, 7, w - 24, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, caption);
    // Proportional digits, as the setting cards, so one screen has one digit
    // spacing; a reading that ticks asks for the tabular ones (ui_tabular).
    return ui_label(c, 12, 24, w - 24, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
}

void ui_tabular(lv_obj_t *l)
{
    lv_obj_set_style_text_font(l, &ui_num_16, 0);
}

/* The chevron of everything that opens something, the same everywhere:
 * 12 px from the right edge, UI_CHEV, UI_IDLE when its button is greyed. */
lv_obj_t *ui_chev(lv_obj_t *parent)
{
    lv_obj_t *c = lv_label_create(parent);
    lv_obj_set_style_text_font(c, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(c, UI_CHEV, 0);
    lv_label_set_text(c, LV_SYMBOL_RIGHT);
    lv_obj_align(c, LV_ALIGN_RIGHT_MID, -(11 - lv_obj_get_style_border_width(parent, 0)), 0);
    return c;
}

const char *ui_date(char *buf, size_t n, const char *iso)
{
    // "YYYY-MM-DD HH:MM:SS" to "16/10/26 14:32" (DD/MM/YY).
    lv_snprintf(buf, n, "%.2s/%.2s/%.2s %.5s", iso + 8, iso + 5, iso + 2, iso + 11);
    return buf;
}

/* The clock against the tick, so an event's time keeps its second at
 * every redraw. The clock's whole second less the age in whole seconds
 * would flip by 1, since the two roll over at different moments. Instead
 * one offset from the tick to the time of day: taken where a second is
 * seen to begin (at most a poll late), raised to the latest such reading,
 * and taken afresh when a reading falls 0.5 s behind it (the clock set, or
 * drift). The product calls ui_clock_poll every 0.1 s. The tick is tick_ms, which does not
 * wrap (lv_tick_get wraps after 49.7 days, and 2^32 ms is not a whole
 * number of days). */
#define DAY_MS 86400000
static int32_t clk_off;         // ms of the day less tick_ms(), mod DAY_MS
static bool clk_have;
static int32_t clk_last = -1;   // the time of day last seen, s

static int32_t iso_tod(const char *iso)
{
    return ((iso[11] - '0') * 10 + iso[12] - '0') * 3600 + ((iso[14] - '0') * 10 + iso[15] - '0') * 60
           + (iso[17] - '0') * 10 + iso[18] - '0';
}

void ui_clock_poll(void)
{
    const char *iso = rtclock_iso();
    if (!iso[0]) {
        clk_have = false;
        clk_last = -1;
        return;
    }
    int32_t tod = iso_tod(iso);
    if (clk_last >= 0 && tod != clk_last) {
        int64_t c = ((int64_t)tod * 1000 - (int64_t)(tick_ms() % DAY_MS)) % DAY_MS;
        int32_t cand = (int32_t)(c < 0 ? c + DAY_MS : c);
        int32_t d = (int32_t)(((int64_t)cand - clk_off + DAY_MS + DAY_MS / 2) % DAY_MS) - DAY_MS / 2;
        if (!clk_have || d > 0 || d < -500)
            clk_off = cand;
        clk_have = true;
    }
    clk_last = tod;
}

// Days since 1970-01-01 of a date, and back (the usual civil-calendar sums).
static int32_t days_civil(int32_t y, int32_t m, int32_t d)
{
    y -= m <= 2;
    int32_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void civil_days(int32_t z, int32_t *y, int32_t *m, int32_t *d)
{
    z += 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
    int32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

// dated: the date on every time, today's included ("30/11/26 14:05:09").
static const char *when_fmt(char *buf, size_t n, uint64_t age_ms, bool dated)
{
    const char *iso = rtclock_iso();
    if (iso[0]) {
        ui_clock_poll();
        // ms into today now, by the offset (or, before a second has been seen
        // to begin, the clock's whole second)
        int64_t now = clk_have ? (int64_t)((tick_ms() + (uint64_t)clk_off) % DAY_MS) : (int64_t)iso_tod(iso) * 1000;
        int64_t e = now - (int64_t)age_ms;
        // Before today's midnight: its date, "15/11/26 23:15".
        int32_t days = e < 0 ? (int32_t)((-e + DAY_MS - 1) / DAY_MS) : 0;
        int32_t tod = (int32_t)((((e % DAY_MS) + DAY_MS) % DAY_MS) / 1000);
        if (days || dated) {
            int32_t y = atoi(iso), m = atoi(iso + 5), d = atoi(iso + 8);
            civil_days(days_civil(y, m, d) - days, &y, &m, &d);
            if (dated)
                lv_snprintf(buf, n, "%02ld/%02ld/%02ld %02ld:%02ld:%02ld", (long)d, (long)m, (long)(y % 100),
                            (long)(tod / 3600), (long)(tod / 60 % 60), (long)(tod % 60));
            else
                lv_snprintf(buf, n, "%02ld/%02ld/%02ld %02ld:%02ld", (long)d, (long)m, (long)(y % 100),
                            (long)(tod / 3600), (long)(tod / 60 % 60));
        } else
            lv_snprintf(buf, n, "%02ld:%02ld:%02ld", (long)(tod / 3600), (long)(tod / 60 % 60), (long)(tod % 60));
    } else {
        uint32_t t = (uint32_t)((tick_ms() - age_ms) / 1000);
        lv_snprintf(buf, n, "up %lu:%02lu:%02lu", (unsigned long)(t / 3600), (unsigned long)(t / 60 % 60),
                    (unsigned long)(t % 60));
    }
    return buf;
}

const char *ui_when(char *buf, size_t n, uint64_t age_ms)
{
    return when_fmt(buf, n, age_ms, false);
}

const char *ui_when_dated(char *buf, size_t n, uint64_t age_ms)
{
    return when_fmt(buf, n, age_ms, true);
}

const char *ui_fmt2(char *buf, size_t n, int64_t milli)
{
    bool neg = milli < 0;
    int64_t t = ((neg ? -milli : milli) + 5) / 10;
    lv_snprintf(buf, n, "%s%ld.%02ld", neg && t ? "-" : "", (long)(t / 100), (long)(t % 100));
    return buf;
}

const char *ui_fmt1(char *buf, size_t n, int64_t milli)
{
    bool neg = milli < 0;
    int64_t t = ((neg ? -milli : milli) + 50) / 100;
    lv_snprintf(buf, n, "%s%ld.%ld", neg && t ? "-" : "", (long)(t / 10), (long)(t % 10));
    return buf;
}

/* --------------------------------------------------------------------------
 * Buttons. Child 0 is the main label, then the chevron (nav only), then the
 * 12 px state line, made on first use (most buttons never have one).
 * ------------------------------------------------------------------------ */
#define BTN_NAV   LV_OBJ_FLAG_USER_1    // on the button
#define BTN_SMALL LV_OBJ_FLAG_USER_1    // on its state line
#define BTN_ICON  LV_OBJ_FLAG_USER_4    // on the button: an icon over the label (ui_btn_top)

lv_obj_t *ui_btn_small(lv_obj_t *b)
{
    uint32_t n = lv_obj_get_child_count(b);
    lv_obj_t *last = lv_obj_get_child(b, (int32_t)n - 1);
    return n > 1 && lv_obj_has_flag(last, BTN_SMALL) ? last : NULL;
}

static void btn_layout(lv_obj_t *b)
{
    lv_obj_t *main = lv_obj_get_child(b, 0), *small = ui_btn_small(b);
    if (lv_obj_has_flag(b, BTN_ICON)) {
        // The icon at the top, the label along the bottom.
        lv_obj_align(main, LV_ALIGN_BOTTOM_MID, 0, -5);
        return;
    }
    bool two = small && !lv_obj_has_flag(small, LV_OBJ_FLAG_HIDDEN);
    bool nav = lv_obj_has_flag(b, BTN_NAV);
    lv_align_t al = nav ? LV_ALIGN_LEFT_MID : LV_ALIGN_CENTER;
    int32_t x = nav ? 12 : 0;
    lv_obj_align(main, al, x, two ? -8 : 0);
    if (small)
        lv_obj_align(small, al, x, 10);
}

lv_obj_t *ui_btn(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                 ui_btn_kind_t kind, const char *text, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_add_style(b, &st_btn, 0);
    lv_obj_add_style(b, &st_btn_pr, LV_STATE_PRESSED);
    if (kind == UI_PRIMARY) {
        lv_obj_add_style(b, &st_act, 0);
        lv_obj_add_style(b, &st_act_pr, LV_STATE_PRESSED);
    } else if (kind == UI_DARK) {
        lv_obj_add_style(b, &st_dark, 0);
        lv_obj_add_style(b, &st_dark_pr, LV_STATE_PRESSED);
    }
    lv_obj_add_style(b, &st_btn_dis, ST_DIS);
    if (kind == UI_NAV)
        lv_obj_add_flag(b, BTN_NAV);
    if (kind == UI_PRIMARY)
        lv_obj_add_flag(b, LV_OBJ_FLAG_USER_2);   // its state line is light

    lv_obj_t *main = lv_label_create(b);
    lv_obj_set_width(main, w - (kind == UI_NAV ? 36 : 8));
    lv_obj_set_style_text_align(main, kind == UI_NAV || kind == UI_DARK ? LV_TEXT_ALIGN_LEFT
                                                                         : LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(main, text);
    if (kind == UI_NAV)
        ui_chev(b);
    btn_layout(b);
    if (cb)
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    return b;
}

void ui_btn_text(lv_obj_t *b, const char *text, const char *small)
{
    lv_obj_t *m = lv_obj_get_child(b, 0), *s = ui_btn_small(b);
    bool has = small && *small;
    ui_set_text(m, text);
    if (!s && !has)
        return;
    if (!s) {
        s = lv_label_create(b);
        lv_obj_add_flag(s, BTN_SMALL | LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(s, lv_obj_get_style_width(m, 0));
        lv_obj_set_style_text_align(s, lv_obj_get_style_text_align(m, 0), 0);
        lv_obj_set_style_text_font(s, &ui_font_12, 0);
        lv_obj_set_style_text_color(s, UI_MUTED, 0);
        if (lv_obj_has_flag(b, LV_OBJ_FLAG_USER_2))
            lv_obj_add_style(s, &st_act_small, 0);
    }
    bool had = !lv_obj_has_flag(s, LV_OBJ_FLAG_HIDDEN);
    ui_set_text(s, has ? small : "");
    if (had != has) {
        if (has) lv_obj_remove_flag(s, LV_OBJ_FLAG_HIDDEN);
        else     lv_obj_add_flag(s, LV_OBJ_FLAG_HIDDEN);
        btn_layout(b);
    }
}

void ui_btn_enable(lv_obj_t *b, bool on)
{
    if (on == !lv_obj_has_state(b, ST_DIS))
        return;
    if (on) lv_obj_remove_state(b, ST_DIS);
    else    lv_obj_add_state(b, ST_DIS);
    if (lv_obj_has_flag(b, BTN_NAV))   // the chevron has its own colour
        lv_obj_set_style_text_color(lv_obj_get_child(b, 1), on ? UI_CHEV : UI_IDLE, 0);
}

void ui_btn_primary(lv_obj_t *b, bool on)
{
    if (on == lv_obj_has_flag(b, LV_OBJ_FLAG_USER_2))
        return;
    if (on) {
        lv_obj_add_style(b, &st_act, 0);
        lv_obj_add_style(b, &st_act_pr, LV_STATE_PRESSED);
        lv_obj_add_flag(b, LV_OBJ_FLAG_USER_2);
    } else {
        lv_obj_remove_style(b, &st_act, 0);
        lv_obj_remove_style(b, &st_act_pr, LV_STATE_PRESSED);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_USER_2);
    }
}

void ui_btn_outline(lv_obj_t *b, bool on)
{
    if (on == lv_obj_has_flag(b, LV_OBJ_FLAG_USER_3))
        return;
    if (on) {
        lv_obj_add_style(b, &st_out, 0);
        lv_obj_add_style(b, &st_out_pr, LV_STATE_PRESSED);
        lv_obj_add_flag(b, LV_OBJ_FLAG_USER_3);
    } else {
        lv_obj_remove_style(b, &st_out, 0);
        lv_obj_remove_style(b, &st_out_pr, LV_STATE_PRESSED);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_USER_3);
    }
}

void ui_btn_blue(lv_obj_t *b, bool on)
{
    if (on) {
        lv_obj_add_style(b, &st_act, 0);
        lv_obj_add_style(b, &st_act_pr, LV_STATE_PRESSED);
    } else {
        lv_obj_remove_style(b, &st_act, 0);
        lv_obj_remove_style(b, &st_act_pr, LV_STATE_PRESSED);
    }
}

bool ui_btn_disabled(lv_event_t *e)
{
    return lv_obj_has_state(lv_event_get_current_target(e), ST_DIS);
}

void ui_btn_top(lv_obj_t *b, lv_obj_t *icon)
{
    lv_obj_add_flag(b, BTN_ICON);
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 5);
    btn_layout(b);
}

// STOP in its place on the bottom row: white, red edge, red word.
lv_obj_t *ui_btn_stop(lv_obj_t *parent, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_btn(parent, 361, 216, 109, 48, UI_SECONDARY, "STOP", cb, NULL);
    lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &ui_font_26, 0);
    lv_obj_add_style(b, &st_stop_op, 0);
    lv_obj_add_style(b, &st_stop_op_pr, LV_STATE_PRESSED);
    return b;
}

// Up and Down on a page that scrolls: a drawn 21 x 12 chevron with a
// 3 px stroke (common HMI template), in the button's text colour so it
// greys with the button. The font's arrows are 12 x 8.
static void arrow_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    bool up = lv_event_get_user_data(e) != NULL;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_obj_get_style_text_color(lv_obj_get_parent(o), LV_PART_MAIN);
    d.width = 3;
    d.round_start = d.round_end = 1;
    int32_t x = a.x1, y0 = a.y1 + (up ? 10 : 2), y1 = a.y1 + (up ? 2 : 10);
    d.p1.x = x + 2;  d.p1.y = y0; d.p2.x = x + 10; d.p2.y = y1;
    lv_draw_line(lv_event_get_layer(e), &d);
    d.p1.x = x + 18; d.p1.y = y0;
    lv_draw_line(lv_event_get_layer(e), &d);
}

void ui_btn_arrow(lv_obj_t *b, bool up)
{
    lv_label_set_text(lv_obj_get_child(b, 0), "");
    lv_obj_t *o = ui_box(b);
    lv_obj_set_size(o, 21, 12);
    lv_obj_align(o, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(o, arrow_draw, LV_EVENT_DRAW_MAIN, up ? (void *)1 : NULL);
}

void ui_show(lv_obj_t *o, bool on)
{
    if (on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
        return;
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// "2026-10-24 14:02:05" in a shared text (the settings events) reads
// "24/10/26 14:02" on the screen, as every other date there.
void ui_dates(char *t)
{
    for (char *p = t; strlen(p) >= 19; p++) {
        static const char form[] = "dddd-dd-dd dd:dd:dd";
        int i = 0;
        while (i < 19 && (form[i] == 'd' ? p[i] >= '0' && p[i] <= '9' : p[i] == form[i]))
            i++;
        if (i < 19)
            continue;
        char d[16];
        ui_date(d, sizeof d, p);   // 14 characters
        memcpy(p, d, 14);
        memmove(p + 14, p + 19, strlen(p + 19) + 1);
        p += 13;
    }
}

// The parts of a text between new lines and spaces, with "25.06 %" and
// "11 mV/V" as one part.
static bool unit_next(const char *s)
{
    static const char *const u[] = { "%", "mb", "mB", "mbar", "mV/V", "V", "s", "min", "st/s", "steps", "step", "turns", "h" };
    for (unsigned i = 0; i < sizeof u / sizeof u[0]; i++) {
        size_t n = strlen(u[i]);
        if (strncmp(s, u[i], n) == 0 && (s[n] == '\0' || strchr(" .,:;)\n", s[n])))
            return true;
    }
    return false;
}

void ui_wrap(char *t, const lv_font_t *font, int32_t w)
{
    char *ls = t, *lb = NULL;   // the line's start, its last space that may break
    for (char *p = t;; p++) {
        bool end = *p == '\0', nl = *p == '\n';
        bool sp = *p == ' ' && !(p > t && p[-1] >= '0' && p[-1] <= '9' && unit_next(p + 1));
        if (!end && !nl && !sp)
            continue;
        char c = *p;
        *p = '\0';
        lv_point_t sz;
        lv_text_get_size(&sz, ls, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        *p = c;
        if (sz.x > w && lb) {
            *lb = '\n';
            ls = lb + 1;
            lb = NULL;
        }
        if (end)
            break;
        if (nl) {
            ls = p + 1;
            lb = NULL;
        } else {
            lb = p;
        }
    }
}

/* --------------------------------------------------------------------------
 * Screens
 * ------------------------------------------------------------------------ */
lv_obj_t *ui_screen_new(void)
{
    lv_obj_t *s = lv_obj_create(NULL);
    lv_obj_remove_style_all(s);
    lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s, UI_BG, 0);
    lv_obj_set_style_text_font(s, &ui_font_16, 0);
    lv_obj_set_style_text_color(s, UI_TEXT, 0);
    return s;
}
