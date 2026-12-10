# xGC text port commands

The text port reads the controller and gives it its commands: turning on, starting and ending modes, the Low temp setpoint, fault reset, the clock and the event log. Manual, Shut down, Restart and every other setting require the touchscreen. The [Frappy driver](../secop/README.md) uses these commands.

Connect to TCP port 5025 (for example PuTTY in Raw mode). One client at a time; a new connection replaces the old. Send upper case ASCII, a line ending in LF or CR LF, at most 96 characters. Replies end in CR LF.

- No echo, and nothing is sent unasked: faults and mode changes go to the event log (`EVENT?`) and show in `ALARM?`, `MODE?` and `STEP?`.
- A query (ending in `?`) replies one line starting with its own words: `MODE LOW TEMP`, `VALVES PUMP SHUT HELIUM 0.0 %`, `PRESSURE NONE 1.00E-03 mbar` when a gauge has no reading.
- Pressures are in mbar with three figures in exponent form: `1.00E+03`, `9.64E+00`, `2.00E-02`.
- A set command replies nothing when accepted, and `ERR <code> <text>` when refused. End a line that sets something with a query (`MODE PURGE;MODE?`) to always get one line back.
- Commands can share a line with `;`: they run in order, the query replies come back on one line joined by `;`, and the first `ERR` ends the line. `EVENT?` is the only multi-line reply and must be on a line of its own.
- Set commands are taken only while Menu > System > Network control is On. It is Off from the factory. While it is Off every query still answers, and every other line answers `ERR 211`.

## Set commands

| Command | Action |
| --- | --- |
| `TURN ON` | Turn the controller on from Off, as a double tap on the screen: the screen shows the start-up logo and bar, then Home in Idle. No valve moves. Taken with nothing done when already on. There is no turning off from the text port |
| `MODE PURGE` / `MODE LOW TEMP` / `MODE HIGH TEMP` / `MODE SAMPLE CHANGE` | Start the mode from Idle, after the start checks. Refused with the check's code: 213, 220, 203, 205, 222, 224, 223 or 221. `MODE LOW TEMP` and `MODE HIGH TEMP` need Purged set. `MODE PURGE` and `MODE SAMPLE CHANGE` clear Purged. While another mode runs the start answers `ERR 220`: send `MODE IDLE` first |
| `MODE IDLE` | End the running mode, switch both valves off and go to Idle. The same as `STOP` |
| `MODE MANUAL` | Refused (`ERR 212 Manual is on the screen only`) |
| `STOP` | Both valves off and Idle, from any mode. As the STOP button |
| `SETPOINT <mbar>` | The Low temp setpoint, 0.1 to 100 mbar, as `10`, `0.25` or `1.00E+01`. Put in use and saved at once; Low temp takes it at its next fill. Outside the range `ERR 102`; at or below the Band min setting `ERR 212 Setpoint must be above Band min`. Does not start Low temp |
| `ALARM RESET` | Clear the latched faults whose cause has gone, as Reset fault on the screen. `ERR 210` names the faults that stay: `ERR 210 Not reset, cause still present: F-3`. Taken with nothing done when no fault is latched |
| `TIME SET <YYYY-MM-DD> <HH:MM:SS>` | Set the clock |

## Queries

| Query | Reply |
| --- | --- |
| `MODE?` | `MODE OFF`, `MODE IDLE`, `MODE PURGE`, `MODE LOW TEMP`, `MODE HIGH TEMP`, `MODE SAMPLE CHANGE` or `MODE MANUAL` |
| `STEP?` | The mode and its step: `STEP IDLE`, `STEP OFF`, `STEP PURGE 2/3 PUMP` (cycle 2 of 3; the steps are `PUMP`, `SHUT`, `SETTLE` and `FILL`), `STEP PURGE FINAL PUMP`, `STEP LOW TEMP PUMP`, `STEP LOW TEMP SHUT`, `STEP LOW TEMP SETTLE`, `STEP LOW TEMP FILL`, `STEP LOW TEMP HOLD`, `STEP HIGH TEMP PUMP`, `STEP SAMPLE CHANGE SHUT`, `STEP SAMPLE CHANGE FLOW`, `STEP MANUAL` |
| `PRESSURE?` | `PRESSURE 1.00E+03 1.00E-03 mbar`: the sample space, then the pump line. `NONE` in place of a gauge with no reading |
| `SETPOINT?` | `SETPOINT 1.00E+01 mbar`: the Low temp setpoint |
| `VALVES?` | `VALVES PUMP SHUT HELIUM 0.0 %`. The pump valve by its switches: `SHUT`, `OPEN`, `MOVING` (neither switch closed), `FAULT` (both closed) or `NONE` (the DIGI I/O Click not answering). The helium valve's opening as commanded, 0.0 to 100.0 % |
| `HELIUM?` | `HELIUM OK` with the helium supply switch closed, `HELIUM LOW` with it open, `HELIUM NONE` with the DIGI I/O Click not answering |
| `PURGED?` | `PURGED 1` once Purge has completed, else `PURGED 0`. Cleared when Purge or Sample change starts, at Shut down and at every start-up |
| `ALARM?` | `ALARM NONE`, or the latched faults joined by `\|`, oldest first: `<tag>,<0\|1>,<text>`. The number is 1 when `ALARM RESET` clears the fault now. Example: `ALARM F-3,0,Helium supply switch PSL-1 open for 2 s` |
| `GAUGE?` | The sample space gauge chosen on Menu > Gauges: `GAUGE PCR 280 via OmniControl`, `GAUGE RPT 200 AR` or `GAUGE PCR 280 direct` |
| `HOURS?` | `HOURS 336.0 h`: the time the controller has been powered over its life, to 0.1 h |
| `EVENT? [<n>]` | `EVENT <n>`, then n lines `<age s>,<tag>,<text>`, newest first; default 1, at most 100. The age is in seconds to 0.1 s |
| `TIME?` | `TIME 2026-10-27 11:05:00` or `TIME NONE` |
| `*IDN?` | `MercShore,xGC,<chip id>,<version>` |

## Error codes

A refused command replies `ERR <code> <text>`.

| Code | Meaning |
| --- | --- |
| 100 | Unknown command: anything not in the tables above, while Network control is On. While it is Off, unrecognised input answers 211 |
| 101 | Not in the expected form. The text gives the form: `ERR 101 Expected: SETPOINT <mbar>` |
| 102 | Outside the range. The text gives the range: `ERR 102 Outside 0.1 to 100 mbar` |
| 103 | Line too long |
| 104 | `EVENT?` not on its own line |
| 203 | Reset the fault first |
| 205 | No valid pressure: a gauge has no reading |
| 210 | Not reset, cause still present, with the faults that stay |
| 211 | Read only over the network (Network control is Off) |
| 212 | Not possible now: `MODE MANUAL` (Manual is on the screen only), a setpoint at or below Band min, a setpoint that could not be saved, or the clock not running (`TIME SET`) |
| 213 | Controller is off: turn it on first (`TURN ON`) |
| 220 | Go to Idle first: a mode is running |
| 221 | Purge first (`MODE LOW TEMP`, `MODE HIGH TEMP`) |
| 222 | No helium supply: the supply switch is open |
| 223 | Pump not ready: the pump line is above the Ready level |
| 224 | Pump valve not shown shut by its switches |

The start checks run in this order, and the first that fails gives the code: 213, 220, 203, 205, 222, 224, 223, 221.
