# xGC firmware

This document describes the firmware in `firmware/`: the hardware it runs on, its structure, the gauges, the interlock, what it stores, and how to build and flash it. Operation is in `docs/operation-manual.md` and the text port in `docs/text-port-commands.md`.

The firmware is a NECTO Studio 7 project on the mikroSDK with LVGL 9.4. Its version is `XGC_FW_VERSION` in `firmware/xgc_config.h`; `*IDN?` and Menu > System report it.

## Hardware

The controller is one MikroE development board with a mikroBUS shield and three Click boards. MikroE calls its small add-on modules "Click boards"; each plugs into a mikroBUS socket (two 1x8 headers carrying SPI, I2C, UART, PWM, an analog pin, reset, 3.3 V and 5 V). The names below are MikroE's product names. Wiring diagrams and the hardware documents are in [`docs/hardware/`](hardware/).

### Boards

| Board | MikroE part | Main chip | Where | What it does in the controller |
| --- | --- | --- | --- | --- |
| Mikromedia 4 for STM32 Capacitive | MIKROE-3618 | STM32F407ZG (168 MHz, 1 MB flash, 192 KB RAM); SSD1963 display controller; LAN8720A Ethernet PHY; SST26VF064B 8 MB serial flash | Main board | Runs the firmware. 4.3 in 480x272 capacitive touchscreen, 12 V terminal TB1, USB-C (flashing), real-time clock |
| Mikromedia 4 Capacitive Shield | MIKROE-3631 | None | Plugs onto the back of the main board | Four mikroBUS sockets, mikroBUS 1 to 4, and the RJ45 for Ethernet (CN2) |
| RS485 8 Click | MIKROE-5752 | TI THVD1426 RS-485 transceiver | mikroBUS 2 | RS-485 to a Pfeiffer RPT 200 AR gauge. On only while that gauge is chosen as the sample space gauge |
| DIGI I/O Click | MIKROE-6236 | Analog Devices MAX14906 four-channel digital I/O | mikroBUS 3 | Channel 1 switches 24 V to the pump valve pilot. Channels 2 to 4 are inputs: the pump valve's open and shut switches and the helium supply switch |
| AD-SWIO Click | MIKROE-4081 | Analog Devices AD74412R four-channel software-configurable I/O | mikroBUS 4 | Channel A gives 0 to 10 V to the helium valve driver. Channels B, C and D read 0 to 10 V from the gauges |

mikroBUS 1 is empty. It shares its UART lines with mikroBUS 2, so it holds no UART Click.

`XGC_CLICKS_SWAPPED` in `xgc_config.h` sets which of mikroBUS 3 and mikroBUS 4 holds which Click. The build has it at 1: the AD-SWIO Click in mikroBUS 4 and the DIGI I/O Click in mikroBUS 3. At 0 the two Clicks change sockets. The wires on the Clicks' screw terminals are the same either way.

Off-board parts: two Pfeiffer PCR 280 gauges (or a Pfeiffer RPT 200 AR on the sample space), a Pfeiffer OmniControl that passes on the sample space gauge's signal, a Bürkert 2871 proportional valve on a Bürkert 8605 driver, a pneumatic pump valve with a 24 V pilot coil and two reed switches, a Festo PEV-1/4-B-M12 pressure switch, a Planet IPOE-173S PoE splitter set to 24 V and an XP Power DTJ1524S12-D converter giving 12 V.

### Channels

The firmware fixes what each channel does (`firmware/clicks/io.h`):

| Click | Channel | Terminal | Direction | Signal |
| --- | --- | --- | --- | --- |
| AD-SWIO Click, J1 | A | 1 | Out, 0 to 10 V | FV-1, the helium valve command to the 8605: 0 to 10 V for 0 to 100 % |
| | B | 3 | In, 0 to 10 V | PT-1, the pump line gauge |
| | C | 5 | In, 0 to 10 V | PT-2, the sample space gauge as a PCR 280 on the rear DIN socket |
| | D | 7 | In, 0 to 10 V | PT-3, the sample space gauge through the OmniControl |
| DIGI I/O Click, CN1 | 1 | 3 | Out, switched 24 V | XV-1, the pump valve pilot |
| | 2 | 5 | In | ZSC-1, the pump valve's shut switch |
| | 3 | 7 | In | ZSO-1, the pump valve's open switch |
| | 4 | 9 | In | PSL-1, the helium supply switch, closed with the supply present |
| RS485 8 Click, CN1 | | 1 B, 2 A | RS-485 | The RPT 200 AR, 9600 baud 8N1, address 1 |

