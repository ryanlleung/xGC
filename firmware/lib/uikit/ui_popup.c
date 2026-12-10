#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "fixed.h"
#include "uikit.h"

/* --------------------------------------------------------------------------
 * Popups over the page: keypad, questions, pick list and text page, on
 * 0,40 480x232 (the header and the bottom row's last column stay clear)
 * ------------------------------------------------------------------------ */
static lv_obj_t *overlay;
static int overlay_q;           // the popup needs an answer (ui_overlay_keep): what the product marked it
static bool kp_open;            // the popup is the keypad
static bool overlay_full;       // the popup uses the bottom row: the product hides its status strip
static char kp_head[40];        // the keypad's heading for the header: the title up to the comma
static bool overlay_ask;        // the popup is a question (ui_ask4, ui_dialog)
static uint32_t ask_at;         // when it opened
static lv_obj_t *overlay_new(void);


/* A tap on anything greyed round a popup closes it, as Back: the dimmed
 * page, and whatever the product greys round it (its status strip, its
 * header icons, which call ui_overlay_dismiss). Nothing is done and a
 * keypad's entry is dropped, as with Cancel. A question the product marked
 * with ui_overlay_keep stays until answered. */
// Not in a question's first second, so the second tap of a double tap on
// the button that opened it, landing outside its box, does not close it.
// Cancel and Back still close it at once.
#define ASK_GUARD_MS 1000
void ui_overlay_dismiss(void)
{
    if (overlay_ask && lv_tick_elaps(ask_at) < ASK_GUARD_MS)
        return;
    if (overlay && !overlay_q)
        ui_back();
}

static void dim_event(lv_event_t *e)
{
    (void)e;
    ui_overlay_dismiss();
}

bool ui_overlay_open(void) { return overlay != NULL; }
lv_obj_t *ui_overlay_obj(void) { return overlay; }
bool ui_overlay_is_full(void) { return overlay != NULL && overlay_full; }
void ui_overlay_keep(int q) { overlay_q = q; }
int ui_overlay_kept(void) { return overlay_q; }
bool ui_keypad_open(void) { return kp_open; }
const char *ui_keypad_head(void) { return kp_head; }

void ui_overlay_close(void)
{
    if (overlay) {
        lv_obj_delete(overlay);
        overlay = NULL;
        ui_refresh_soon();
    }
    overlay_q = 0;
    overlay_ask = false;
    overlay_full = false;
    kp_open = false;
}

lv_obj_t *ui_overlay_full(void)
{
    lv_obj_t *o = overlay_new();
    overlay_full = true;
    ui_frame_refresh();           // the strip goes now, not at the next refresh
    return o;
}

static lv_obj_t *overlay_new(void)
{
    ui_overlay_close();
    overlay = ui_box(ui_frame_screen());
    lv_obj_set_pos(overlay, 0, 40);
    lv_obj_set_size(overlay, 480, 232);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);   // nothing under it is touched
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(overlay, UI_BG, 0);
    return overlay;
}

// A popup over the page, dimmed: a tap on the page (outside the box)
// closes it (ui_overlay_dismiss).
static lv_obj_t *overlay_dim(void)
{
    lv_obj_t *o = overlay_new();
    lv_obj_set_style_bg_color(o, UI_PICK(0x28323C, 0x000000), 0);
    lv_obj_set_style_bg_opa(o, 140, 0);
    lv_obj_add_event_cb(o, dim_event, LV_EVENT_CLICKED, NULL);
    return o;
}

// The popup's box: a touch on it (its text, its edge) stays in it and
// does not reach the dimmed page round it.
lv_obj_t *ui_popup_box(lv_obj_t *o, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *box = ui_card(o, x, y, w, h);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    return box;
}

/* Keypad: a popup over the dimmed page, not a full screen, with the
 * present value small so it is not taken for the entry. The box is 343 x 216 on columns 1
 * to 3 (STOP stays beside it), filled with the page grey: title, range and
 * present value in small text on the left, the entry in a white blue-edged
 * field on the right, then the keys and Cancel, white as the buttons on a
 * page, and Set. The header keeps the keypad's title and Home. */
static struct {
    char entry[10];
    ui_kp_t k;
    lv_obj_t *value, *title, *info, *err, *live;
} kp;

