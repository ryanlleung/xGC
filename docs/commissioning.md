# xGC commissioning and troubleshooting

How to put an xGC into service on a cryostat, and what to check when it does not behave. Day-to-day operation is in the [operation manual](operation-manual.md); section numbers below refer to it. The wiring is on sheet XGC-E-001 in [`hardware/wiring/schematic/`](hardware/wiring/schematic/xgc-wiring-schematic.pdf) and the channels the firmware reads and drives are in [`firmware.md`](firmware.md).

## Before power

1. Connect the earth stud E1 to the rack earth.
2. Check the inside wiring: 24 V from the PoE splitter on terminal 5 of the 24 V bridge, 0 V on terminal 1 of the 0 V bridge, 12 V from the DC-DC converter on the main board terminal TB1, and 24 V on no Click terminal but the DIGI I/O Click's V24.
3. Check that the splitter is set to 24 V and that SW1 on the main board is on.
4. Check the one 0 V to chassis earth bond, from the splitter to E1.
5. Check each signal against the channel table in `firmware.md`: the helium valve driver FV-1 on the AD-SWIO Click's A (terminals A1+ and A1-), the pump line gauge PT-1 on B (A2+, A2-), the sample space gauge on C (PT-2: A3+, A3-), on D (PT-3: A4+, A4-) or on the RS485 8 Click (PT-4: RS+, RS-), the pump valve pilot XV-1 on the DIGI I/O Click's 1 (D1), the shut switch ZSC-1 on 2 (D2), the open switch ZSO-1 on 3 (D3) and the helium supply switch PSL-1 on 4 (D4).
6. Connect the gauges, the pump line and the sample line, and the helium supply.

## First power-up

1. Connect the PoE cable. The screen stays black (Off) with "Double tap to turn on".
2. Double tap. The logo and bar show, then Home opens in Idle with both valves shut.
3. Menu > System: check the firmware version. Set the IP address and mask for the instrument subnet, Use, and restart. Every controller starts at 192.168.1.101/24.
4. Set the clock over the text port: `TIME SET 2026-11-23 09:00:00`. Where a Frappy server runs the driver, `_sync_time` on its `system` module does the same from the server's clock.
5. Menu > Diagnostics: Analog I/O B and the sample space gauge's channel (D, or C for the PCR 280 direct) read the gauges' volts, between 0.5 and 9.5 V. Digital I/O 2, ZSC-1, reads 24 V (the pump valve shut), 3, ZSO-1, reads 0 V, and 4, PSL-1, reads 24 V with the helium supply on.

## Gauges

1. Menu > Gauges: tap the sample space gauge's Model card and pick the gauge fitted: PCR 280 direct, PCR 280 via OmniControl or RPT 200 AR on RS-485.
2. With an OmniControl, set its analogue output to pass on the gauge's own signal, 1 V a decade.
3. With an RPT 200 AR, set its address switch to 1.
4. Check both readings. With the pump running the pump line reads at or below the Ready level. A sample space at room pressure reads about 1000 mb.

## Valves

1. Menu > Valves control. With the pump running and the pump line at or below the Ready level, tap Open on the pump valve. Its position reads Open and the switches read "On / Off". Tap Shut: Shut and "Off / On".
2. Menu > Pump settings > Switches shows how long the valve took to open and to shut. Set Alarm after above the longer of the two, and Save.
3. On Valves, Set % the helium valve to 10 %. Command, V reads 1.00 and the sample space pressure rises. Tap Shut.
4. Leave the page. Both valves shut and the controller goes to Idle.

## Modes

1. Menu > Pump settings > Valve shut: check that the pump line reading is at or below Ready at or below with the pump running. Set the ready level and the three alarm levels and times for the pump (Valve shut and Valve open tabs), and Save.
2. With the sample stick in and sealed, start Purge on the Mode page. Watch each step on the strip and on Menu > Trend: pump to Pump to, settle, fill to Fill to, for each cycle. Purge ends with Purged set and Low temp running.
3. In Low temp, watch the fill and the hold on Trend. If one pulse takes the pressure well above the setpoint, shorten Pulse or lower Opening on Menu > Mode settings > Low temp. Save.
4. Start High temp and check that the strip reads High temp pump with the pump valve open.
5. Start Sample change and check that the helium valve opens to the Flow on its tile. Set the Flow the cryostat needs.
6. Press STOP and check that both valves shut and the header reads IDLE.

