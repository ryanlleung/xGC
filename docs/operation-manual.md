# xGC operation manual

This manual covers day-to-day use of the xGC exchange gas controller: power-up, Shut down, the modes, Manual, the gauges, faults, settings, and remote access over Ethernet. It is written for the operator at the cryostat.

| Field | Value |
| --- | --- |
| Equipment | xGC exchange gas controller for the sample space of a cryostat |
| Hardware | MikroE Mikromedia 4 for STM32 Capacitive on its mikroBUS shield, with the AD-SWIO, DIGI I/O and RS485 8 Click boards; two Pfeiffer gauges; a Bürkert proportional helium valve; a pneumatic pump valve with open and shut switches; a Festo helium supply switch |
| Sources | Firmware source in `firmware/`, `docs/firmware.md` and `docs/text-port-commands.md` |
| Exclusions | Build and flash procedure, firmware structure (`docs/firmware.md`), the cryostat's own procedures |

## 1. Overview

The controller looks after the gas in the sample space of a cryostat. It has two valves and two gauges. The sample space gauge is one of PT-2, PT-3 and PT-4, chosen on Menu > Gauges:

| Tag | Part | What it does |
| --- | --- | --- |
| PT-2 | Sample space gauge, PCR 280 direct | Reads the pressure in the sample space, from a PCR 280 on the rear DIN socket |
| PT-3 | Sample space gauge, PCR 280 through the OmniControl | Reads the pressure in the sample space, from the OmniControl's analogue output |
| PT-4 | Sample space gauge, RPT 200 AR | Reads the pressure in the sample space, on RS-485 |
| PT-1 | Pump line gauge | Reads the pressure in the line to the pump |
| XV-1 | Pump valve | Opens the sample space to the pump. Worked by helium through a 24 V pilot, shut by a spring. An open switch and a shut switch show its position |
| FV-1 | Helium valve | Lets helium into the sample space. A proportional valve, opened in percent |
| PSL-1 | Helium supply switch | Closed while the helium supply pressure is present |

What the operator does:

- Turns the controller on with a double tap (or over the network, section 4).
- Starts Sample change before the sample stick comes out, and Purge once it is back in. Purge goes on into Low temp by itself.
- Changes to High temp or back to Low temp as the experiment needs.
- Sets the Low temp setpoint for the cryostat on Menu > Mode settings.
- Clears faults after fixing their cause.
- Shuts the controller down with the power icon on Home before switching it off (section 4).

The mode shows at the right of the header on every screen, on a panel the header's height. Each automatic mode has its own colour; with a latched fault the panel reads FAULT, in red.

| Mode | Header | What it does |
| --- | --- | --- |
| Off | The screen is black | Every power-up starts here, and Shut down ends here. Both valves are off and every start is refused |
| Idle | IDLE | Both valves shut. Every mode starts from here, and STOP and every fault end here |
| Sample change | SAMPLE Δ | The pump valve shut and the helium valve at one opening, so helium flows out while the sample stick is out |
| Purge | PURGE | Pumps the sample space out and fills it with helium, for the set number of cycles, then pumps out once more, sets Purged and starts Low temp |
| Low temp | LOW TEMP | Holds the sample space at the setpoint by adding helium |
| High temp | HIGH TEMP | Pumps the sample space out and keeps the pump valve open |
| Manual | MANUAL | The operator works one valve at a time on Menu > Valves control |

The controller is operated from its 4.3-inch touchscreen. It can also be read and commanded over Ethernet, through a text command port on TCP port 5025 (section 9). The USB-C port is for flashing only.

## 2. Safety and limits

The controller has no hardware interlock. Everything below is done by the firmware.