The AD-SWIO Click converts channel B and one of C and D: C with the sample space gauge set to PCR 280 direct, else D. Menu > Diagnostics shows every channel as read or written.

### Connections

| From | To | Notes |
| --- | --- | --- |
| PoE splitter 24 V | The gauges, the 8605, the DIGI I/O Click's 24V terminal, the switches' common and the DC-DC converter | Through the 24 V bridge and the 0 V bridge on the power plate |
| DC-DC converter 12 V | Mikromedia 4 terminal TB1 | Direct, not through a terminal strip |
| PoE splitter data | Shield RJ45, CN2 | Ethernet |
| Signals | The Clicks' screw terminals | Through the Digital, RS-485 and Analog terminal strips |
| 0 V | Chassis earth | One bond at one point, on the rear panel earth stud |

The terminals and the wire numbers are on the wiring sheet XGC-E-001 in [`docs/hardware/wiring/`](hardware/wiring/).

Socket pins used by the firmware, with `XGC_CLICKS_SWAPPED` at 1:

| Socket | Board | Signals |
| --- | --- | --- |
| mikroBUS 2 | RS485 8 Click | USART2 at 9600 baud 8N1: TX PD5, RX PA3. EN on RST, PC3. The transceiver switches direction by itself |
| mikroBUS 3 | DIGI I/O Click | SPI mode 0, CS PF8. EN on RST, PG4, held high. SYNCH on PWM, PB3. READY on AN, PB1, and FAULT on INT, PG2, inputs |
| mikroBUS 4 | AD-SWIO Click | SPI mode 2, CS PF9. RESET on RST, PC13. ALERT on PWM, PB4, and ADC_RDY on INT, PG3, inputs, not used |

The two SPI Clicks share the mikroBUS SPI lines (SCK PA5, MISO PA6, MOSI PB5), bit-banged at about 150 kHz.

On-board: serial flash on SPI2 (CS PB11, SCK PB13, MISO PB14, MOSI PB15), display on a 16-bit 8080 bus on GPIOE (WR PF11), Ethernet PHY on RMII.

### Settings and cautions

- On the RS485 8 Click, VCC SEL is on 3V3 and the TERM jumper is on (120 Ω).
- On the DIGI I/O Click, jumpers JP6 to JP9 are on 24V, so the four channels take their supply from the 24V terminal. Terminals V1 to V4 are not connected.
- The main board takes 12 V on TB1, never the 24 V. Of the Clicks, only the DIGI I/O Click's 24V terminal takes 24 V.
- The AD-SWIO Click is not isolated: its GND is the main board's 0 V.
- The board takes 10.6 to 14 V on its terminal. SW1 must be on.

## Structure

`main.c` initialises everything (reset cause, both Clicks reset and both outputs written off, clock, LVGL and display, the Off screen, settings, run time, the modes, screens, link), starts the independent watchdog (about 3 to 4 s), then runs one loop with no RTOS. Each pass, once a millisecond:

1. The link, touch and clock.
2. `io_poll()`: every 50 ms both Clicks are read and both outputs written again. The RPT 200 AR is asked every 250 ms.
3. `out_task()` and `seq_task()`: the interlock and the fault checks every pass, the mode's sequence every 100 ms.
4. The run time, the trend sample (once a second) and one command line from the text port, if any.
5. `lv_timer_handler()` (screens refresh at 2 Hz, the moving readings at 10 Hz), the watchdog kick, 1 ms delay.

The project folder holds `main.c`, the two configuration headers, `CMakeLists.txt` and NECTO's own files. The rest is in four folders:

| Folder | Holds |
| --- | --- |
| `lib/` | The libraries that do not depend on what the controller controls, written so that another controller on the same board can use them unchanged: `board`, `net`, `store`, `hours`, `events`, `trend` and `uikit`. `lib/README.md` describes them |
| `clicks/` | The Click boards and the RPT 200 AR gauge |
| `app/` | The modes and faults, the outputs and their interlock, the gauges, the settings and the command set |
| `screens/` | The frame (header, status strip, STOP) and the pages |

