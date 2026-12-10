#ifndef _UIKIT_H_
#define _UIKIT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

/**
 * @brief Screen toolkit for the 480 x 272 display: fonts, colour roles
 * with a light and a dark set, cards, labels, buttons, number and date
 * text, and the popups (keypad, questions, pick list, text page).
 *
 * The product keeps its own frame (header, status line, screens) and
 * gives the popups four functions, listed at the end of this file.
 * uikit_init() once, after ui_dark is set and before any object is made.
 */

LV_FONT_DECLARE(ui_font_12)
LV_FONT_DECLARE(ui_font_16)
LV_FONT_DECLARE(ui_font_26)
LV_FONT_DECLARE(ui_font_40)

// Fonts with every digit as wide as the widest, for right-aligned numbers.
extern lv_font_t ui_num_12, ui_num_16, ui_num_26, ui_num_40;

// Colour roles. Grey is normal; colour marks only what is abnormal or needs
// a look (red a fault or STOP, yellow a caution), and the one primary
// action on a screen is dark blue with white text. Green is not used.
// Each role has a light and a dark value; ui_dark picks the set. A colour
// is read when an object is built, so after a change of ui_dark the
// product calls uikit_restyle() and builds its screens again.
extern bool ui_dark;
#define UI_PICK(light, dark) lv_color_hex(ui_dark ? (dark) : (light))
#define UI_BG      UI_PICK(0xDCE3EA, 0x12171C)   // the screen background
#define UI_CARD    UI_PICK(0xFFFFFF, 0x1E252C)   // cards, popups, the info line
#define UI_TEXT    UI_PICK(0x1F2933, 0xE3E8ED)   // text and readings
#define UI_MUTED   UI_PICK(0x546374, 0x9AA6B1)   // captions and units
#define UI_IDLE    UI_PICK(0x969EA6, 0x6E7A86)   // greyed text: a value not in use, a greyed button
#define UI_FAULT   UI_PICK(0xD63031, 0xE5484D)   // fault edges and words, STOP
#define UI_BLUE    UI_PICK(0x2D5877, 0x2F6EA3)   // the primary action, an editable field's underline, a plot's first pen
#define UI_BLUE_INK UI_PICK(0x2D5877, 0x5AA5E0)   // blue as a line or word on a card (an edge, a plot's first pen): lighter in dark
#define UI_WARN    UI_PICK(0x3F3F3F, 0x4A5560)   // the warning line's fill, the prompt line's edge
#define UI_YELLOW  lv_color_hex(0xF2C230)        // caution: the caution line's edge, the unsaved icon, the Disable range
#define UI_HEAD    UI_PICK(0x1F2933, 0x0B0F13)   // the header and the dark buttons on it
#define UI_MODE_PANEL UI_PICK(0x384652, 0x2C353E)   // the header's mode panel outside AUTO
#define UI_MODE_AUTO  UI_BLUE                       // the mode panel in AUTO, white lettering
#define UI_MODE_AUTO_TEXT lv_color_white()
#define UI_TRACK   UI_PICK(0xE8EEF4, 0x323B44)   // the empty part of a bar; a pressed list row
#define UI_FILL    UI_PICK(0x7B8794, 0x8E9AA6)   // the filled part of a bar, a plot's second pen
#define UI_TICK    UI_PICK(0xA3AFBB, 0x55616C)   // bar ticks, the edge of a card that takes a press
#define UI_PRESS   UI_PICK(0xC9D3DC, 0x2C353E)   // the pressed fill of every tappable
#define UI_CHEV    UI_PICK(0x7B8794, 0x8E9AA6)   // a chevron on a live button; UI_IDLE on a greyed one
#define UI_SHADE   UI_PICK(0xEEF2F6, 0x262E36)   // a field not open to edit
#define UI_GRID    UI_PICK(0xE3E9EF, 0x2C353E)   // chart grid lines, a pressed row

#define UI_DIS_BG  UI_PICK(0xE9EEF2, 0x181E24)   // a greyed button's fill
#define UI_DIS_TX  UI_PICK(0x9AA4AE, 0x56626D)   // a greyed button's word

