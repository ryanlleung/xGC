# Shared firmware libraries

The parts of the firmware that do not depend on what the controller controls. They are written so that another controller on the same board (Mikromedia 4 for STM32 Capacitive, NECTO Studio 7, mikroSDK, LVGL 9.4) can use them unchanged.

| Library | Holds |
| --- | --- |
| `board/` | Display and touch ports for LVGL, the backlight level, NECTO's 1 ms timer interrupt (`1ms_Timer.h`, `1ms_timer/`), the 64-bit millisecond tick, the serial flash driver, the clock, the reset cause, restart and chip id, fixed-point text |
| `net/` | Ethernet start-up, the text link, the text port's reply rules and common commands, the Modbus TCP server, IP address helpers |
| `store/` | A settings record in the serial flash: two sectors in turn, CRC-32, read back before it counts |
| `hours/` | The run time over the controller's life in the serial flash: whole minutes, saved every 10 minutes and as the controller turns off |
| `events/` | The event log (100 kept) and the `EVENT?` reply |
| `trend/` | Trend history: 10 minutes of 1 s samples, 1 hour of 10 s means and 8 hours of 1 min means |
| `uikit/` | Fonts, colour roles with a light and a dark set, buttons, cards, number and date text, the keypad, questions, pick list and text page |

Each header describes its functions. `board` stands alone and `trend` needs nothing else. `net` and `events` go together and need `board`; `store` and `uikit` need `board`; `hours` needs `board` and `events`. Beyond that a library uses only `lib_config.h` and the functions the controller supplies.

## Using them in a controller

1. Copy `lib/` into the NECTO project folder. A NECTO project builds from its own folder, so each project keeps its own copy.
2. Add the library files to the project's `CMakeLists.txt` and each `lib/<name>` folder to its include directories. Include `lib/board/1ms_timer/TimerHeaderConfig.cmake` before `add_executable`. Compile `uikit/uikit.c`, `uikit/ui_popup.c` and `board/display_px.c` at -O2; leave the other files at the project's Debug setting.
3. Write `lib_config.h` in the project folder (the table below).
4. Write the functions each library asks for (the second table).

`lib_config.h`:

| Name | Used by | Meaning |
| --- | --- | --- |
| `LIB_LINK_ETHERNET` | net | 1 on the board; 0 for a PC build with no Ethernet |
| `LIB_TCP_PORT` | net | The text port's TCP port |
| `LIB_HOSTNAME` | net | The controller's host name |
| `LIB_IP`, `LIB_MASK` | net | The address used until one is saved, as text |
| `LIB_MODBUS` | net | 1 to run the Modbus TCP server, 0 to leave it out |
| `LIB_MODBUS_PORT`, `LIB_MODBUS_CLIENTS`, `LIB_MODBUS_IDLE_MS` | net | The Modbus port, the number of clients, and the idle time after which a client is dropped |
| `LIB_IDN`, `LIB_FW_VERSION` | net | `*IDN?` replies `<LIB_IDN>,<chip id>,<LIB_FW_VERSION>` |
| `LIB_HOURS_ADDR` | hours | The first of the two 4 KB serial flash sectors that hold the run time |
| `TREND_CH` | trend | Values in one trend sample |
| `TREND_16` | trend | 1 to keep samples as 16-bit values (half the RAM) |
| `TREND_LAST` | trend | A bit for each value that is not averaged (a setpoint) |

Functions the controller supplies:

| Library | Function | What it does |
| --- | --- | --- |
| net | `ethlink_boot_addr()` | Gives the address to start on |
| net | `textport_query()`, `textport_set()` | The controller's own queries and set commands |
| net | `textport_writes()` | Whether set commands are allowed now |
| net | `mbmap_*()` (with `LIB_MODBUS 1`) | The Modbus register map |
| uikit | `ui_frame_screen()`, `ui_frame_refresh()`, `ui_refresh_soon()`, `ui_back()` | The screen a popup is made on, redrawing the frame, and Back |

## What each library does for the controller

**board.** `tick_ms()` is the time since power-up and does not wrap. `extflash` reads, writes and erases the serial flash. `rtclock` gives the date and time as text. `sysinfo` gives the reset cause and the chip id, and restarts the controller. `fixed` formats and reads decimal numbers without floating point.

**net.** `link_task()` runs the network; `textport_task()` takes one command line and sends its reply. The library answers `*IDN?`, `TIME?`, `TIME SET` and `EVENT?`, and applies the reply rules (one line a query, nothing for a set command unless refused, `ERR <code> <text>`). Every other command is the controller's, written with `textport_reply()`, `textport_refuse()`, `textport_after()` and `textport_number()`.

**store.** The record is the controller's own struct. It starts with a `store_head_t` and ends with a CRC-32. `store_scan()` finds the newest good record at start-up and `store_write()` saves the next one. An older layout loads if the controller lists it.

**hours.** `hours_init()` once at start-up reads the saved total; `hours_task(off)` on every main-loop pass saves it every 10 minutes, and at once as `off` turns true (the controller off after its shut down). `hours_minutes()` is the total, whole minutes. A failed save is logged as an event and tried again a minute later.

**events.** `events_add(tag, text...)` logs an event. `events_get()` reads the log for a screen.

**trend.** The controller calls `trend_add()` once a second with its values. `trend_fine()`, `trend_coarse()` and `trend_slow()` read them back for a plot.

**uikit.** `uikit_init()` once at start-up. `ui_btn()`, `ui_card()`, `ui_label()` and `ui_info()` make the parts of a page. `ui_keypad()`, `ui_ask()`, `ui_confirm()`, `ui_pick()` and `ui_text_view()` open a popup over the page. The header, the status line and the pages themselves are the controller's.