| File | What it does |
| --- | --- |
| `xgc_config.h` | Build options: the link, which socket holds which Click, the text port and the default IP address, the version |
| `lib_config.h` | What the libraries take from this build: the port and the default address, the `*IDN?` name, the run time's flash address, the trend's four values. No Modbus server |
| `lib/board/` | Display and touch ports for LVGL and the backlight level (`display_px.c` is the pixel loop); `tick.c`, a millisecond clock that runs past the 49.7 day tick wrap; `extflash.c`, the SST26 serial flash driver; `rtclock.c` and `sysinfo.c`, the clock, the version and the reset cause; `fixed.c`, fixed-point text and parsing |
| `lib/net/` | `link.c`, `ethlink.c`, `eth_hw.c`: the text port over TCP. `textport.c`: the text port's reply rules and `*IDN?`, `TIME?`, `TIME SET` and `EVENT?`. `netaddr.c`: IP address text and checks |
| `lib/store/store.c` | A settings record in serial flash, two sectors in turn, CRC32, read back before it counts |
| `lib/hours/hours.c` | The run time over the controller's life, saved every 10 minutes and as the controller turns off |
| `lib/events/events.c` | The event log (100 kept) |
| `lib/trend/trend.c` | Trend rings in RAM: 600 one-second samples, 360 ten-second means and 480 one-minute means |
| `lib/uikit/` | `uikit.c`: fonts, colours, buttons and cards. `ui_popup.c`: keypad, pick lists, questions and the text page. `ui_font_*.c`: the fonts |
| `clicks/spi1.c` | The mikroBUS SPI lines, bit-banged, and the two Clicks' control pins |
| `clicks/adswio.c` | AD-SWIO Click: four-byte frames with a CRC-8, set-up, the two ADC readings, channel A's output, each read tried up to 3 times |
| `clicks/dio.c` | DIGI I/O Click: frames with or without the chip's CRC-5 (found at start-up), set-up, the pilot output, the three inputs and the output faults, its 600 ms watchdog |
| `clicks/rs485.c` | RS485 8 Click: USART2 with DMA both ways |
| `clicks/rpt200.c` | The RPT 200 AR on the Pfeiffer Vacuum protocol: the pressure asked every 250 ms, the checksum, the gauge's refusals, its error code every 5 s |
| `clicks/io.c` | The Clicks as one set of readings and two outputs: the 50 ms poll, a board that misses 3 reads held off and set up again every 2 s, the start-up wait |
| `app/gauges.c` | Volts to pressure, the valid range, and the pressure as text |
| `app/outputs.c` | The only way to the two outputs: the interlock and its dead time, the pump valve's position by its switches, and both valves as the screens show them |
| `app/seq.c` | The modes and their steps, the start checks, STOP, Off and turning on, Manual, the faults F-1 to F-5, the warning W-1 |
| `app/cfg.c` | The settings: edits in use at once, Save, Undo, Factory reset; the record itself is kept by `lib/store` |
| `app/valvelog.c` | How long the pump valve's last open and shut took, kept in serial flash |
| `app/trendlog.c` | The trend sample each second: both pressures, the helium valve and the pump valve |
| `app/remote.c` | The command set on the text port |
| `screens/ui.c` | Screen frame: header, status strip, STOP, the screens' open and Back; the Power options question; the Off and turning on screens; the backlight |
| `screens/ui_home.c` | Home with its process drawing, the Mode page and the Menu |
| `screens/ui_valves.c` | Valves (Manual) |
| `screens/ui_events.c` | Events (with the fault detail) and Diagnostics |
| `screens/ui_settings.c` | Mode settings, Pump, Gauges and System pages, the IP address page; Save, Undo, Factory reset and Restart |
| `screens/ui_trend.c` | Trend page and the strip's sparkline |
| `screens/ui_img_logo.c`, `screens/ui_font_hdr_16.c` | The logo shown when turned on, and the header's capital delta |

## Screens

480x272, ISA-101 style: grey for normal, colour only for a running mode or an abnormal state. Every screen has a header, a status strip and STOP on the bottom row. The header has Home and Back icons at the left (on Home the power icon), the title, the yellow save icon while a setting in use is not saved, and the mode on the right on a panel the header's height: IDLE and MANUAL on grey, each automatic mode on its own colour, FAULT on red. A keypad, a question or a list is a popup over the dimmed page.

At power-up the screen is black from the first frame (the Off screen). Turning it on shows the MercShore xGC logo on white with a bar that fills in uneven steps, then Home; the firmware version and build date are in the corner. The bar holds, with "Connecting to the I/O boards" under it, until both Clicks have answered or 10 s have passed.

Display formats: pressures to three figures, plain from 1 mb up and in exponent form below; helium openings to 0.1 %; dates DD/MM/YY; mb on the screens, mbar on the text port. Fonts are Montserrat Medium 12, 16 and 26 px, and 40 px digits. The display is driven over the SSD1963's 16-bit 8080 bus, bit-banged on GPIOE (WR on PF11); the backlight level is the SSD1963's PWM. LVGL heap: 64 KB in CCM; the simulator has the same 64 KB.

Each screen is described in `docs/operation-manual.md`, section 5, and shown in `docs/screens/`.

## Gauges