// The tabular-digit fonts and the styles. uikit_restyle makes the styles
// again in the colour set ui_dark now names.
void uikit_init(void);
void uikit_restyle(void);

typedef enum { UI_SECONDARY, UI_PRIMARY, UI_NAV, UI_DARK } ui_btn_kind_t;

// Button with a 16 px label (and an optional 12 px state line). Acts on
// release. Disabled buttons are greyed and still report a press through
// the same callback (so it can say why), with lv_obj_has_state(DISABLED).
lv_obj_t *ui_btn(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                 ui_btn_kind_t kind, const char *text, lv_event_cb_t cb, void *user);
void ui_btn_text(lv_obj_t *btn, const char *text, const char *small);
void ui_btn_enable(lv_obj_t *btn, bool on);
// Filled (primary) or plain, for a button whose role changes with the state.
void ui_btn_primary(lv_obj_t *btn, bool on);
void ui_btn_outline(lv_obj_t *btn, bool on);   // white, blue edge and word
bool ui_btn_disabled(lv_event_t *e);
void ui_btn_arrow(lv_obj_t *btn, bool up);       // a drawn 21 x 12 Up or Down chevron in place of the label
// The 12 px state line of a button, NULL if it has none.
lv_obj_t *ui_btn_small(lv_obj_t *btn);
// The primary fill on or off without changing the button's kind (a
// button that turns white on a fault line).
void ui_btn_blue(lv_obj_t *btn, bool on);
// An icon object (a child of btn) centred along the top, the label along
// the bottom: a menu tile. After ui_btn.
void ui_btn_top(lv_obj_t *btn, lv_obj_t *icon);
// STOP in its place on the bottom row (361,216 109x48): white, red edge,
// red 26 px word.
lv_obj_t *ui_btn_stop(lv_obj_t *parent, lv_event_cb_t cb);

// A bare object: no style, not scrollable, not clickable.
lv_obj_t *ui_box(lv_obj_t *parent);
// Shows or hides an object, only on a change.
void ui_show(lv_obj_t *o, bool on);
// A screen in the page colours (UI_BG, 16 px text).
lv_obj_t *ui_screen_new(void);
lv_obj_t *ui_card(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h);
void ui_card_style(lv_obj_t *o);   // a card's fill and corners on another object
lv_obj_t *ui_label(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, const lv_font_t *font,
                   lv_color_t color, lv_text_align_t align, const char *text);
// Changes the text or colour only if different (no redraw otherwise).
void ui_set_text(lv_obj_t *label, const char *text);
void ui_set_color(lv_obj_t *obj, lv_color_t c);

// Card with a 12 px caption; returns the 16 px value label under it.
lv_obj_t *ui_info(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *caption);
// Every digit as wide as the widest, for a value that ticks (a clock, a
// live reading): a 12, 16, 26 or 40 px label.
void ui_tabular(lv_obj_t *label);
// The chevron of a button that opens something: 12 px from the right edge.
lv_obj_t *ui_chev(lv_obj_t *parent);
// "15/10/26 14:28" (DD/MM/YY) from "YYYY-MM-DD HH:MM:SS".
const char *ui_date(char *buf, size_t n, const char *iso);
// When something happened age_ms ago: "14:03:22" once the clock is set, else "up 0:12:05".
const char *ui_when(char *buf, size_t n, uint64_t age_ms);
// As ui_when with the date on every time: "30/11/26 14:05:09".
const char *ui_when_dated(char *buf, size_t n, uint64_t age_ms);

// Keeps ui_when's seconds steady against the clock: every 0.1 s.
void ui_clock_poll(void);
void ui_dates(char *t);   // "2026-10-24 14:02:05" -> "24/10/26 14:02" in place, for shared texts

// "12.3" from 0.001 units, one decimal, rounded half away from zero.
const char *ui_fmt1(char *buf, size_t n, int64_t milli);
const char *ui_fmt2(char *buf, size_t n, int64_t milli);   // two decimals
// Breaks t for a label w wide, in place (spaces become new lines), so a
// number stays whole and with its unit (never "at -" / "1.51 %").
void ui_wrap(char *t, const lv_font_t *font, int32_t w);

