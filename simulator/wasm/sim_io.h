#ifndef SIM_IO_H
#define SIM_IO_H

#include <stdint.h>

// The simulated rig (sim_io.c). Pressures in mbar, flows in mbar.L/s.
typedef struct {
    double p1, p2;      // sample space, pump line
    double x;           // XV-1 opening, 0 to 1
    double q_he;        // helium flow in, last step
    int pump;           // the pump running
    int psl;            // helium supply pressure OK (PSL-1 closed)
    double psup;        // helium supply, mbar absolute
    double leak;        // air leak into the sample space
    double pump_leak;   // air into the pump line (a stopped pump letting air back), below room pressure
    double sink;        // L/s taken out of the sample space
    double pt1_lag;     // the sample space gauge's time constant, s (0: none): the gauge following the space
    double p1_read;     // the sample space as its gauge reads it
    int vent;           // the sample space open to the room (the sample stick out)
    int pt_fail[2];     // sample space gauge, PT-1: 0 good, 1 unplugged (0 V), 2 signal high (10 V), 3 over range (9 V)
    int aio_dead, dio_dead;   // a Click not answering
    double aio_late, dio_late;   // a Click answering only this many s after power-up (a slow start)
    int stuck;          // XV-1 does not move
    int reeds;          // 0 as XV-1, 1 both closed, 2 neither, 3 the open reed's wire cut, 4 the shut reed's
    int dio_fault;      // IO_DIO_ bits held on the pilot channel
    int aio_restarted;  // the AD-SWIO restarted by itself (cleared when read)
    int aio_alert;      // ALERT_STATUS bits the AD-SWIO raises on every read
    int adc_stopped;    // the AD-SWIO's ADC stopped converting (until a reset or a new start)
    int rpt_fail;       // the RPT 200 AR on RS-485: 0 good, 1 no reply, 2 bad checksum, 3 refuses (NO_DEF), 4 garbled, 5 replies 999999
    int rpt_echo;       // the RS485 8 Click hands back each query as it goes out
    int rpt_asked;      // queries the gauge has taken (a count)
    int pt1_plug;       // where the sample space PCR 280 is plugged: 0 where the board reads it, 1 J1 (channel D), 2 the rear DIN socket (C)
    int p1_d;           // the AD-SWIO converting channel C for PT-2 (adswio_pt1_d), not D
    // What the chips hold
    int rs_on;          // the RS485 8 Click's EN
    int en, pilot, dio_wd, dio_wd_on;
    uint32_t dio_last_ms;
    int32_t c_mv;       // channel A, the FV-1 command, mV
    int aio_in_reset;
} gas_t;

extern gas_t G;

void gas_init(void);
void gas_tick(double dt, uint32_t now_ms);
int32_t gas_mv(int which);   // 0 sample space gauge, 1 PT-1

#endif