Work on the cryostat, the sample stick and the pump is done by their own procedures, which this guide does not cover.

## Remote access

1. Menu > System: set Network control to On.
2. From a PC on the same subnet, connect to TCP 5025 and send `*IDN?`. The reply names the controller and the firmware version.
3. Send `MODE?;STEP?;PRESSURE?` and check the reply against the screen.
4. Change the setpoint (`SETPOINT 12`) and check the strip shows "Network: setpoint 12.0 mb".
5. If the network must only read, set Network control back to Off.

## Record

Record for each controller: the cryostat, the firmware version, the IP and MAC addresses, the sample space gauge chosen, the mode settings (Flow, Cycles, the Purge and Low temp tabs), the Pump page's levels, alarm times and Alarm after, the pump valve's open and shut times, and the date.

## Troubleshooting

| Symptom | Cause | What to do |
| --- | --- | --- |
| Screen black | The controller is Off, or has no power | Double tap. If nothing shows, check the PoE port, the cable, the splitter's power light, the 12 V on TB1 and SW1 |
| Screen dim | Screen light at 10 % after 10 min with no touch | Touch the screen |
| The bar holds at "Connecting to the I/O boards", then F-1 | A Click board not answering | Events names the board. Check that it is seated, and for the DIGI I/O Click that its 24 V field supply is on |
| F-1 Pump valve pilot | The DIGI I/O Click reports an output fault | The event names it: shorted to 24 V, overload, field supply low or missing, thermal shutdown. Check the pilot coil and its wiring |
| A pressure shows dashes, F-2 | No valid gauge signal | Menu > Gauges: the volts read between 0.5 and 9.5 V with a good signal. Check the gauge's cable and its 24 V. Check that the gauge chosen on Gauges is the one fitted |
| F-2 with the RPT 200 AR | No good reply from the gauge | The fault text gives the reason: no reply, bad checksum or refused. Check the RS-485 pair, the gauge's address switch at 1 and its 24 V. Diagnostics shows the RS-485 state |
| Start refused: No helium supply | PSL-1 is open | The cylinder, its regulator and the switch. Diagnostics shows PSL-1 at 24 V with the supply present |
| F-3 Helium supply lost | PSL-1 open for 2 s while a mode ran | As above, then Reset fault |
| Start refused: Pump not ready | The pump line is above the Ready level | Check that the pump is running. Menu > Pump settings shows the reading beside the Ready level |
| Start refused: Pump valve not shown shut | The shut switch is not closed, or both switches are closed | Menu > Valves control shows the switches as read. Check the switches and their wiring |
| F-4 Pump valve did not follow | The valve did not reach the position within Alarm after, or a switch failed | The fault text gives the switches as read. Check the helium supply that works the valve, the pilot, and the switches. Compare Alarm after with the valve's open and shut times on Menu > Pump settings > Switches |
| F-5 Pump line | The pump line stayed above the Pump line alarm level with the pump valve shut | Check the pump and the pump line for leaks |
| F-5 Pump-down stalled | A pump-down above the Pumping down alarm level stopped falling | Check the pump, and that the sample space is sealed |
| F-5 Vacuum lost | The pressure rose above the Pumped down alarm level with the pump valve open | Check the pump, the sample space seals and the fittings |
| Start refused: Purge first | Purged is not set | Run Purge. Purged is cleared at every start-up, at Shut down and when Sample change starts |
| Low temp overshoots the setpoint | One pulse lets in too much helium | Shorten Pulse or lower Opening on Menu > Mode settings > Low temp |
| Low temp refills often | The band is small for the cryostat's gas use | Raise Band or Band min |
| A Purge step does not end | The pressure has not reached Pump to or Fill to | A step has no time limit. Check the pump for a pump-down, the helium supply for a fill. STOP ends the mode |
| No network connection | Address or cable | Diagnostics > Network: No cable, No client or Connected. Put the PC on the controller's subnet. There is no gateway and no DHCP |
| Set commands answer ERR 211 | Network control is Off | Menu > System > Network control |
| Set commands answer ERR 213 | The controller is Off | `TURN ON`, or a double tap on the screen |
| Dates wrong | Clock not set | `TIME SET` over the text port, or `_sync_time` on the Frappy driver's `system` module |
| Controller restarted | The watchdog restarted it, or the power dropped | It comes back Off with both valves off. Read Events after turning on, then run Purge |
| Settings back at factory values after an update | No settings record could be read | Events says so. Enter the recorded settings again and Save |
