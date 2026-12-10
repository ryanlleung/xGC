# xGC simulator

The simulator runs the controller's firmware in a web browser, over a simulated gas rig.

`xgc-wasm.js` is the firmware in `firmware/` compiled to WebAssembly. The screens, messages, fault numbers, settings and behaviour are the board's own code, not a copy of it. Only the hardware underneath is simulated. The bundle is rebuilt with every firmware change, so it matches the firmware beside it.

## Use

Open `index.html` in a browser, from a file or a web server. Nothing needs building.

| Control on the page | What it does |
| --- | --- |
| Screen | The 480 x 272 touchscreen. Use the mouse or a finger |
| Gas space panel | Shows the true pressures, the pump valve opening and the helium flow. Sets the pump, air into the pump line, the helium supply, the leak, the gas cooling, the sample stick and the sample gauge lag |
| Faults panel | Unplugs either gauge, takes it over its measuring range (9 V) or its signal high (10 V), stops either Click answering or makes it slow to answer after power-up, restarts the AD-SWIO Click, puts a fault on the pilot output, sticks the pump valve, shows its switches wrong, and makes the RPT 200 AR give no reply, a bad checksum, a refusal, a garbled reply or a reply far over range (999999) |
| Speed | Real time, 10 x, 60 x, or as fast as the computer allows. A finger on the screen always runs at real time |
| Power cycle | Restarts the firmware and keeps the flash and the rig |
| New board | At a second click within 3 s, erases the flash and starts a new rig |

The screen, the Run bar and both panels fit a 1280 x 720 window without scrolling.

## What is simulated

| On the board | In the simulator |
| --- | --- |
| Display and touch panel | A 480 x 272 canvas. A press lasts at least 80 ms |
| AD-SWIO Click (AD74412R): the FV-1 signal out on channel A, PT-1 on B, the sample space gauge on C (PT-2) or D (PT-3) | `wasm/sim_io.c` at the driver interface `adswio.h`. `io.c` runs unchanged over it |
| DIGI I/O Click (MAX14906): the XV-1 pilot out, PSL-1, ZSO-1 and ZSC-1 in | `wasm/sim_io.c` at `dio.h`, with the chip's 600 ms SPI watchdog |
| RS485 8 Click (THVD1426) with an RPT 200 AR on its pair | `wasm/sim_io.c` at `rs485.h`: a gauge at address 1 that answers 10 ms after each query, at 1 ms a character. `rpt200.c` runs unchanged over it |
| Sample space, pump line, XV-1, FV-1, pump and gauges | The gas model below |
| Serial flash (settings, run time, valve times) | 8 MB in memory, kept in the browser between visits |
| Port 5025 | `tests/tcp-board.js` serves it on a TCP port. The page has no console |
| Real-time clock | The computer's clock at power-up |

## The gas model

- The sample space is 2 L and the pump line (PT-1) 0.5 L.
- XV-1 passes 0.5 L/s fully open, strokes in 0.8 s and springs shut when its pilot goes off. Its reed switches close at 95 % and 5 %.
- The pump takes 3 L/s down to 0.001 mb.
- FV-1 passes 30 mb.L/s x clamp((u - 0.1) / 0.9)^2 x (1 - P1 / Psup). u is its command over 10 V and Psup the helium supply, 2000 mb absolute.
- An air leak of 0.0002 mb.L/s goes into the sample space.
- The gauges follow the PCR 280 law, V = 5.5 + log10(P). The sample space gauge can lag the space by the sample gauge lag, 0 unless set.
- Gas cooling, in L/s, takes gas out of the sample space as a cold cryostat does, so Low temp has to refill.
- Sample stick out opens the sample space to the room at 0.2 L/s.

The numbers are chosen so a run takes seconds to minutes. They are not a model of any one cryostat.

## Not simulated

- **The SPI frames.** `spi1.c`, `adswio.c` and `dio.c` run only on the board.
- **Ethernet.** The build takes text port lines over its own text link in place of the socket on port 5025.
- **The mikroBootloader and the watchdog's timing.** An LVGL assert stops the page and restarts the firmware with the reset reason watchdog.
- **Restart from the screen.** It logs and ends the mode but does not restart the page.
- **Real speed.** Redraw times are the browser's, not the STM32's.
- **A real cryostat.** Pressures and times differ from a real sample space, pump and valves.

## Build

```
pip install ziglang==0.13.0
simulator/wasm/build.sh
```

`wasm/build.sh` rebuilds `xgc-wasm.js` from `firmware/`. It needs zig 0.13 for its WebAssembly C library, and a shell. The firmware sources are used as they are. The Click drivers (`spi1.c`, `adswio.c`, `dio.c`, `rs485.c`), the Ethernet files and the display and touch drivers stay out. `main.c` is compiled in whole, and `sim_run()` calls its `main_pass()` once a simulated millisecond.

| File in `wasm/` | Holds |
| --- | --- |
| `include/` | Register structs for GPIO, RCC, ADC1, RTC and IWDG, and the LVGL configuration |
| `sim_main.c` | Registers, flash, the text link, display, touch, the page's calls and the test hooks |
| `sim_io.c` | The Click drivers, the RPT 200 AR on RS-485 and the gas model |
| `textfit.c` | The text fit check used by `tests/text-fit.js` |

## Tests

Run from the repository root. `tools/check.sh` runs this build and every test below.

| Run | What it checks |
| --- | --- |
| `node simulator/tests/run.js [--png dir]` | Scenarios against the build, in node: OFF at every start and turning on, the I/O boards' start-up wait, Shut down, the text port's replies and error codes, the pressure format, the start checks, Purge, Low temp, High temp and Sample change step by step, Manual and its interlocks, F-1 to F-5 and Reset fault, the three sample space gauge choices, every menu page, settings over a power cycle with their ranges, factory reset, the run time, settings records of every older layout (`tests/fixtures/`) loaded and saved in the current one, Home's drawing and dark mode |
| `node simulator/tests/faults.js [--full]` | Every failure the rig can make, in every place the controller can be: Idle, Off, each step of every mode and Manual. Then two failures at once, and STOP or a mode change with the pump valve or its switches failed. Each case: never both outputs on, the expected fault and no other, both outputs off once it latches, Reset refused while the cause stays. `--full` adds each failure at every 3 s of a Purge going on into Low temp, about 15 minutes |
| `node simulator/tests/text-fit.js [--depth N] [--verbose]` | Every text on the screen fits its box, on every screen and popup reachable in six taps from several starting states, and for every message, question and refusal in the source |
| `node simulator/tests/label-jitter.js` | No label moves while its text stays the same, and no time of day goes back, on every screen reachable in three taps from Home |
| `node simulator/tests/tcp-board-test.js` | Starts `tcp-board.js` with Network control On and Off and checks the replies |
| `node simulator/tests/page.js [shot.png]` | The page in Chromium (Playwright): OFF at start and the double tap, Network control from the screen, Purge from the Mode page, text port commands through the page's text link, settings kept over a reload, New board, and every control in view at 1280 x 720, 1366 x 768, 1440 x 900 and 1920 x 1080 |

`node simulator/tests/tcp-board.js [port] [speed] [--remote-off] [--off]` serves the simulated board on a TCP port, 5025 unless given, in Idle. Network control is On unless `--remote-off` is passed. `--off` leaves the board OFF, as at power-up, until `TURN ON`. Port 0 takes any free local port.