static const char *fmt_dec(char *buf, size_t n, int64_t v, int dec)
{
    return fixed_fmt(buf, n, v, dec);
}

// The entry's height in its field: centred (the field is 48 high with a
// 2 px edge).
static void kp_value_place(void)
{
    const lv_font_t *f = lv_obj_get_style_text_font(kp.value, 0);
    int32_t lh = lv_font_get_line_height(f);
    lv_obj_set_y(kp.value, (44 - lh) / 2);
}

// The present value line: "Valve now 0.00 %" from "Valve, %", "Now 0.8 mb"
// from "Now, mb".
void ui_keypad_tick(void)
{
    char v[16], name[24], t[48];
    if (!kp.live || !kp.k.live_milli)
        return;
    if (kp.k.live_dec == 1) ui_fmt1(v, sizeof v, kp.k.live_milli());
    else                    ui_fmt2(v, sizeof v, kp.k.live_milli());
    lv_strlcpy(name, kp.k.live_label, sizeof name);
    char *comma = strstr(name, ", ");
    const char *unit = comma ? comma + 2 : "";
    if (comma) *comma = '\0';
    if (strcmp(name, "Now") == 0)
        lv_snprintf(t, sizeof t, "Now %s%s%s", v, *unit ? " " : "", unit);
    else
        lv_snprintf(t, sizeof t, "%s now %s%s%s", name, v, *unit ? " " : "", unit);
    ui_set_text(kp.live, t);
}

// Labels stacked from the top in order and centred together on the
// entry field's middle (y 32 in the box); NULL entries are skipped.
static void kp_centre(lv_obj_t *const *l, int n)
{
    int32_t h[3], total = 0;
    for (int i = 0; i < n; i++) {
        h[i] = 0;
        if (!l[i]) continue;
        lv_obj_update_layout(l[i]);
        h[i] = lv_obj_get_height(l[i]);
        total += h[i];
    }
    int32_t y = 32 - total / 2;
    for (int i = 0; i < n; i++)
        if (l[i]) {
            lv_obj_set_y(l[i], y);
            y += h[i];
        }
}

static bool kp_keep;   // the line shown is a hint, not a refusal: the next key keeps the entry

static void kp_show_err(const char *why)
{
    ui_show(kp.title, why == NULL);
    if (kp.live)
        ui_show(kp.live, why == NULL);
    if (kp.info)
        ui_show(kp.info, why == NULL);
    ui_show(kp.err, why != NULL);
    if (why) {
        // A shared reason starts in lower case; on the screen with a
        // capital, as ui_msg ("Wait for the valve to stop").
        char t[128];
        lv_strlcpy(t, why, sizeof t);
        if (t[0] >= 'a' && t[0] <= 'z')
            t[0] = (char)(t[0] - 'a' + 'A');
        ui_set_text(kp.err, t);
        kp_centre(&kp.err, 1);
    }
}

// The entry in 10^-dec units; false if empty or too large.
static bool kp_parse(int64_t *v)
{
    const char *s = kp.entry;
    int64_t whole = 0, frac = 0;
    bool neg = *s == '-';
    if (neg) s++;
    if (!*s)
        return false;
    while (*s >= '0' && *s <= '9')
        whole = whole * 10 + (*s++ - '0');
    if (*s == '.') {
        s++;
        for (int i = 0; i < kp.k.dec; i++) {
            frac *= 10;
            if (*s >= '0' && *s <= '9')
                frac += *s++ - '0';
        }
    }
    int64_t scale = 1;
    for (int i = 0; i < kp.k.dec; i++)
        scale *= 10;
    *v = (neg ? -1 : 1) * (whole * scale + frac);
    return true;
}

