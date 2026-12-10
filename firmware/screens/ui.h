#ifndef _UI_H_
#define _UI_H_

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "uikit.h"
#include "seq.h"

/**
 * @brief Screen framework. 480 x 272.
 *
 * Built once on lv_layer_top(), over every screen:
 *   header  0,0 480x40    Back (one screen back; not on Home), title, mode panel
 *   strip   10,216 343x48 status: fault, message (with OK), prompt or info
 *   STOP    361,216 109x48 STOP: the mode ends, both valves off, Idle
 * Home is kept; other screens are created on open and deleted on leave.
 * A keypad or confirm dialog covers 0,40 480x232 except the STOP slot.
 *
 * Fonts, colours, buttons, cards and the popups are the uikit library's
 * (lib/uikit/uikit.h).
 */

#define UI_OK      lv_color_hex(0x2EA043)   // a running mode's status dot

// Each mode's colour: the header's mode panel while it runs (white
// lettering) and its Mode tile. Muted, dark hues; red and yellow stay for
// faults and cautions.
#define UI_MODE_SAMPLE lv_color_hex(0x22726B)   // teal
#define UI_MODE_PURGE  lv_color_hex(0x6B4C9A)   // purple
#define UI_MODE_LOW    lv_color_hex(0x1F5F99)   // blue
#define UI_MODE_HIGH   lv_color_hex(0xA04A1E)   // orange-brown
// The header panel's fill for a mode: its colour, UI_MODE_PANEL in Idle
// and Manual.
lv_color_t ui_mode_color(seq_mode_t m);
// The mode's colour as a line or icon on a card: lighter in dark.
lv_color_t ui_mode_ink(seq_mode_t m);

// An icon (a font symbol or a UI_ICON_ below) centred over the label, which
// moves to the bottom: the Menu's tiles. After ui_btn.
void ui_btn_icon(lv_obj_t *btn, const char *icon);

// Screens. A screen's build() makes its objects on scr; refresh() runs at
// 2 Hz while it is shown, fast() (optional) at 10 Hz for moving readings.
// leave() (optional) runs before Home, Back or another screen leaves it:
// false keeps the screen (it asks first), and its answer calls ui_leave_go.
typedef struct {
    const char *title;
    void (*build)(lv_obj_t *scr);
    void (*refresh)(void);
    void (*fast)(void);
    bool (*leave)(void);
} ui_screen_t;
// Goes where the operator was going when leave() kept the screen.
void ui_leave_go(void);

// The start-up screen from the first frame, right after the display
// driver, until ui_init.
void ui_splash(void);
// "<version>, built 02/12/26": the version and the build date (DD/MM/YY).
const char *ui_fw_text(void);
// Seconds since power-up, past the 49.7 day wrap of lv_tick_get.
uint32_t ui_uptime_s(void);
void ui_init(void);            // after the drivers, cfg_init and seq_init
void ui_open(const ui_screen_t *s);
bool ui_showing(const ui_screen_t *s);   // that screen is up
const char *ui_screen_title(void);       // the screen up (the simulator's tests)
void ui_home(void);            // back to Home (deletes the screen left)
// Menu > Dark mode: the other colour set at once. The styles are made
// again, the frame takes its new colours, and Home and the page up are
// built again; Menu stays up.
void ui_set_dark(bool on);

