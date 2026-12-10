# xGC tools

The PC tests and the check that runs every test.

The controller itself is driven from its touchscreen or the text port (`docs/text-port-commands.md`). Nothing here is needed to run it.

## What you need

| For | Needs |
| --- | --- |
| `cfg-test/run.sh`, `seq-test/run.sh` | `gcc` |
| The simulator build | zig 0.13 (`pip install ziglang==0.13.0`) and a shell |
| The simulator tests | `node`. The page test also needs Playwright and is skipped without it |
| The Frappy driver tests | Python 3 with frappy-core (`pip install frappy-core`), and `node` for `--sim`. Skipped without frappy-core |

Run every command from the repository root.

## The check

```sh
bash tools/check.sh
```

`check.sh` runs these steps in order and stops at the first failure. It takes about 10 minutes.

| Step | Runs | What it checks |
| --- | --- | --- |
| Settings record | `tools/cfg-test/run.sh` | The settings record on the PC: see PC tests below |
| Sequence safety rules | `tools/seq-test/run.sh` | The valve interlock, the faults and the start checks on the PC: see PC tests below |
| Simulator build | `simulator/wasm/build.sh` | The firmware's sources compile to `simulator/xgc-wasm.js` |
| Scenarios | `node simulator/tests/run.js` | The modes, start checks, faults, settings and text port, step by step |
| Text fit | `node simulator/tests/text-fit.js` | Every text on the screen fits its box |
| Label jitter | `node simulator/tests/label-jitter.js` | No label moves while its text stays the same |
| Failures | `node simulator/tests/faults.js` | Every failure the simulated rig can make, in every mode and step |
| TCP fixture | `node simulator/tests/tcp-board-test.js` | The simulated board on a TCP port, with Network control On and Off |
| Page | `node simulator/tests/page.js` | The simulator page in Chromium |
| Frappy driver, stand-in board | `python3 secop/tests/run.py` | The Frappy driver against `secop/tests/fake_xgc.py` |
| Frappy driver, simulated board | `python3 secop/tests/run.py --sim` | The Frappy driver against the simulator build on a TCP port |

The last line reads `All checks passed`.

The simulator's tests are described in [`simulator/README.md`](../simulator/README.md) and the Frappy driver's in [`secop/README.md`](../secop/README.md).

## PC tests

Each test compiles the firmware's own source files with `gcc` and runs them on the PC. `tools/host/` stands in for the board: a clock, a serial flash held in memory and the event log. `-v` prints the events.

| Folder | Run | What it checks |
| --- | --- | --- |
| `cfg-test/` | `tools/cfg-test/run.sh [-v]` | The settings record (`firmware/app/cfg.c`): the factory settings on a blank flash; a save and a restart, with the record's place, magic, version and size in the flash; the two sectors used in turn; values out of range refused as a whole; Undo and Reset to factory; the system settings; each older record in `simulator/tests/fixtures/` converted to the current one; a corrupt record, which falls back to the older good record or to the factory settings |
| `seq-test/` | `tools/seq-test/run.sh [-v]` | The safety rules of the [operation manual](../docs/operation-manual.md) (sections 2, 6 and 7), on `firmware/app/seq.c` and `outputs.c` over a model of the valves, the valve switches, the gauges and the helium supply switch. Nothing moves at power-up. Each start check refuses with its reason and code. Never both valves open: the helium valve opens only with the pump valve pilot off for 0.2 s and the pump valve shown shut, the pump valve opens only once the helium command has been 0 for 0.2 s, and the helium valve shuts at once if the pump valve stops showing shut; watched on every write to the outputs through every mode, mode changes at many moments and every fault. Every cause of F-1 to F-5 shuts both valves, goes to Idle, latches and refuses a start until Reset fault. STOP, leaving Manual and Shut down |

The last line of each reads its count of checks and `0 failed`.

`fw-inc.sh` lists the firmware's include folders for these tests.