static void kp_key(lv_event_t *e)
{
    const char *k = lv_event_get_user_data(e);
    size_t n = strlen(kp.entry);
    char *dot = strchr(kp.entry, '.');
    // After a refusal a figure starts a new entry (so "5" refused, then
    // "0", is 0, not 50); backspace still edits the one refused.
    if (!lv_obj_has_flag(kp.err, LV_OBJ_FLAG_HIDDEN) && !kp_keep && strcmp(k, "<") != 0 && strcmp(k, "set") != 0) {
        kp.entry[0] = '\0';
        n = 0;
        dot = NULL;
    }
    kp_keep = false;
    kp_show_err(NULL);
    if (strcmp(k, "<") == 0) {
        if (n) kp.entry[n - 1] = '\0';
    } else if (strcmp(k, "set") == 0) {
        int64_t v;
        const char *why = NULL;
        if (!kp_parse(&v)) {
            ui_overlay_close();
            return;
        }
        if (v < kp.k.min || v > kp.k.max) {
            char a[16], b[16], t[48];
            lv_snprintf(t, sizeof t, "Out of range: %s to %s", fmt_dec(a, sizeof a, kp.k.min, kp.k.dec),
                        fmt_dec(b, sizeof b, kp.k.max, kp.k.dec));
            kp_show_err(t);
            return;
        }
        if (!kp.k.on_set((int32_t)v, &why)) {
            kp_show_err(why ? why : "Refused");
            return;
        }
        // on_set may have opened the next overlay (a pick list): leave it.
        if (kp_open)
            ui_overlay_close();
        ui_frame_refresh();
        return;
    } else if (n < sizeof kp.entry - 1) {
        if (*k == '.') {
            // The greyed dot of a whole-number keypad says so (8 . 5 is
            // not 85); the entry stays.
            if (kp.k.dec == 0) {
                kp_show_err("Whole numbers only");
                kp_keep = true;
                return;
            }
            if (dot) return;
            if (!n) { strcpy(kp.entry, "0"); n = 1; }
        } else if (dot && (int)strlen(dot) > kp.k.dec) {
            return;                           // no more decimals
        } else if (n == 1 && kp.entry[0] == '0') {
            n = 0;                            // no leading zero
        }
        kp.entry[n] = *k;
        kp.entry[n + 1] = '\0';
    }
    // 26 px while the entry fits the field, then 16 px (serial numbers of
    // 8 figures).
    lv_point_t sz;
    lv_text_get_size(&sz, kp.entry, &ui_num_26, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(kp.value, sz.x <= 125 ? &ui_num_26 : &ui_num_16, 0);
    kp_value_place();
    ui_set_text(kp.value, kp.entry);
}

static void kp_cancel(lv_event_t *e)
{
    (void)e;
    ui_back();   // as the header's Back: the entry is dropped
}

void ui_keypad_ex(const ui_kp_t *k)
{
    lv_obj_t *o = overlay_dim();
    memset(&kp, 0, sizeof kp);
    kp.k = *k;
    kp_open = true;
    lv_strlcpy(kp_head, k->title ? k->title : "", sizeof kp_head);
    char *comma = strstr(kp_head, ", ");
    if (comma)
        *comma = '\0';

    // The page stays in view, dimmed, as under a question; a tap on it
    // closes the keypad, as Cancel.
    lv_obj_t *box = ui_popup_box(o, 10, 6, 343, 220);
    lv_obj_set_style_radius(box, 8, 0);
    lv_obj_set_style_bg_color(box, UI_BG, 0);   // white keys on grey, as on a page

    // Left: the title (16 px, 12 px if it is too long), then the present
    // value and any info line, small; the lines centred together on the
    // entry field's middle.
    lv_point_t sz;
    lv_text_get_size(&sz, k->title ? k->title : "", &ui_font_16, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool long_title = sz.x > 174;
    kp.title = ui_label(box, 12, 0, 174, long_title ? &ui_font_12 : &ui_font_16, UI_TEXT,
                        LV_TEXT_ALIGN_LEFT, k->title);
    // Under the title the present value, then the info line, on every
    // keypad.
    if (k->live_label) {
        kp.live = ui_label(box, 12, 0, 174, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_LEFT, "");
        ui_keypad_tick();
    } else if (k->side_text[0]) {
        char t[64];
        if (k->side_text[1])
            lv_snprintf(t, sizeof t, "%s %s   %s %s", k->side_label[0], k->side_text[0], k->side_label[1], k->side_text[1]);
        else
            lv_snprintf(t, sizeof t, "%s %s", k->side_label[0], k->side_text[0]);
        kp.live = ui_label(box, 12, 0, 174, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_LEFT, t);
    }
    if (k->info && k->info[0])
        kp.info = ui_label(box, 12, 0, 174, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, k->info);
    lv_obj_t *lines[3] = { kp.title, kp.live, kp.info };
    kp_centre(lines, 3);
    // A refusal takes the place of the title and the lines under it.
    kp.err = ui_label(box, 12, 6, 174, &ui_font_12, UI_FAULT, LV_TEXT_ALIGN_LEFT, "");
    lv_label_set_long_mode(kp.err, LV_LABEL_LONG_WRAP);
    lv_obj_add_flag(kp.err, LV_OBJ_FLAG_HIDDEN);

    // Right: the entry, in a field with a blue edge, over the last two columns.
    lv_obj_t *field = ui_box(box);
    lv_obj_set_pos(field, 194, 8);
    lv_obj_set_size(field, 141, 48);
    lv_obj_set_style_radius(field, 4, 0);
    lv_obj_set_style_border_width(field, 2, 0);
    lv_obj_set_style_border_color(field, UI_BLUE_INK, 0);
    lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(field, UI_CARD, 0);
    // No range shown: an entry out of range says so on Set.
    kp.value = ui_label(field, 6, 9, 125, &ui_num_26, UI_TEXT, LV_TEXT_ALIGN_RIGHT, "");
    kp_value_place();

    // Keys: three rows of 44 and four columns of 56 with 8 between, then
    // Cancel over Set in a column of 71.
    static const char *const keys[3][4] = { { "7", "8", "9", "<" }, { "4", "5", "6", "0" }, { "1", "2", "3", "." } };
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) {
            const char *key = keys[r][c];
            bool bs = *key == '<';
            lv_obj_t *b = ui_btn(box, 8 + c * 64, 64 + r * 52, 56, 44, UI_SECONDARY,
                                 bs ? LV_SYMBOL_BACKSPACE : key, kp_key, (void *)key);
            if (bs)
                lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &lv_font_montserrat_14, 0);
            if (*key == '.' && k->dec == 0)
                ui_btn_enable(b, false);
        }
    ui_btn(box, 264, 64, 71, 44, UI_SECONDARY, "Cancel", kp_cancel, NULL);
    ui_btn(box, 264, 116, 71, 96, UI_PRIMARY, "Set", kp_key, (void *)"set");
    ui_frame_refresh();
}