// Keypad over the screen. on_set gets the value in 0.01 units (two
// decimals) and returns false with *why to refuse. side_milli gives the
// present value (0.001 units, shown to 2 dp) at the side, updated at 10 Hz.
// Header Back cancels.
typedef bool (*ui_keypad_set_t)(int32_t v100, const char **why);
void ui_keypad(const char *title, const char *info, int32_t min100, int32_t max100,
               const char *side_label, int32_t (*side_milli)(void), ui_keypad_set_t on_set);
// The same with dec decimals (0-2); min, max and the value are in 10^-dec
// units. The popup shows a live value (live_label, 0.001 units shown to
// live_dec decimals) or up to two fixed rows (e.g. In use, Saved).
typedef struct {
    const char *title, *info;
    int dec;
    int32_t min, max;
    const char *live_label;
    int32_t (*live_milli)(void);
    int live_dec;
    const char *side_label[2], *side_text[2];
    bool (*on_set)(int32_t v, const char **why);
} ui_kp_t;
void ui_keypad_ex(const ui_kp_t *k);

// Confirm dialog: Cancel and OK (OK primary). Buttons sit inside x70-410.
void ui_confirm(const char *text, const char *ok, void (*on_ok)(void));
// A message in a box with one button, OK, for a text too long for a status line.
void ui_tell(const char *text);
// Same with a named cancel button and its own action.
void ui_ask(const char *text, const char *cancel, void (*on_cancel)(void), const char *ok, void (*on_ok)(void));
// With a third button between them (NULL mid: as ui_ask).
// Four buttons: Cancel, two middle ones, OK.
void ui_ask4(const char *text, const char *cancel, void (*on_cancel)(void), const char *mid,
             void (*on_mid)(void), const char *mid2, void (*on_mid2)(void), const char *ok, void (*on_ok)(void));
void ui_ask3(const char *text, const char *cancel, void (*on_cancel)(void), const char *mid,
             void (*on_mid)(void), const char *ok, void (*on_ok)(void));
// A list to pick one of; sel -1 for none.
// Tapping outside closes it.
void ui_pick(const char *title, const char *const *items, int n, int sel, void (*on_pick)(int i));
// Scrolling text over the screen (Help); header Back closes it.
void ui_text_view(const char *title, const char *text);
// The same, for a dialog with buttons on the bottom row (left of STOP): the
// status strip is hidden while it is open, as for the keypad.
lv_obj_t *ui_overlay_full(void);
// A question box of the product's own: the dimmed page, with the first
// second's guard of ui_ask. ui_popup_box makes the white box on it and
// ui_dialog_btn a grey button in the box; the product's callbacks call
// ui_overlay_close.
lv_obj_t *ui_dialog(void);
lv_obj_t *ui_popup_box(lv_obj_t *o, int32_t x, int32_t y, int32_t w, int32_t h);
void ui_dialog_btn(lv_obj_t *box, int32_t x, int32_t y, int32_t w, int32_t h, const char *text,
                   lv_event_cb_t cb, void *user);

bool ui_overlay_open(void);
void ui_overlay_close(void);
lv_obj_t *ui_overlay_obj(void);      // the popup's layer, NULL when none is open
bool ui_overlay_is_full(void);       // opened with ui_overlay_full
bool ui_keypad_open(void);
const char *ui_keypad_head(void);    // the keypad's title up to the comma, for the header
void ui_keypad_tick(void);           // the keypad's live value: every 0.1 s while it is open
// A tap on something greyed round the popup: closes it as Back does,
// unless it is kept or a question in its first second.
void ui_overlay_dismiss(void);
// Marks the popup just opened as one that needs an answer (q not 0): taps
// outside do not close it. ui_overlay_kept gives q back, 0 once closed.
void ui_overlay_keep(int q);
int ui_overlay_kept(void);

/* The product supplies these four. */
lv_obj_t *ui_frame_screen(void);   // the screen up: popups are made on it
void ui_frame_refresh(void);       // redraw the frame now (a popup opened or was answered)
void ui_refresh_soon(void);        // the same within 0.1 s (a popup closed)
void ui_back(void);                // Back: closes a popup with ui_overlay_close, else goes a screen back

#endif // _UIKIT_H_
