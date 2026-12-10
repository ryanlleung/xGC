# Hardware documents

The hardware is a work in progress. The case, its front and rear panels and the parts mounted inside it may still change.

Wiring drawings, the bill of materials and where to find the board schematics.

| Document | Covers |
| --- | --- |
| [Circuit diagram, sheet XGC-E-001](wiring/schematic/xgc-wiring-schematic.pdf) | The whole controller on one A3 sheet: terminals, wire numbers, Click terminals, earth and screens |
| [Bill of materials](bill-of-materials.md) | The parts of one controller, with part numbers and the chip on each Click board |

[`docs/firmware.md`](../firmware.md) lists the boards, their sockets and the channel each signal uses.

Piping and instrumentation drawing, with the tags PT-1, PT-2, PT-3, PT-4, XV-1, FV-1, PSL-1, ZSO-1 and ZSC-1 used in every document: [`xgc-pid.svg`](../img/xgc-pid.svg) ([PNG](../img/xgc-pid.png)).

The tags follow ISA-5.1: the letters say what a device measures or does (P pressure, Z position, X on/off; T transmitter, S switch, V valve; O open, C closed, L low), and FV is the valve the xGC drives to set the helium flow.

## Wiring (`wiring/`)

| File | Shows |
| --- | --- |
| [`schematic/xgc-wiring-schematic`](wiring/schematic/xgc-wiring-schematic.pdf) | Sheet XGC-E-001, the circuit diagram of the controller's wiring (PDF, and a [PNG](wiring/schematic/xgc-wiring-schematic.png) copy) |

Sheet XGC-E-001 gives the wiring of the controller. The five terminal strips sit on the rail from left to right in this order: Digital, RS-485, 24 V bridge, 0 V bridge and Analog.

## Board schematics

MikroE publishes the schematic of each board, and the Mikromedia 4 manual, on the board's product page at mikroe.com. The pages are found by part number.

| Board | MikroE part | Main chip |
| --- | --- | --- |
| Mikromedia 4 for STM32 Capacitive | MIKROE-3618 | STM32F407ZG |
| Mikromedia 4 Capacitive Shield | MIKROE-3631 | None |
| AD-SWIO Click | MIKROE-4081 | Analog Devices AD74412R |
| DIGI I/O Click | MIKROE-6236 | Analog Devices MAX14906 |
| RS485 8 Click | MIKROE-5752 | TI THVD1426 |