static ui_keypad_set_t kp_v100_set;
static bool kp_v100(int32_t v, const char **why) { return kp_v100_set(v, why); }

void ui_keypad(const char *title, const char *info, int32_t min100, int32_t max100,
               const char *side_label, int32_t (*side_milli)(void), ui_keypad_set_t on_set)
{
    kp_v100_set = on_set;
    ui_kp_t k = { .title = title, .info = info, .dec = 2, .min = min100, .max = max100,
                  .live_label = side_label, .live_milli = side_milli, .live_dec = 2, .on_set = kp_v100 };
    ui_keypad_ex(&k);
}

// Pick list: a caption and up to six rows, the selected one dark. A tap
// outside the list closes it (on the caption it does not).
static void (*pick_cb)(int);

static void pick_event(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    void (*f)(int) = pick_cb;
    ui_overlay_close();
    if (i >= 0 && f)
        f(i);
    ui_frame_refresh();
}

void ui_pick(const char *title, const char *const *items, int n, int sel, void (*on_pick)(int i))
{
    lv_obj_t *o = overlay_dim();
    pick_cb = on_pick;
    if (n > 6)
        n = 6;
    // Rows 40 px, as other touch targets. Above
    // the strip that leaves three rows: four items (sensor names are long)
    // stay in one column at 37 px, five or six go in two columns.
    int cols = n > 4 ? 2 : 1, rows = (n + cols - 1) / cols;
    const int32_t PICK_ROW = rows > 3 ? 37 : 40;
    int32_t iw = 343 / cols;
    lv_obj_t *box = ui_popup_box(o, 10, 4, 343, 24 + PICK_ROW * rows);
    lv_obj_set_style_clip_corner(box, true, 0);
    ui_label(box, 12, 4, 320, &ui_font_12, UI_MUTED, LV_TEXT_ALIGN_LEFT, title);
    for (int i = 0; i < n; i++) {
        lv_obj_t *it = ui_box(box);
        lv_obj_set_pos(it, (i / rows) * iw, 24 + PICK_ROW * (i % rows));
        lv_obj_set_size(it, i / rows ? 343 - iw : iw, PICK_ROW);
        lv_obj_add_flag(it, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_opa(it, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(it, i == sel ? UI_PICK(0x3E4C59, 0xC9D1D9) : UI_CARD, 0);
        lv_obj_set_style_bg_color(it, UI_TRACK, LV_STATE_PRESSED);
        lv_obj_set_style_border_side(it, i / rows ? LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT : LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(it, 1, 0);
        lv_obj_set_style_border_color(it, UI_BG, 0);
        lv_obj_t *l = ui_label(it, 12, (PICK_ROW - 18) / 2, iw - 23, &ui_font_16, i == sel ? UI_CARD : UI_TEXT, LV_TEXT_ALIGN_LEFT, items[i]);
        (void)l;
        lv_obj_add_event_cb(it, pick_event, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    ui_frame_refresh();
}

// Confirm and question dialogs.
static void (*confirm_ok)(void), (*confirm_cancel)(void), (*confirm_mid)(void), (*confirm_mid2)(void);

static void confirm_event(lv_event_t *e)
{
    intptr_t k = (intptr_t)lv_event_get_user_data(e);   // 0 cancel, 1 OK, 2 middle, 3 second middle
    void (*f)(void) = k == 1 ? confirm_ok : k == 2 ? confirm_mid : k == 3 ? confirm_mid2 : confirm_cancel;
    ui_overlay_close();
    if (f)
        f();
    ui_frame_refresh();
}

void ui_ask(const char *text, const char *cancel, void (*on_cancel)(void), const char *ok, void (*on_ok)(void))
{
    ui_ask3(text, cancel, on_cancel, NULL, NULL, ok, on_ok);
}

void ui_ask3(const char *text, const char *cancel, void (*on_cancel)(void), const char *mid,
             void (*on_mid)(void), const char *ok, void (*on_ok)(void))
{
    ui_ask4(text, cancel, on_cancel, mid, on_mid, NULL, NULL, ok, on_ok);
}

// A dialog's other buttons: filled with the page grey, so they read as
// buttons on the white box (white on white is easy to miss).
void ui_dialog_btn(lv_obj_t *box, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                   lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = ui_btn(box, x, y, w, h, UI_SECONDARY, text, cb, user);
    lv_obj_set_style_bg_color(b, UI_BG, 0);
}

void ui_ask4(const char *text, const char *cancel, void (*on_cancel)(void), const char *mid,
             void (*on_mid)(void), const char *mid2, void (*on_mid2)(void), const char *ok, void (*on_ok)(void))
{
    lv_obj_t *o = overlay_dim();   // a tap round it closes it as Back, not as the left button
    confirm_ok = on_ok;
    confirm_cancel = on_cancel;
    confirm_mid = on_mid;
    confirm_mid2 = on_mid2;
    // 16 px round the text and the buttons on every side and 8 between
    // the buttons. Four buttons of 91 in 420 px; three of 130 in 438 (room
    // for "Use 34.00 %"); two of 150 in 340.
    int32_t bw = mid2 ? 420 : mid ? 438 : 340;
    lv_obj_t *box = ui_popup_box(o, (480 - bw) / 2, 0, bw, 100);
    lv_obj_set_style_radius(box, 8, 0);
    char wr[240];
    lv_strlcpy(wr, text, sizeof wr);
    ui_wrap(wr, &ui_font_16, bw - 32);
    lv_obj_t *t = ui_label(box, 16, 16, bw - 32, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, wr);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_update_layout(t);
    int32_t th = lv_obj_get_height(t);
    if (th > 84) th = 84;
    int32_t by = 16 + th + 10, h = by + 48 + 16;
    lv_obj_set_height(t, th);
    lv_obj_set_size(box, bw, h);
    lv_obj_set_y(box, h < 168 ? (168 - h) / 2 : 0);
    overlay_ask = true;
    ask_at = lv_tick_get();
    if (mid2) {
        ui_dialog_btn(box, 16, by, 91, 48, cancel, confirm_event, NULL);
        ui_dialog_btn(box, 115, by, 91, 48, mid, confirm_event, (void *)2);
        ui_dialog_btn(box, 214, by, 91, 48, mid2, confirm_event, (void *)3);
        ui_btn(box, 313, by, 91, 48, UI_PRIMARY, ok, confirm_event, (void *)1);
    } else if (mid) {
        ui_dialog_btn(box, 16, by, 130, 48, cancel, confirm_event, NULL);
        ui_dialog_btn(box, 154, by, 130, 48, mid, confirm_event, (void *)2);
        ui_btn(box, 292, by, 130, 48, UI_PRIMARY, ok, confirm_event, (void *)1);
    } else {
        if (cancel)   // none: a message with its OK (ui_tell)
            ui_dialog_btn(box, 16, by, 150, 48, cancel, confirm_event, NULL);
        ui_btn(box, 174, by, 150, 48, UI_PRIMARY, ok, confirm_event, (void *)1);
    }
    ui_frame_refresh();
}

void ui_tell(const char *text)
{
    ui_ask4(text, NULL, NULL, NULL, NULL, NULL, NULL, "OK", NULL);
}

lv_obj_t *ui_dialog(void)
{
    lv_obj_t *o = overlay_dim();
    overlay_ask = true;
    ask_at = lv_tick_get();
    return o;
}

void ui_confirm(const char *text, const char *ok, void (*on_ok)(void))
{
    ui_ask(text, "Cancel", NULL, ok, on_ok);
}

// Text page over the screen (Help). Header Back closes it, or a tap on the
// greyed strip. No dragging (a
// drag redraws the card every frame): small Up and Down
// buttons on the right jump a page less one line, without animation.
// On the grid: text card 343 x 160 over the page,
// Up and Down 109 x 76 in the right column; the strip shows greyed.
#define TV_W 343
#define TV_H 160
#define TV_BX 361
#define TV_BW 109
#define TV_STEP (TV_H - 38)   // a page less one line
static lv_obj_t *tv_card, *tv_btn[2];

static void tv_buttons(void)
{
    for (int i = 0; i < 2; i++) {
        bool room = i ? lv_obj_get_scroll_bottom(tv_card) > 0 : lv_obj_get_scroll_top(tv_card) > 0;
        ui_btn_enable(tv_btn[i], room);
    }
}

static void tv_page(lv_event_t *e)
{
    if (ui_btn_disabled(e))
        return;
    int32_t dir = lv_event_get_user_data(e) ? 1 : -1;
    int32_t room = dir > 0 ? lv_obj_get_scroll_bottom(tv_card) : lv_obj_get_scroll_top(tv_card);
    int32_t d = room < TV_STEP ? room : TV_STEP;
    if (d > 0)
        lv_obj_scroll_by(tv_card, 0, -dir * d, LV_ANIM_OFF);
    tv_buttons();
}

void ui_text_view(const char *title, const char *text)
{
    lv_obj_t *o = overlay_new();
    // Not clickable, so a touch on the text does nothing; it still scrolls
    // from the buttons and shows where it is with the scroll bar.
    lv_obj_t *c = ui_card(o, 10, 8, TV_W, TV_H);
    tv_card = c;
    lv_obj_add_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLL_MOMENTUM |
                          LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_scroll_dir(c, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(c, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_style_width(c, 6, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(c, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(c, UI_IDLE, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(c, 12, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_ver(c, 12, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_all(c, 12, 0);
    lv_obj_set_style_pad_right(c, 24, 0);
    lv_obj_t *t = ui_label(c, 0, 0, 0, &ui_font_16, UI_TEXT, LV_TEXT_ALIGN_LEFT, title);
    t = ui_label(c, 0, 26, TV_W - 36, &ui_font_12, UI_TEXT, LV_TEXT_ALIGN_LEFT, text);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(t, 3, 0);
    // On press (not release); held, it repeats every 0.1 s after 0.4 s.
    // Greyed at the top and the bottom.
    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = ui_btn(o, TV_BX, i ? 92 : 8, TV_BW, 76, UI_SECONDARY, "", NULL, NULL);
        ui_btn_arrow(b, !i);
        lv_obj_add_event_cb(b, tv_page, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, tv_page, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(intptr_t)i);
        tv_btn[i] = b;
    }
    lv_obj_update_layout(c);
    tv_buttons();
    ui_frame_refresh();
}
