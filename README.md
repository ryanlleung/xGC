# xGC Exchange Gas Controller

The xGC handles the exchange gas in the sample space of a cryostat: it pumps the sample space out, purges it with helium, holds a helium pressure in it, and keeps helium flowing during a sample change.

<img src="docs/screens/home-low-temp.png" width="480" alt="The Home screen in Low temp">

This repository holds the firmware, the documents, the wiring and the test tools. It is for use inside the sample environment group.

## At a glance

| Item | Detail |
| --- | --- |
| Controller | MikroE Mikromedia 4 (STM32F407ZG) on its mikroBUS shield, with an AD-SWIO Click, a DIGI I/O Click and an RS485 8 Click. Built from off-the-shelf modules, with no custom circuit boards |
| Operation | 4.3 in touchscreen, with four automatic modes (Sample change, Purge, Low temp, High temp), Idle between them, and Manual for the two valves |
| Valves | A pneumatic pump valve between the sample space and the pump, and a proportional helium valve. The firmware never opens both at once |
| Pressure | Two gauges, the sample space and the pump line, on a log scale of 1 V a decade, shown to three figures in mb |
| Remote access | A text command port on TCP 5025, over Ethernet, and a Frappy (SECoP) driver for it |
| Faults | Five latched faults, F-1 to F-5. Each one shuts both valves and goes to Idle. One warning, W-1, for a gauge above its measuring range |

## Repository

| Folder | Holds |
| --- | --- |
| `firmware/` | The firmware: a NECTO Studio 7 project on the mikroSDK with LVGL 9.4 |
| `docs/` | The documents below, the screen captures and the hardware documents and wiring |
| `simulator/` | A build of the firmware that runs in a web browser, and its tests |
| `secop/` | A Frappy (SECoP) driver for the text port |
| `tools/` | The check script and the PC tests |

## Documents

**For operators**

| Document | Covers |
| --- | --- |
| [Operation manual](docs/operation-manual.md) | Power-up, the modes, Manual, the gauges, faults, settings, remote access, maintenance |
| [Commissioning and troubleshooting](docs/commissioning.md) | Putting a controller into service on a cryostat, the record to keep, and troubleshooting by symptom |
| [Screens](docs/screens/README.md) | A capture of every screen |

**For instrument control**

| Document | Covers |
| --- | --- |
| [Text port commands](docs/text-port-commands.md) | The text port on TCP 5025: commands, replies and error codes |
| [Frappy driver](secop/README.md) | The SECoP driver and its tests |

**For maintainers**

| Document | Covers |
| --- | --- |
| [Firmware](docs/firmware.md) | Boards, connections and channels, firmware structure, the gauges, the interlock, storage, build and flash |
| [Hardware documents](docs/hardware/README.md) | The wiring drawings and the bill of materials |
| [Simulator](simulator/README.md) | The firmware in a web browser over a simulated gas rig, and its tests |
| [Tools](tools/README.md) | Each tool and test, and how to run it |

## Hardware

The hardware is a work in progress. The case, its front and rear panels and the parts mounted inside it may still change.

![xGC architecture: the gauges, the valves and the helium supply switch, the Click boards, main board, PoE splitter and DC-DC converter in the xGC, and the network clients](docs/img/xgc-architecture.svg)

A single Ethernet cable from a PoE switch provides both power and the network connection. The splitter's 24 V also feeds the gauges, the helium valve driver and the pump valve pilot.

| Board | Where | What it does |
| --- | --- | --- |
| Mikromedia 4 for STM32 Capacitive (MIKROE-3618), with the Mikromedia 4 Capacitive Shield (MIKROE-3631) | Main board and its mikroBUS shield | Runs the firmware. Touchscreen, Ethernet, serial flash, real-time clock |
| RS485 8 Click | mikroBUS 2 | RS-485 to a Pfeiffer RPT 200 AR gauge on the sample space |
| DIGI I/O Click | mikroBUS 3 | Switches the 24 V pump valve pilot. Reads the valve's open and shut switches and the helium supply switch |
| AD-SWIO Click | mikroBUS 4 | Reads the two gauge signals. Gives the 0 to 10 V command to the helium valve driver |

Off the board:

- The sample space gauge: a Pfeiffer PCR 280 on its 0 to 10 V signal, direct (PT-2) or through a Pfeiffer OmniControl (PT-3), or a Pfeiffer RPT 200 AR on RS-485 (PT-4).
- The pump line gauge PT-1: a Pfeiffer PCR 280.
- The helium valve FV-1: a Bürkert 2871 proportional valve on a Bürkert 8605 driver.
- The pump valve XV-1: a pneumatic angle valve with a 24 V pilot coil and a reed switch at each end of its travel.
- The helium supply switch PSL-1: a Festo PEV pressure switch.
- A PoE splitter giving 24 V, and a DC-DC converter giving the main board its 12 V.

Connections, channels and cautions are in [`docs/firmware.md`](docs/firmware.md).

## Quick start

**Operate.** The controller is driven from its touchscreen. Sections 4 to 6 of the [operation manual](docs/operation-manual.md) cover power-up, the screens and the modes.

**Connect.** The controller has a static IP address, 192.168.1.101/24 unless it is changed on Menu > System.

| Port | Service |
| --- | --- |
| TCP 5025 | Text commands |

The port has no authentication or encryption. Keep the controller on the instrument network only.

**Build and flash.** Open `firmware/` in NECTO Studio 7, build Debug, and flash over USB-C with mikroBootloader. See [`docs/firmware.md`](docs/firmware.md).

**Run the tests.** `bash tools/check.sh` runs the PC tests, builds the simulator and runs its tests and the Frappy driver's. [`tools/README.md`](tools/README.md) lists each step.

## Changes

- A change to the firmware raises the firmware version. A change in behaviour is described in the documents in the same change.

## Disclaimer

The xGC design, firmware and documents are released under the licence below.

- The controller is not a safety device. It has no hardware interlock and must not be relied on to protect people, the cryostat or the valve.
- The cryostat manufacturer's manuals and the local safety rules and procedures come first. These documents describe what the firmware does and do not replace them.
- Electrical work, cryogen handling and work on the cryostat are for authorised persons only.

## Licence

The project's own files are under the Apache License 2.0 (`LICENSE`, `NOTICE`).

The repository also holds third-party software and documents under their own licences, and the firmware image links the mikroSDK. Read [`THIRD-PARTY-NOTICES.md`](THIRD-PARTY-NOTICES.md) before building or distributing it.

Pfeiffer, OmniControl, Bürkert, Festo, MikroE, mikroBUS and the other company and product names in this repository are trademarks of their owners. They are used only to identify the equipment the controller works with. The project is independent, and is not affiliated with, endorsed by or supported by any of them.