// Status strip. A message shows for 5 s with an OK, over the screen's own
// line; refusals use it. The strip's action button is Home's.
void ui_fault_detail(void);   // the first latched fault's detail (ui_events.c)
void ui_fault_detail_refresh(void);   // the open detail, kept up to date (ui_events.c)
void ui_note(const char *text);   // a confirmation: the plain line, 5 s, with a tick
void ui_note_icon(const char *icon, const char *text);   // the same with another icon (STOP's square)
void ui_mb(char *t);   // "mbar" -> "mb" in place, for shared texts
// Drops what only the text port needs from an event, in place: a part in
// brackets that starts with "count " or "slot ", or holds " count ".
void ui_plain(char *t);
// A network note still showing goes: the operator set the same thing.
void ui_net_note_drop(void);
void ui_msg(const char *text);
void ui_wake(void);   // the backlight to full, as a touch does
void ui_msg_no_ok(const char *text);   // the same without the OK (Restarting)
// CAUTION: a white line with a yellow edge
// and the triangle, for a state to look at that stops nothing.
typedef enum { UI_STRIP_INFO, UI_STRIP_PROMPT, UI_STRIP_CAUTION, UI_STRIP_WARN, UI_STRIP_FAULT } ui_strip_kind_t;
// icon: a font symbol (LV_SYMBOL_...), one of the drawn icons below, or
// NULL; drawn grey on an info line (icons, not dots). Warning
// and fault lines take the triangle. UI_ICON_MODE: the status line's icon,
// picked from the mode, with the sample space sparkline.
#define UI_ICON_MODE   "\x01m"
#define UI_ICON_VALVE  "\x01v"
#define UI_ICON_TARGET "\x01t"
#define UI_ICON_TREND  "\x01p"   // a chart with a pressure line (the Menu's Trend tile)
#define UI_ICON_PID    "\x01k"   // two sliders (the Menu's Mode settings tile)
#define UI_ICON_GAUGE  "\x01g"   // a dial and needle (the Menu's Gauges tile)
#define UI_ICON_MOON   "\x01n"   // a crescent (the Menu's Dark mode tile)
#define UI_ICON_SUN    "\x01y"   // a disc and rays (the same tile in dark: Light mode)
#define UI_ICON_PUMP_SYM "\x01b" // the P&ID pump, as Home's: a ring and a solid triangle (the Menu's Pump tile)
// Icons drawn from strokes: the status line's
// step (pause, pump down, fill up, hold) and the Mode tiles'.
#define UI_ICON_PAUSE  "\x01a"
#define UI_ICON_PUMP   "\x01d"
#define UI_ICON_FILL   "\x01u"
#define UI_ICON_HOLD   "\x01h"
#define UI_ICON_SAMPLE "\x01s"   // the sample stick lifted out of its space
#define UI_ICON_PURGE  "\x01r"   // the space emptied and filled
#define UI_ICON_LOW    "\x01l"   // thermometer, arrow down
#define UI_ICON_HIGH   "\x01i"   // thermometer, arrow up
#define UI_ICON_CHECKS "\x01c"   // a shield with a tick
// A drawn icon (UI_ICON_) size px square, in col.
lv_obj_t *ui_icon(lv_obj_t *parent, int32_t x, int32_t y, int32_t size, const char *icon, lv_color_t col);
void ui_strip_set(ui_strip_kind_t kind, const char *icon, const char *text);
void ui_strip_action(const char *text, const char *small, lv_event_cb_t cb);   // NULL text: none
// The status line's icon for the step now (ui_home.c).
const char *ui_step_icon(void);

// Restart at once (the Power options question's Restart).
void ui_restart_now(void);
// The Power options question (the power icon, and System's Power button).
void ui_shutdown_ask(void);

// Home, Mode and Menu (ui_home.c); Valves (ui_valves.c).
extern const ui_screen_t ui_scr_home, ui_scr_mode, ui_scr_menu, ui_scr_valves;
// A pressure setting (0.001 mbar) as the readings show it (gauge_text):
// "900", "10.0", "1.00", below 1 mbar "2.00E-2".
const char *ui_mbar_text(char *buf, size_t n, int32_t mmbar);
// ui_font_16 with the E of "2.00E-2" a size smaller, as the readings: a
// pressure setting's value (ui.c).
extern lv_font_t ui_set_16;
void ui_status_line(void);     // the mode and step line, in a screen's refresh()
void ui_reset_fault_event(lv_event_t *e);   // the strip's Reset fault (ui_home.c)
// Resets what can be reset; true with the text when a fault stays (ui_home.c).
bool ui_reset_faults(char *t, size_t n);
int32_t ui_pct_shown(int32_t milli);   // a % as shown (2 dp), in 0.01 %, 0 to 10000
// Trend and the sample space sparkline (ui_trend.c). A sparkline redraws when
// invalidated (once a second); a tap opens Trend. valve is not used.
extern const ui_screen_t ui_scr_trend;
lv_obj_t *ui_spark(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, bool valve);
// The decades a Trend plot spans in its window (the sample space's, or the
// pump line's); false with no reading.
bool ui_trend_decades(bool pump_line, int *lo, int *hi);
// Events, Diagnostics (ui_events.c).
extern const ui_screen_t ui_scr_faults, ui_scr_diag;
// The settings pages, System and its IP page (ui_settings.c).
extern const ui_screen_t ui_scr_modes, ui_scr_pump, ui_scr_gauges, ui_scr_namenet, ui_scr_netaddr;
// The header's unsaved icon: asks to save what is in use and not saved.
void ui_unsaved_ask(void);
// System's Factory reset: asks, then resets (cfg_reset_factory).
void ui_factory_reset_ask(void);

#endif // _UI_H_
