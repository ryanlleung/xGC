# Bill of materials

The parts of one xGC. The boards and their sockets are described in [`../firmware.md`](../firmware.md), the wiring on sheet XGC-E-001 in [`wiring/schematic/`](wiring/schematic/xgc-wiring-schematic.pdf).

## Controller electronics

| Item | Part | Part number | Qty | Function |
| --- | --- | --- | --- | --- |
| 1 | Mikromedia 4 for STM32 Capacitive, STM32F407ZG | MIKROE-3618 | 1 | Main board: microcontroller, 4.3 in touchscreen, Ethernet, serial flash, clock |
| 2 | Mikromedia 4 Capacitive Shield | MIKROE-3631 | 1 | Four mikroBUS sockets and the RJ45 |
| 3 | AD-SWIO Click | MIKROE-4081 | 1 | Analog Devices AD74412R. Reads 0 to 10 V from the gauges and gives 0 to 10 V to the helium valve driver |
| 4 | DIGI I/O Click | MIKROE-6236 | 1 | Analog Devices MAX14906. Switches the pump valve pilot and reads the three switches |
| 5 | RS485 8 Click | MIKROE-5752 | 1 | TI THVD1426. RS-485 to the RPT 200 AR gauge |

## Power and network

| Item | Part | Part number | Qty | Function |
| --- | --- | --- | --- | --- |
| 6 | PoE splitter, DIN rail | Planet IPOE-173S | 1 | Set to 24 V. Output on screw terminals to the 24 V bridge and the 0 V bridge, data to the shield RJ45 |
| 7 | DC-DC converter, 24 V to 12 V, 15 W | XP Power DTJ1524S12-D | 1 | 12 V to the main board terminal TB1 |
| 8 | RJ45 panel coupler | HARTING har-port 09 45 452 1560 | 1 | The PoE and network entry on the rear panel |
| 9 | Cat 6 S/FTP patch cable | Any | 2 | Rear coupler to the splitter, and splitter to the shield RJ45 |

## Terminals

| Item | Part | Part number | Qty | Function |
| --- | --- | --- | --- | --- |
| 10 | Push-in feed-through terminal PT 1,5/S | Phoenix Contact 3208100 | 19 | Digital (4), RS-485 (2), 24 V bridge (5) and Analog (8) |
| 11 | Push-in feed-through terminal PT 1,5/S BU | Phoenix Contact 3208126 | 5 | 0 V bridge |
| 12 | Plug-in bridge FBS 5-3,5 | Phoenix Contact 3213043 | 2 | Joins terminals 1 to 5 of the 24 V bridge and of the 0 V bridge |
| 13 | End cover D-PT 1,5/S | Phoenix Contact 3208142 | 1 | Closes the open side of the row |
| 14 | End clamp CLIPFIX 35-5 | Phoenix Contact 3022276 | 2 | Holds the row on its rail |
| 15 | Power plate, printed | Custom | 1 | Carries a terminal row and the 8605 on the PoE splitter |

## Gas circuit and gauges

| Item | Part | Part number | Qty | Function |
| --- | --- | --- | --- | --- |
| 16 | Proportional valve Bürkert 2871, NPT 1/8 | Bürkert 254974 | 1 | FV-1, the helium valve |
| 17 | Control electronics Bürkert 8605, DIN rail | Bürkert 316531 | 1 | Drives the FV-1 coil from the 0 to 10 V signal |
| 18 | Cable plug Type 2507, form B | Bürkert 423845 | 1 | On the FV-1 coil |
| 19 | Right-angle pneumatic valve, DN 16 ISO-KF, 24 V DC pilot coil, two reed switches | GDQ-J16/KF | 1 | XV-1, the pump valve, with ZSO-1 and ZSC-1 |
| 20 | Pressure switch | Festo PEV-1/4-B-M12 (192488) | 1 | PSL-1, the helium supply switch |
| 21 | Gauge Pfeiffer PCR 280, DN 16 ISO-KF | Pfeiffer PT R26 855 | 1 | PT-1, the pump line gauge |
| 22 | Gauge Pfeiffer PCR 280 or Pfeiffer RPT 200 AR | Pfeiffer | 1 | The sample space gauge: PT-2 or PT-3 (PCR 280), PT-4 (RPT 200 AR) |

## Wiring

| Item | Part | Part number | Qty | Function |
| --- | --- | --- | --- | --- |
| 23 | Hook-up wire 0.5 mm² and sleeved ferrules | Any | 1 lot | Wiring inside the case |