Both gauges are on the Pfeiffer PCR 280's law, 1 V a decade: `P = 10^(V - 5.5)` mb, so 2.5 V is 1E-3 mb and 8.5 V is 1000 mb. A signal from 0.5 to 9.5 V is a reading. Outside that for 1 s there is no reading and F-2 latches. A reading above 1500 mb (8.68 V), the top of the PCR 280's measuring range, for 1 s raises warning W-1 until it has been back in range for 1 s; the mode carries on. The RPT 200 AR does the same above 1200 mb.

The sample space gauge is chosen on Menu > Gauges:

| Choice | Tag | Read on |
| --- | --- | --- |
| PCR 280 via OmniControl | PT-3 | AD-SWIO Click channel D, from the OmniControl's analogue output on the rear 15-pin D-sub |
| PCR 280 direct | PT-2 | AD-SWIO Click channel C, from a PCR 280 on the rear DIN socket |
| RPT 200 AR on RS-485 | PT-4 | The RS485 8 Click. The gauge is asked for its pressure every 250 ms. The reading is good while the last good reply is under 750 ms old. A reply of under range reads as 1E-4 mb. A reply above 1200 mb, the top of the gauge's range, reads as 1200 mb and raises W-1 |

The pump line gauge PT-1 is a PCR 280 on channel B.

## Interlock and watchdogs

`app/outputs.c` is the only code that writes the two outputs, for the modes, Manual and the text port alike:

- The helium valve opens only with the pump valve pilot off for 200 ms and the pump valve shown shut by its switches.
- The pilot comes on only once the helium command has been 0 for 200 ms.
- While the helium valve is open, the command goes to 0 at once when the pump valve stops showing shut.
- STOP, every fault, Shut down and the end of a mode write both outputs off.

With Disable valve switches On, the switches are not read: the pump valve counts as moved once the valve switch wait (Alarm after) has passed since the command.

Three things act when the firmware stops:

- The STM32's independent watchdog restarts the controller within about 4 s. The first act of every start is to reset both Clicks and write both outputs off.
- The MAX14906 on the DIGI I/O Click has its own SPI watchdog, set to 600 ms. If the firmware stops writing to it, it switches the pilot off by itself.
- The AD74412R on the AD-SWIO Click keeps channel A's voltage until the restart resets it.

## Storage

Serial flash (survives reflashing; neither the application nor mikroBootloader erases it):

| Address | Holds |
| --- | --- |
| 0x7E6000 and 0x7E7000 | How long the pump valve's last open and shut took |
| 0x7E8000 and 0x7E9000 | The run time, in whole minutes |
| 0x7EA000 and 0x7EB000 | Settings record, written to the two sectors in turn with a CRC32 and read back before it counts. A record in an older layout loads through a converter, with any setting it lacks at its factory value. With no record that can be read, the controller starts on the factory settings and says so in Events |

Purged is not stored: every start is not purged. The trend and the event log are in RAM and empty after a restart.

## Build and flash

- `firmware/xgc_config.h` sets the build. The text port is on TCP 5025, on a static IP address only: the one saved from Menu > System, else `XGC_IP`, 192.168.1.101/24 (mask 255.255.255.0). There is no gateway, so the controller answers on its own subnet only. `XGC_LINK_ETHERNET 0` is for host builds only (the simulator).
- Set commands are taken only while Menu > System > Network control is On; while it is Off (the factory setting) they are refused. That switch is the only gate.
- Build Debug in NECTO (Clean first after `CMakeLists.txt` changes). The Release SSD1963 library leaves the display blank. `firmware/CMakeLists.txt` keeps the SDK libraries and the hardware drivers at -O0 (`lib/board/display_lvgl.c` and the bit-banged drivers must stay -O0) and compiles LVGL, the pixel loop, `lib/uikit/` and the screens at -O2. About 660 KB of flash; static RAM about 91 KB of the 128 KB SRAM, with the LVGL heap in the 64 KB CCM.
- The linker script `.meproject/setup/FileLinker/stm32f407zg.ld` is patched so `.ccmram` is `(NOLOAD)`, keeping the LVGL heap out of the flash image. If NECTO regenerates this file, re-apply the patch.
- NECTO's build folders, `compile_commands.json` and `.cache/` are not tracked: NECTO makes them again on every build. NECTO rewrites `.meproject/config.json`: before a pull, `git stash` or `git checkout -- firmware/.meproject/config.json`.
- Flash over USB-C with mikroBootloader. Check `*IDN?` after flashing (the version is its last field).
- `tools/check.sh` runs the PC tests, the simulator build and its tests, and the Frappy driver's tests (`tools/README.md`).