- **Never both valves open.** The helium valve opens only with the pump valve pilot off for 0.2 s and the pump valve shown shut by its switch. The pump valve opens only once the helium valve command has been 0 for 0.2 s. If the pump valve stops showing shut while the helium valve is open, the helium valve shuts at once. The rule holds in every mode, in Manual and over the network.
- **STOP** on the bottom row of every screen ends the mode at once, switches both valves off and goes to Idle. It is white with a red edge in Idle and red while a mode runs. STOP acts on the first touch even when the screen is dimmed (section 4).
- **No valve moves at power-up.** Every power-up and restart starts Off with both valves off. A double tap on the screen turns the controller on, and so does `TURN ON` over the network while Network control is On. Purged is not kept: the sample space counts as not purged after every start and every Shut down.
- **A fault shuts both valves.** Each of the five faults ends the mode, switches both outputs off and goes to Idle. The pump valve shuts by its spring.
- **Over pressure.** The firmware has no over-pressure check. A relief valve on the sample line limits the pressure in the sample space.
- **A pump-down or a fill has no time limit.** Each step waits until its pressure is reached, however long that takes. STOP or a fault ends it.
- **Disable valve switches** (Menu > Pump settings > Switches) makes the controller take the pump valve as moved a set time after each command, without reading its switches. With it On the valve's position is not checked and F-4 is not raised. This manual gives no procedure for its use.
- **Manual** (Menu > Valves control) lets the operator open either valve. The rule above still holds, and the faults still act.
- **If the controller stops.** A watchdog restarts the controller within about 4 s, and it comes back Off with both valves off. The DIGI I/O Click switches the pump valve pilot off by itself 0.6 s after the controller stops writing to it.
- **Network control.** While Menu > System > Network control is On, anyone who can reach the controller's IP address on port 5025 can turn the controller on, start and end modes, change the Low temp setpoint, stop and reset faults. With it Off (the factory setting) the network can only read, and a network STOP is refused too. Keep the controller on the instrument network only.

Operating limits:

