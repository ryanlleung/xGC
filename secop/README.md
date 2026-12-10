# xGC Frappy driver

A [Frappy](https://github.com/SampleEnvironment/frappy) driver for the xGC exchange gas controller. It runs on a Frappy server, holds the connection to the controller's text port (TCP 5025) and gives SECoP clients the controller as six modules.

## Set-up

1. Use the Frappy the server already runs. On a machine without one, install it with `pip install frappy-core`.
2. Put the `secop` folder on `PYTHONPATH`, or copy `frappy_xgc` next to the server's other driver packages.
3. Copy `cfg/xgc_cfg.py` into the server's configuration folder. Make one copy per board, each with its own node name and SECoP port.
4. Set the board's address in the `XGC_URI` environment variable, or edit the default in the file. The form is `tcp://<address shown on the screen>:5025`.
5. On the board, turn Menu > System > Network control On.
6. Start the server:

   ```
   frappy-server -c xgc_cfg.py xgc
   ```

The board takes one connection on port 5025 at a time, and a new one replaces the old. While the Frappy server is connected, close any terminal on that port.

## Modules

| Module | What it is | Used for |
| --- | --- | --- |
| `mode` | The controller mode and its sequence | Starting a mode, ending it, following its step |
| `sample_space` | Sample space pressure | Reading the pressure, writing the Low temp setpoint |
| `pump_line` | Pump line pressure | Reading only |
| `helium_valve` | Helium valve opening | Reading only |
| `pump_valve` | Pump valve position, from its valve switches | Reading only |
| `system` | The whole controller | Faults and reset, turning on, the helium supply, the clock, the event log, the firmware version, the run time |

## A first session

The board starts OFF at every power-up.

1. Run `_turn_on` on `system`. The board is then in Idle with both valves off.
2. Write `PURGE` to `target` on `mode`. `status` reads BUSY with the step (`PURGE 1/3 PUMP`). At its end Purge sets `_purged` and goes on into Low temp: `value` and `target` read `LOW_TEMP`.
3. Write `_setpoint` on `sample_space` to change the Low temp setpoint. Low temp takes it at its next fill.
4. `stop` on `mode` ends the mode with both valves off.

## Parameters and commands

In the tables, R is a parameter that is read, RW one that is also written, and C a command.

### `mode`

| Name | | What it is |
| --- | --- | --- |
| `value` | R | `IDLE`, `PURGE`, `LOW_TEMP`, `HIGH_TEMP`, `SAMPLE_CHANGE`, `MANUAL` or `OFF` |
| `target` | RW | `IDLE`, `PURGE`, `LOW_TEMP`, `HIGH_TEMP` or `SAMPLE_CHANGE`. Writing a mode starts it, with the board's start checks. Writing `IDLE` ends the running mode, as `stop` does. Writing the mode that runs does nothing. It follows the board when the mode changes by itself (Purge into Low temp, a fault into Idle) |
| `status` | R | See [Status](#status) |
| `stop` | C | End the running mode, switch both valves off and go to Idle (`STOP`) |
| `_step` | R | The mode and its step as the screen gives it: `PURGE 2/3 FILL`, `LOW TEMP HOLD` |
| `_purged` | R | True once Purge has ended. `LOW_TEMP` and `HIGH_TEMP` need it |

A mode is changed through Idle: a start while another mode runs is refused (`ERR 220` `Go to Idle first`). Manual is on the screen only.

### `sample_space`

| Name | | What it is |
| --- | --- | --- |
| `value` | R | Sample space pressure, mbar |
| `_setpoint` | RW | Low temp setpoint, 0.1 to 100 mbar. Writing it saves it on the board, as in Mode settings. It must be above the Band min setting (`ERR 212`) |
| `_gauge` | R | The sample space gauge, set on the board's Gauges page: `PCR 280 via OmniControl` (its analogue signal on J1), `RPT 200 AR` (on RS-485) or `PCR 280 direct` (on the rear DIN socket) |

### `pump_line`, `helium_valve`, `pump_valve`

| Module | `value` |
| --- | --- |
| `pump_line` | Pump line pressure, mbar |
| `helium_valve` | Helium valve opening as the board commands it, % |
| `pump_valve` | `SHUT`, `OPEN`, `MOVING` or `FAULT` (both valve switches closed, or a switch wire cut) |

### `system`

| Name | | What it is |
| --- | --- | --- |
| `_alarm_text` | R | The latched faults, each tag with its detail as the screen's Cause row has it: `F-3 Helium supply switch PSL-1 open for 2 s`. Several are joined by `; `. Empty if none |
| `reset` | C | Clear latched faults whose cause has gone, as Reset fault on the screen. While a cause is still there it is refused with the board's reason (`ERR 210`) |
| `_turn_on` | C | Turn the controller on from OFF, as a double tap on the screen: Idle. Does nothing when the controller is on |
| `_helium_supply` | R | The helium supply switch: `OK` or `LOW`. Empty when the I/O board does not answer |
| `_time` | R | The board clock, `2026-12-07 14:30:00`. Empty when the clock is not set |
| `_sync_time` | C | Sets the board clock from the clock of the computer the Frappy server runs on, and gives back the board clock as it then reads |
| `_events` | C | Argument 1 to 100. Gives that many events from the board's log, newest first, each `date time, tag, text` |
| `_last_event` | R | The newest event in the log, in the same form |
| `_firmware` | R | Firmware version |
| `_serial` | R | Chip id of the board |
| `_run_time` | R | Time the controller has been powered over its life, h, in 0.1 h. The board saves it every 10 min and at Shut down; nothing resets it |

### What the driver does not reach

- Manual (Valves control), Shut down and every setting other than the Low temp setpoint are on the touchscreen only.
- The link module (`xgc_io`) is not exported, so no SECoP client can send raw text commands.

## Status

`status` on `mode` follows the board. The first row that applies gives it.

| Board state | `mode` status |
| --- | --- |
| A fault latched | ERROR, naming the fault |
| OFF | DISABLED |
| Purge running | BUSY, with the step |
| Any other mode | IDLE, with the step |

`sample_space` and `pump_line` read ERROR when their gauge gives no reading. `pump_valve` reads ERROR at `FAULT` or when the I/O board does not answer, and BUSY while the valve moves.

## How it behaves

### Polling

Each poll sends its queries on one line, every second.

| Poll | Line sent |
| --- | --- |
| Mode | `MODE?;STEP?;PURGED?;ALARM?` |
| Sample space | `PRESSURE?;SETPOINT?` |
| Pump line | `PRESSURE?` |
| Helium valve, pump valve | `VALVES?` |
| Faults, helium supply | `ALARM?;HELIUM?` |

The newest event is read every 5 s (`EVENT? 1`), and the clock, firmware version and run time every 10 s (`TIME?`, `*IDN?`, `HOURS?`), as is the sample space gauge's model (`GAUGE?`). The driver also sends `*IDN?` when it connects, and `MODE <mode>`, `STOP`, `SETPOINT`, `ALARM RESET`, `TURN ON`, `TIME SET` and `EVENT? <n>`.

### Network control

The board takes set commands only while Menu > System > Network control is On. While it is Off the readings, the clock and the event log still read, and every change comes back as `Read only over the network` (`ERR 211`).

### Event log

The board keeps its last 100 events and empties the log at a restart. The board sends each event's age, not its date. The driver works the date and time out with the server's clock, so they are right whether or not the board clock is set.

## Errors

An `ERR` from the board comes back to the SECoP client as an error with the board's text. The refusals of a start:

| Code | Board's text |
| --- | --- |
| `ERR 211` | `Read only over the network` |
| `ERR 213` | `Controller is off: turn it on first` |
| `ERR 220` | `Go to Idle first` |
| `ERR 203` | `Reset the fault first` |
| `ERR 205` | `No valid pressure` |
| `ERR 222` | `No helium supply` |
| `ERR 224` | `Pump valve not shown shut` |
| `ERR 223` | `Pump not ready` |
| `ERR 221` | `Purge first` (`LOW_TEMP`, `HIGH_TEMP`) |

## Files

| File | Holds |
| --- | --- |
| `frappy_xgc/xgc.py` | The driver: `XgcIO`, `Mode`, `SampleSpace`, `PumpLine`, `HeliumValve`, `PumpValve`, `System` |
| `cfg/xgc_cfg.py` | A Frappy configuration for one board |
| `tests/fake_xgc.py` | A stand-in board, for testing without hardware |
| `tests/run.py` | Runs the driver against the stand-in board or the simulated board |

## Tests

```
pip install frappy-core
python secop/tests/run.py
python secop/tests/run.py --sim
```

| Run | The board is | Needs | Time |
| --- | --- | --- | --- |
| `run.py` | `tests/fake_xgc.py`. It reaches the faults, OFF, Network control Off and the gauge and valve failures through `TEST` lines that a real board does not have | Python, frappy-core | 20 s |
| `run.py --sim` | The firmware compiled to WebAssembly (`simulator/tests/tcp-board.js`), run twenty times faster than the clock and started three times: Network control On, Off, and OFF as at power-up (then turned on with `_turn_on`) | Python, frappy-core, node | 30 s |

The test checks the readings, the firmware version, the run time and the sample space gauge model; the start checks (Purge first, Go to Idle first); the setpoint and its range; a whole Purge going on into Low temp; High temp, Sample change, `stop` and `IDLE`; the clock and the event log; and, on the stand-in board, each fault and `reset`, the helium supply, a gauge and the pump valve failing, Network control Off and OFF.