| Item | Limit | Source |
| --- | --- | --- |
| Board supply | 12 V on the main board terminal, from the DC-DC converter | Mikromedia 4 |
| Field supply | 24 V from the PoE splitter: the gauges, the helium valve driver, the DIGI I/O Click and the pump valve pilot | Wiring sheet XGC-E-001 |
| Gauge signal | 0.5 to 9.5 V is a reading, 1 V a decade: `P = 10^(V - 5.5)` mb. Outside it there is no reading: fault F-2. Above 8.68 V (1500 mb, the top of the PCR 280's range): warning W-1 | Firmware |
| Pressure display | Three figures: plain from 1 mb up (1013, 10.1, 9.64), in exponent form below (1.08E-1, 5.20E-4) | Firmware |
| Low temp setpoint | 0.1 to 100 mb | Firmware |
| Helium valve | 0 to 100 % in 0.1 % steps, as 0 to 10 V to the valve driver | Firmware |

## 3. Hardware and connections

| Part | What it does | Connection |
| --- | --- | --- |
| Mikromedia 4 for STM32 Capacitive (MIKROE-3618) on the Mikromedia 4 Capacitive Shield (MIKROE-3631) | Controller and 4.3 inch 480 x 272 touchscreen. Runs the modes, the screens and the Ethernet link | 12 V terminal TB1, USB-C for flashing, RJ45 Ethernet on the shield |
| AD-SWIO Click, mikroBUS 4 | Reads the two gauge signals, 0 to 10 V, 20 times a second. Gives 0 to 10 V to the helium valve driver | Channel A: FV-1. Channel B: PT-1. Channel C: PT-2, a PCR 280 on the rear DIN socket. Channel D: PT-3, through the OmniControl |
| DIGI I/O Click, mikroBUS 3 | Switches 24 V to the pump valve pilot. Reads three switches | Channel 1: XV-1 pilot. Channel 2: ZSC-1, the shut switch. Channel 3: ZSO-1, the open switch. Channel 4: PSL-1 |
| RS485 8 Click, mikroBUS 2 | RS-485 to an RPT 200 AR gauge, in use only when that gauge, PT-4, is chosen | 9600 baud, the gauge at address 1 |
| Pfeiffer PCR 280 | Pump line gauge PT-1, and the sample space gauge direct (PT-2) or through an OmniControl (PT-3) | 0 to 10 V signal, 24 V supply |
| Pfeiffer RPT 200 AR | Sample space gauge PT-4 on RS-485 | M12, 24 V supply |
| Bürkert 2871 on a Bürkert 8605 | Helium valve FV-1 and its driver | 0 to 10 V setpoint from channel A |
| Pump valve XV-1 | Pneumatic angle valve, 24 V pilot coil, a reed switch at each end of travel | Pilot from channel 1; each switch between 24 V and its input |
| Festo PEV-1/4-B-M12 | Helium supply switch PSL-1 | Normally open contact between 24 V and channel 4 |
| On-board serial flash | Settings, the run time and the pump valve's last open and shut times. Survives reflashing | |
| On-board real-time clock | Time stamps for the event log and saves | |

Power: one Ethernet cable from a PoE switch. A PoE splitter gives 24 V for the field devices, and a DC-DC converter makes the main board's 12 V from it.

Channel and pin details are in `docs/firmware.md`; the wiring drawings are in `docs/hardware/`.

## 4. Power-up, Shut down and the screen light

At power-up the controller writes both outputs off, loads the newest saved settings and shows the Off screen: black, a grey power symbol and "Double tap to turn on". Two taps anywhere on the screen turn it on: the start-up logo and bar, then Home in Idle. While the I/O boards start, the bar holds with "Connecting to the I/O boards" under it, for 10 s at the most.

1. Check the header. It reads IDLE, and the strip reads "Idle. Both valves shut".
2. Check the two pressures on Home. Dashes mean no valid reading (section 7, F-2).
3. Check the Mode button on Home. Its tag reads Purged with a cross: Low temp and High temp are refused until a Purge has completed.
4. Start a mode from the Mode page (section 6).

The checks run while the controller is Off too, so a fault is there when it is turned on.

After a restart the saved settings are kept. Settings in use but not saved are lost. The trend and the event log are in RAM and start empty.

The real-time clock keeps time through a reset. System > Date and time shows it. If the dates on saves and events are wrong, set the clock over the text port with `TIME SET` (section 9), or from the Frappy server with `_sync_time` on the driver's `system` module (`secop/README.md`). There is no clock setting on the screen.

### Power options: Shut down and Restart

Before switching the controller off, tap the power icon at the top left of Home, or Power on Menu > System. The Power options question reads "Both valves stay shut while the controller is off." and has Cancel, Restart and Shut down. It opens only in Idle; while a mode runs it answers "Go to Idle first. STOP ends the mode."

- **Shut down** turns the controller Off at once. Both valves are already shut in Idle. Purged is cleared, and the run time is saved. It is now safe to switch off.
- **Restart** restarts the controller after 1 s. It starts Off, as at power-up.

While Off the controller still reads the gauges and answers queries, but refuses every start. A double tap, or `TURN ON` over the network, turns it on.

Shut down and Restart are on the screen only.

### Turning on over the network

While Network control is On, the network can turn the controller on from Off: `TURN ON` on the text port, or `_turn_on` on the Frappy driver's `system` module (section 9). It does what the double tap does: the screen shows the start-up logo and bar, then Home in Idle. No valve moves.

### Screen light

The controller dims the backlight when nobody is using the screen:

- After 10 minutes with no touch the screen dims to 10 %. The first touch brightens it and does nothing else: it reaches no button until the finger lifts. STOP is the exception and always stops on the first touch.
- A new fault, any message on the strip and a set taken over the network also brighten it.
- While Off the screen goes dark 30 s after the last touch (or the power-up). A tap lights it and counts as the first tap of the double tap.

A question or a keypad left untouched closes after 60 s, as Cancel does. A page left untouched goes back to Home after 10 minutes, except Trend. When Valves control goes back this way, Manual ends and both valves shut.

## 5. Screens

Every screen has the same frame:

- **Header.** At the left the Home and Back icons; on Home the power icon takes their place. Then the page title. Left of the mode panel the yellow save icon shows while a setting in use differs from the last save; a tap asks "N changes in use, not saved: lost at a restart. Save?" with Cancel and Save. At the right the mode panel.
- **Status strip** on the bottom row, with STOP at its right. It shows the mode and its step ("Purge 1/3 pump, to 2.00E-2 mb", "Low temp hold", "Idle. Both valves shut") with a sparkline of the sample space pressure over the last 5 minutes; a tap on the sparkline opens Trend. A fault takes the whole strip, in red, with Reset fault; a tap on the fault's text opens its detail. A refused start shows its reason. A set taken over the network shows for 5 s ("Network: setpoint 15.0 mb").
- **Popups.** A keypad, a question or a list opens over the dimmed page. Back, Cancel or a tap on the greyed strip closes it and nothing is applied.
- **Side column.** On the settings pages the right column holds Help, Save and Undo.

Colour follows the ISA-101 convention: grey when normal, colour only for a running mode or an abnormal state.

A change of a valve, a switch or an I/O board shows on the screen within 0.1 s.

| Screen | How to reach it | What it shows and does |
| --- | --- | --- |
| Home | Home icon | Title "Exchange gas controller". The process drawing: the helium bottle and the helium valve with its opening, the pump valve with its position, the pump and the pump line gauge with its reading, and the cryostat with the sample space reading. Each line is a pipe filled with the gas in it, by the gauge that sees it, as the cryostat is: empty at 1 mb and below, blue with helium, grey with other gas, stronger at a higher pressure, red with no reading. The pump line is blue while helium is pumped out of the sample space. The bottle is an outline, red with no supply; its pipe is a darker blue with the supply switch closed. The pump valve reads Moving and is grey from a command until its switches show it there, for the Alarm after time at the most (then where its switches show it); with Disable valve switches On it shows the position commanded at once. It is outlined red when its switches cannot be read. The helium valve shows its opening while it is open, and a Low temp pulse for 0.6 s from its start. The cryostat is blue with helium in it and grey with gas that is not known to be helium, stronger at a higher pressure. The bar beside it is the sample space pressure on a log scale, with the running step's target marked (Pump to while Purge or Low temp pumps, Fill to while Purge fills, the setpoint through Low temp; none in High temp). On the right: Mode (with its Purged tag, a tick or a cross, and an arrow), the IP tile (a tap opens System), Menu and STOP |
| Mode | Mode on Home | Four tiles in the order of the work: Sample change (with its Flow, % box), Purge (with its Cycles box), then Low temp over High temp. A tap starts the mode. The running mode's tile reads Running. A tile that cannot start is grey and says why (Purge first) |
| Menu | Menu on Home | Nine tiles: Trend, Events, Mode settings; Pump settings, Valves control, Gauges; System, Diagnostics, Dark mode. Dark mode switches every screen to dark colours at once, and the tile then reads Light mode; the choice is saved as it is set |
| Trend | Menu > Trend, or a tap on the sparkline | The sample space pressure and the pump line pressure on log axes in whole decades, with shading while the pump valve or the helium valve is open. Range is 1, 2, 5, 10 or 30 min or 1, 2, 4 or 8 hours, chosen with the Up and Down buttons |
| Events | Menu > Events | The events in one list with the newest first. The latched faults are on top in red; a tap opens the fault detail: Cause, Controller (what it did), Check and Reset when, with Next fault, Reset fault and Close. Under them the last 40 events, each the date, time and tag over the text. Reset fault is in the side column |
| Mode settings | Menu > Mode settings | Tabs Purge and Low temp (section 8) |
| Pump settings | Menu > Pump settings | Tabs Valve shut, Valve open and Switches, by the pump valve's state (sections 7 and 8). Valve shut: the pump line reading beside Ready at or below, and the Pump line alarm. Valve open: the Pumping down alarm and the Pumped down alarm. Each alarm's card has its level and its time in shaded boxes, and reads what it does now. Switches: how long the valve took to open and to shut the last time a step of a mode or Valves control moved it, beside Alarm after, and the Disable valve switches toggle |
| Valves control | Menu > Valves control | A card for each valve. Pump valve: its position, the open and shut switches as read ("Off / On" is shut) and the pump line pressure. Helium valve: its opening, the command in volts and the sample space pressure. Under them Open, Shut, Set % and Shut (section 6, Manual) |
| Gauges | Menu > Gauges | Each gauge's reading on a log bar marked from 1E-3 to 1k mb, the bar going on past each end mark as far as the 1E-3 label reaches past its mark, and beside it the gauge's model and its signal in volts (for the RPT 200 AR, the data of its last reply). A tap on the sample space gauge's Model card, in Idle, picks the gauge (section 8) |
| System | Menu > System, or the IP tile on Home | IP address & mask (a tap opens its page), MAC address, Date and time, Network control (On: network can set, or Off: network read only), Firmware, Run time in hours, Factory reset and Power |
| Diagnostics | Menu > Diagnostics | Every I/O channel as read or written. Analog I/O: A FV-1, B PT-1, C PT-2 (Spare unless the PCR 280 direct is chosen), D PT-3, in volts. Digital I/O: 1 XV-1, 2 ZSC-1, 3 ZSO-1, 4 PSL-1, as 24 V or 0 V. Each is marked as an input or an output. Also the up time, the network (No cable, No client or Connected) and RS-485. ---- means the board is not answering |

Keypads: a tap on a value box opens a number pad, with the title and the value in use on the left and the entry on the right. Set applies the value. A value outside the range is refused with the range.

Short messages: a refused action puts its reason on the screen, for example "Go to Idle first. STOP ends the mode." or "Purge first. Low temp and High temp start from a purged sample space."

## 6. The modes

Every mode starts from Idle, on the Mode page. A tap on another mode's tile while one runs asks "Change to X? Y ends first.": the running mode ends with both valves off and the next one starts. STOP ends any mode.

### Start checks

A start is refused, with the reason on the screen, unless all of these hold:

| Check | Reason shown |
| --- | --- |
| The controller is on | Controller is off: turn it on first |
| No fault is latched | Reset the fault first |
| Both gauges have a reading | No valid pressure |
| The helium supply switch PSL-1 is closed | No helium supply |
| The pump valve is shown shut by its switches | Pump valve not shown shut |
| The pump line is at or below the Ready level | Pump not ready |
| For Low temp and High temp: Purged is set | Purge first |

In Idle the strip names the first check that fails ("Pump not ready: pump line 2.28 mb").

### Sample change

Use it while the sample stick is out. The pump valve shuts, then the helium valve opens to the Flow set on the mode's tile (50 % from the factory) and stays there until the mode ends, whatever the pressure. Starting Sample change clears Purged; when Purged is set, the controller asks first ("Start Sample change? Purge will be cleared."). The Flow can be changed while the mode runs and is in use at once.

### Purge

Use it after the sample stick is back in and sealed. Starting Purge clears Purged. Each cycle has four steps:

1. Pump: the pump valve opens until the sample space reads at or below Pump to.
2. Shut: the pump valve shuts and its shut switch closes.
3. Settle: both valves stay shut for the Settle time.
4. Fill: the helium valve opens to Opening until the sample space reaches Fill to.

After the last cycle the sample space is pumped out once more. Purged is then set and Low temp starts by itself. If a start check fails at that point, the controller goes to Idle with Purged set and the event log says why.

The number of cycles is in the Cycles box on the Purge tile (3 from the factory, 1 to 10).

### Low temp

Low temp holds the sample space at the setpoint by adding helium. It cannot lower the pressure while holding.

1. If the pressure at the start is more than the band above the setpoint, the sample space is first pumped down to Pump to.
2. Both valves stay shut until the reading is steady.
3. Fill: below half the setpoint the helium valve stays at Opening. From there to the setpoint it opens in pulses of the Pulse length, and after each pulse both valves stay shut until the reading is steady, for the Settle time at the most.
4. Hold: both valves shut. When the pressure falls below the setpoint less the band, the fill starts again and goes back up to the setpoint.

The band is Band % of the setpoint, or Band min if that is bigger. With the factory values (setpoint 10 mb, Band 10 %, Band min 5 mb) helium is added below 5 mb.

The setpoint is on Menu > Mode settings > Low temp, and can be changed while Low temp runs. It is also set over the network (`SETPOINT`).

### High temp

One step, High temp pump: the pump valve opens and stays open until the mode ends. It has no target pressure.

### Manual

Menu > Valves control works the valves by hand, from Idle. The first change starts Manual.

- Open and Shut work the pump valve.
- Set % opens a keypad for the helium valve's opening; Shut beside it shuts the helium valve.
- One valve at a time: with one open, the other is locked out until the first is shut ("Manual. Helium 25 %: pump valve locked out").
- With no helium supply, Open and Set % are grey.
- While another mode runs, the page only shows the valves.

Manual ends with the page. Leaving with a valve open asks "Leave Valves control? Both valves shut and the controller goes to Idle." STOP also ends it.

## 7. Faults

Faults latch until Reset fault (on the strip, in the side column of Events, or in the fault detail), which clears only those whose cause has gone. A Reset that leaves one says so ("F-3 not reset: cause still present"). Every fault ends the mode, switches both valves off and goes to Idle; a start is refused until the fault is reset. Tap a fault on Events, or its text on the strip, for its detail: Cause, Controller, Check and Reset when. The one warning, W-1, is below the faults.

| Fault | Cause | Check | Reset |
| --- | --- | --- | --- |
| F-1 I/O board fault | The AD-SWIO Click or the DIGI I/O Click stopped answering, or the DIGI I/O Click reported a fault on the pump valve pilot output: shorted to 24 V, overload, 24 V field supply low or missing, thermal shutdown, or its watchdog. Checked in every mode, in Idle and while Off. The event names the board | That both Click boards are seated. For an output fault, the 24 V field supply and the pilot wiring. A board that stops answering is set up again every 2 s | Once both boards answer and the output fault has cleared |
| F-2 Pressure signal lost | A gauge signal outside 0.5 to 9.5 V for 1 s, or, with the RPT 200 AR, no good reply for 0.75 s and then 1 s more: the gauge is unplugged, off or failed. Checked in every mode, in Idle and while Off | The gauge, its cable and supply; an RPT 200 AR's address switch at 1. Gauges shows the volts or the reply. The gauge chosen on Gauges must be the one fitted | Once both gauges read again |
| F-3 Helium supply lost | The helium supply switch PSL-1 open for 2 s while a mode runs, Manual included. In Idle an open switch raises no fault; starts are refused | The helium cylinder, its regulator and the supply switch | Once PSL-1 closes again |
| F-4 Pump valve did not follow | The pump valve's switches did not show the commanded position within Alarm after (5 s from the factory); or both switches closed for 1 s; or the valve left a position it had reached for 1 s. Also after STOP, a fault or Shut down, when the valve is not shown shut within Alarm after. Not checked with Disable valve switches On | The helium supply that works the valve, the pilot valve and the two switches. Valves control shows the switches as read | Any time |
| F-5 Pump not ready | While a mode runs, one of three alarms, each with its own level and time. Pump line alarm: with the pump valve shut, the pump line above its level (1 mb) for its time (30 s). Pumping down alarm: with the pump valve open, before the sample space has reached Pump to, the sample space above its level (10 mb) and falling less than 10 % in its time (120 s). Pumped down alarm: with the pump valve open, once the sample space has reached Pump to, the sample space or the pump line above its level (1 mb, or Pump to if higher) for its time (60 s) | That the pump is running, then the pump line, the sample space and their fittings for leaks | Once the pump line is at or below the Pump line alarm level |

Notes on F-5:

- The ready level is for the start checks only; the three alarm levels act while a mode runs.
- In High temp the Pumped down alarm starts once the sample space reaches its level, as High temp has no Pump to; it then acts above its level alone.
- A pump-down that keeps falling raises nothing, however slow, and nothing watches a pump-down between the Pumping down alarm level and Pump to (the Pumped down alarm level in High temp).
- On Menu > Pump settings each alarm's card reads Watching while it is the check in force, Not now otherwise, and Off in Idle. While it counts, its card has a yellow edge and reads the time left ("F-5 in 25 s").

### Warning W-1 Gauge over range

A gauge reads above the top of its measuring range for 1 s: a PCR 280 (PT-1, or PT-2 or PT-3 as the sample space gauge) above 1500 mb (8.68 V), or the RPT 200 AR (PT-4) above 1200 mb. Checked in every mode, in Idle and while Off. The strip reads "W-1 PT-2 over range: above 1500 mb" ("W-1 PT-4 over range: above 1200 mb") on every screen, with a yellow edge, under any fault. The mode carries on, both valves as they were, and nothing latches: the warning ends 1 s after the reading is back in range. The event log has a W-1 line as it starts and an OK line as it ends. While over range the RPT 200 AR reads 1200 mb. Above 9.5 V a PCR 280 has no reading: F-2.

The event log (Menu > Events, `EVENT?` over the text port, or `_events` on the Frappy driver's `system` module) keeps the last 100 events with a time stamp: faults, mode starts and ends, each step, settings changes and saves, and sets taken over the network. Each line carries a tag (for example MODE, STEP, STOP, CFG, IO, NET, OFF, SYS, OK, F-1, W-1). It is in RAM and empties at a restart.

## 8. Settings

The settings are on Menu > Mode settings, Menu > Pump settings, Menu > Gauges and Menu > System. Mode settings and Pump settings have Help, Save and Undo in their side column.

- **An edit is in use at once.** The keypad's Set checks the value and puts it in use straight away, with a CFG line in Events. A card whose value is in use but not saved has a dark edge on its left, the header shows the yellow save icon and the strip reads "N changes in use, not saved".
- **Save** writes everything in use to the serial flash in one go ("All settings saved 18/11/26 09:10").
- **Undo** asks ("Undo N changes? The saved settings go back in use."), then puts the last save back in use.
- **Saved as they are set:** the Cycles and Flow boxes on the Mode page, the Low temp setpoint set over the network, the IP address, Network control, Dark mode, Disable valve switches and the sample space gauge.
- **Factory reset** (Menu > System, in Idle) asks "Reset the mode and pump settings to factory and turn Disable valve switches Off? IP address, Network control and the gauge stay.", then puts the factory mode and pump settings in use, turns Disable valve switches Off and saves. The IP address, Network control, Dark mode and the sample space gauge stay.

The board keeps the last two saves, in two flash sectors in turn, and reads a save back before it counts; the older one is only used if the newer cannot be read.

| Page and tab | Setting | Factory | Range | Notes |
| --- | --- | --- | --- | --- |
| Mode page, Sample change tile | Flow, % | 50 | 0 to 100 | The helium valve's opening for the whole mode |
| Mode page, Purge tile | Cycles | 3 | 1 to 10 | |
| Mode settings > Purge | Pump to, mb | 2.00E-2 | 0.001 to 10 | Every pump-down ends here: Purge's and Low temp's |
| | Fill to, mb | 900 | 100 to 1000 | Each Purge fill stops here |
| | Opening, % | 100 | 10 to 100 | The helium valve while a Purge fill runs |
| | Settle, s | 5 | 1 to 3600 | Both valves shut between a pump-down and the fill |
| Mode settings > Low temp | Setpoint, mb | 10 | 0.1 to 100 | Must be above Band min |
| | Band, % | 10 | 0 to 90 | Percent of the setpoint |
| | Band min, mb | 5 | 0.1 to 50 | The smallest band. Must be below Setpoint |
| | Opening, % | 20 | 0 to 100 | The helium valve's one opening in Low temp |
| | Pulse, s | 0.4 | 0.1 to 30 | How long each pulse holds the opening |
| | Settle, s | 5.0 | 1 to 3600 | The longest wait for a steady reading |
| Pump settings > Valve shut | Ready at or below, mb | 0.1 | 0.001 to 10 | A mode starts with the pump line at or below it. Not above the Pump line alarm level |
| | Pump line alarm: Above, mb | 1 | 0.001 to 100 | F-5 with the pump valve shut. Not below the ready level |
| | Pump line alarm: For, s | 30 | 5 to 300 | |
| Pump settings > Valve open | Pumping down alarm: Above, mb | 10 | 0.1 to 100 | F-5 in a pump-down that has stopped falling above it |
| | Pumping down alarm: Stalled, s | 120 | 60 to 3600 | The time the sample space must fall 10 % in |
| | Pumped down alarm: Above, mb | 1 | 0.001 to 100 | F-5 with the pump valve open once Pump to is reached (in High temp, once this level is reached) |
| | Pumped down alarm: For, s | 60 | 5 to 3600 | |
| Pump settings > Switches | Alarm after, s | 5 | 1 to 30 | F-4 when the valve takes longer to open or shut |
| | Disable valve switches | Off | On or Off | Changes in Idle only. Saved as it is set (section 2) |
| Gauges | Sample space gauge | PCR 280 via OmniControl | PCR 280 direct (PT-2), PCR 280 via OmniControl (PT-3), RPT 200 AR on RS-485 (PT-4) | Changes in Idle only. Saved as it is set |
| System | IP address & mask | 192.168.1.101, 255.255.255.0 | | Its page: Address, Mask, Use and Default. Use saves it; a restart puts it in use |
| | Network control | Off | On or Off | Saved as it is set |

## 9. Remote access

The controller runs one server: the text port on TCP 5025. The USB-C port is for flashing only.

### Network and IP address

The controller has a fixed (static) IP address: the one saved on Menu > System, or the build's default 192.168.1.101 with mask 255.255.255.0. There is no gateway, so it answers only on its own subnet, and there is no DHCP or DNS, so connect by the IP address. Home shows the address in use as address/prefix (192.168.1.101/24).

To set the address, tap IP address & mask on System, type the address and the mask, press Use and restart. The address cannot be changed over the network. Put the PC on the same subnet with a fixed address: for the default, for example 192.168.1.10 with mask 255.255.255.0.

Menu > Diagnostics > Network reads No cable while the Ethernet link is down, No client with the cable in and nobody connected, and Connected while a client is connected.

### Network control

Menu > System > Network control decides whether the network may change anything. Off (the factory setting): the network can only read, and every set command answers `ERR 211`, STOP included. On: set commands are taken. The switch is saved as it is set. A set taken over the network is logged as a NET event and shows on the strip for 5 s.

### Port 5025: text commands

Port 5025 takes plain text, one command per line (upper case, ending in LF or CR LF, at most 96 characters), for a client program or a person at a terminal (PuTTY in Raw mode). One client at a time; a new connection replaces the old. There is no echo and nothing is sent unasked. A query (ending in ?) answers one line that starts with its own words, except `*IDN?`, which answers the identity line. A set command answers nothing when it is accepted, and ERR with a code and a reason when it is refused. Several commands can share a line, separated by ;.

| Group | Commands |
| --- | --- |
| Reading | `MODE?` the mode. `STEP?` the mode and its step. `PRESSURE?` the sample space and the pump line. `SETPOINT?` the Low temp setpoint. `VALVES?` the pump valve's position and the helium valve's opening. `HELIUM?` the helium supply switch. `PURGED?` 1 once Purge has completed. `ALARM?` the latched faults. `GAUGE?` the sample space gauge. `HOURS?` the run time. `EVENT?` followed by a number, the last events. `TIME?` the clock. `*IDN?` the identity and firmware version |
| Control | `TURN ON` turns the controller on from Off. `MODE PURGE`, `MODE LOW TEMP`, `MODE HIGH TEMP` and `MODE SAMPLE CHANGE` start a mode from Idle, after the start checks. `MODE IDLE` and `STOP` end the mode. `SETPOINT` sets and saves the Low temp setpoint. `ALARM RESET` resets the faults. `TIME SET` sets the clock |

Manual, Shut down, Restart and every setting other than the Low temp setpoint are on the touchscreen only. Over the network a mode starts from Idle only; the change from one running mode to another is on the Mode page. The full command table and the error codes are in `docs/text-port-commands.md`.

### Frappy (SECoP)

The Frappy driver in `secop/` runs on a Frappy server and holds the one connection to port 5025. A SECoP client of that server reaches the commands of the text port through the driver's modules: `mode`, `sample_space`, `pump_line`, `helium_valve`, `pump_valve` and `system`. While the server is connected, use it and leave port 5025 to it. `secop/README.md` lists each parameter and command.

If the client stops polling, the controller carries on as it is: it does not change mode or move a valve.

## 10. Maintenance

| Task | When | How |
| --- | --- | --- |
| Check the gauges | Whenever a reading looks wrong, and when F-2 appears | Menu > Gauges shows each gauge's reading and its volts. 0.5 to 9.5 V is in range |
| Check the pump valve | When F-4 appears | Menu > Valves control shows the open and shut switches as read. Menu > Pump settings > Switches shows how long the last open and shut on Valves control or in a mode took |
| Check the helium supply | When F-3 appears or a start is refused with No helium supply | The cylinder and its regulator. Diagnostics shows PSL-1 as 24 V with the supply present |
| Check the pump | When F-5 appears or a start is refused with Pump not ready | That the pump is running. Menu > Pump settings shows the pump line reading beside the Ready level |
| Review the event log | After a fault, and before clearing it | Menu > Events, `EVENT? 100` over the text port, or `_events` on the Frappy driver's `system` module. The log empties at a restart, so read it first |
| Save the settings | After any settings change | Save on the settings page, or the save icon in the header |
| Set the clock | When System > Date and time is wrong | `TIME SET` over the text port, in the form `TIME SET 2026-10-27 09:00:00`, or `_sync_time` on the Frappy driver's `system` module |
| Update the firmware | When a new version is released | Record the settings, then flash over USB-C with mikroBootloader. The settings are in serial flash and survive reflashing. Check the version in Menu > System, or `*IDN?` over the text port, afterwards, and compare the settings with the record |
| Clean the touchscreen | As needed | Shut down first, and switch off, or the taps will act on the screen. A soft cloth, no solvents |

Menu > System shows the run time: the hours the controller has been powered over its life. It is saved every 10 minutes and at Shut down, and nothing resets it.

If the controller stops responding, the watchdog restarts it within about 4 s. It starts Off with both valves off. Double tap the screen to turn it on, or use `TURN ON` over the network if Network control is On. Purged is cleared, so run Purge before Low temp or High temp.
