"""A stand-in xGC text port for testing the Frappy driver without a board.

    python fake_xgc.py [port]

It answers as the firmware does on the text port: no echo, nothing sent
unasked, ';' chaining, and one reply line per command: a query gives its
words and value (PURGED 1), a set command nothing unless refused, and a
refusal ERR <code> <text>. EVENT? alone replies several lines: a count, then
the events, newest first, as <age s>,<tag>,<text>.

Only the commands the driver uses are modelled, with the board's start
checks. The controller is on and in Idle at start, not Purged, with the
sample space at 1000 mbar and the pump line pumped. The sequences are short:
Purge pumps and fills twice (2 s each), pumps once more, sets Purged and
goes on into Low temp; Low temp fills to the setpoint; High temp pumps;
Sample change keeps the helium valve at 50 %. The clock is not set at start (TIME NONE)
until TIME SET, and the sets taken are logged as events. For the tests,
TEST lines (never on a board) put it in the states the screen or the rig
reaches:

    TEST OFF            off, as at power-up
    TEST REMOTE 0|1     Menu > System > Network control Off or On
    TEST FAULT <tag>    a latched fault whose cause has gone; the running
                        mode ends in Idle
    TEST CAUSE <tag>    the same, with its cause still there
    TEST CLEAR          the cause gone
    TEST HELIUM LOW|OK  the helium supply switch
    TEST PT1 NONE|OK    the sample space gauge unplugged or back
    TEST PUMP FAULT|OK  the pump valve switches both closed, or right
"""

import re
import socket
import sys
import threading
import time
from datetime import datetime
from pathlib import Path

VERSION = re.search(r'XGC_FW_VERSION\s+"([^"]+)"',
                    (Path(__file__).resolve().parents[2] / 'firmware' / 'xgc_config.h').read_text()).group(1)
FAULT_TEXT = {'F-1': 'I/O board fault', 'F-2': 'Pressure signal lost', 'F-3': 'Helium supply lost',
              'F-4': 'Pump valve did not follow', 'F-5': 'Pump not ready'}
STEP_S = 2.0   # each Purge step


def fmt(p):
    """The board's pressure form: three figures, E notation below 1 mbar."""
    return f'{p:.3g}' if p >= 1 else f'{p:.2E}'


class Board:
    def __init__(self):
        self.p1, self.p2 = 1000.0, 0.001
        self.mode = 'IDLE'
        self.off = False
        self.step, self.cycle, self.step_t = '', 0, 0.0
        self.pump, self.helium = False, 0.0
        self.purged = False
        self.sp = 10.0
        self.band_min = 5.0
        self.faults = []       # latched tags, oldest first
        self.causes = set()    # tags whose cause is still there
        self.remote = True
        self.supply = True
        self.pt1 = True
        self.pump_fault = False
        self.clock = None
        self.minutes = 336 * 60   # run time
        self.log = []
        self.lock = threading.Lock()

    def event(self, tag, text):
        self.log = (self.log + [(time.time(), tag, text)])[-100:]

    def events(self, arg):
        try:
            n = int(arg) if arg.strip() else 1
        except ValueError:
            return 'ERR 101 Expected: EVENT? [<n>]'
        if not 1 <= n <= 100:
            return 'ERR 102 Outside 1 to 100'
        with self.lock:
            now, last = time.time(), self.log[::-1][:n]
        return '\r\n'.join([f'EVENT {len(last)}'] + [f'{now - t:.1f},{tag},{text}' for t, tag, text in last])

    def enter(self, mode):
        self.mode = mode
        self.cycle, self.step_t = 1, 0.0
        self.step = {'PURGE': 'PUMP', 'LOW TEMP': 'FILL', 'HIGH TEMP': 'PUMP', 'SAMPLE CHANGE': 'FLOW'}.get(mode, '')
        self.event('MODE', f'{mode.capitalize()} started (text port)')

    def to_idle(self):
        self.mode, self.step, self.pump, self.helium = 'IDLE', '', False, 0.0

    def step_on(self, dt):
        with self.lock:
            self.step_t += dt
            if self.mode == 'PURGE' and self.step_t >= STEP_S:
                self.step_t = 0.0
                if self.step == 'PUMP':
                    self.step = 'FILL'
                elif self.step == 'FILL' and self.cycle < 2:
                    self.cycle, self.step = self.cycle + 1, 'PUMP'
                elif self.step == 'FILL':
                    self.step = 'FINAL PUMP'
                else:
                    self.purged = True
                    self.event('MODE', 'Purge complete: Purged set, Low temp starts')
                    self.to_idle()
                    self.enter('LOW TEMP')
            self.pump = self.mode in ('HIGH TEMP',) or (self.mode == 'PURGE' and 'PUMP' in self.step)
            if self.mode == 'PURGE' and self.step == 'FILL':
                self.helium = 100.0
            elif self.mode == 'LOW TEMP':
                self.helium = 20.0 if self.p1 < self.sp else 0.0
            elif self.mode == 'SAMPLE CHANGE':
                self.helium = 50.0
            else:
                self.helium = 0.0
            k = min(1.0, dt * 3)
            if self.pump:
                self.p1 += (0.01 - self.p1) * k
                self.p2 = max(0.001, self.p1 * 0.2)
            else:
                self.p2 += (0.001 - self.p2) * k
                if self.helium:
                    goal = self.sp if self.mode == 'LOW TEMP' else 1000.0
                    self.p1 += (goal * 1.02 - self.p1) * k
            if self.mode == 'LOW TEMP':
                self.step = 'FILL' if self.p1 < self.sp * 0.99 else 'HOLD'

    def start_why(self, mode):
        if self.off:
            return 'ERR 213 Controller is off: turn it on first'
        if self.mode != 'IDLE':
            return 'ERR 220 Go to Idle first'
        if self.faults:
            return 'ERR 203 Reset the fault first'
        if not self.pt1:
            return 'ERR 205 No valid pressure'
        if not self.supply:
            return 'ERR 222 No helium supply'
        if self.pump_fault:
            return 'ERR 224 Pump valve not shown shut'
        if mode in ('LOW TEMP', 'HIGH TEMP') and not self.purged:
            return 'ERR 221 Purge first'
        return None

    def chain(self, line):
        replies = []
        for part in line.split(';'):
            part = part.strip()
            if part == 'EVENT?' or part.startswith('EVENT? '):
                reply = 'ERR 104 EVENT? must be on its own line' if ';' in line else self.events(part[6:])
            else:
                reply = self.command(part)
            if reply is None:
                continue
            replies.append(reply)
            if reply.startswith('ERR'):
                break
        return ';'.join(replies) if replies else None

    def alarm(self):
        parts = [f'{t},{0 if t in self.causes else 1},{FAULT_TEXT.get(t, "Test fault")}' for t in self.faults]
        return 'ALARM ' + ('|'.join(parts) or 'NONE')

    def command(self, line):
        with self.lock:
            if line == '*IDN?':
                return f'MercShore,xGC,0123456789ABCDEF01234567,{VERSION}'
            if line == 'MODE?':
                return 'MODE ' + ('OFF' if self.off else self.mode)
            if line == 'STEP?':
                if self.off:
                    return 'STEP OFF'
                if self.mode == 'PURGE' and self.step != 'FINAL PUMP':
                    return f'STEP PURGE {self.cycle}/2 {self.step}'
                return f'STEP {self.mode} {self.step}'.rstrip()
            if line == 'PRESSURE?':
                return f'PRESSURE {fmt(self.p1) if self.pt1 else "NONE"} {fmt(self.p2)} mbar'
            if line == 'SETPOINT?':
                return f'SETPOINT {fmt(self.sp)} mbar'
            if line == 'VALVES?':
                word = 'FAULT' if self.pump_fault else 'OPEN' if self.pump else 'SHUT'
                return f'VALVES PUMP {word} HELIUM {self.helium:.1f} %'
            if line == 'HELIUM?':
                return 'HELIUM ' + ('OK' if self.supply else 'LOW')
            if line == 'PURGED?':
                return f'PURGED {int(self.purged)}'
            if line == 'ALARM?':
                return self.alarm()
            if line == 'GAUGE?':
                return 'GAUGE PCR 280 via OmniControl'
            if line == 'HOURS?':
                return f'HOURS {self.minutes // 6 // 10}.{self.minutes // 6 % 10} h'
            if line == 'TIME?':
                if self.clock is None:
                    return 'TIME NONE'
                return 'TIME ' + (datetime.now() + self.clock).strftime('%Y-%m-%d %H:%M:%S')
            if line.startswith('TEST '):
                return self.test(line[5:])
            if not self.remote:
                return 'ERR 211 Read only over the network'
            if line.startswith('SETPOINT'):
                try:
                    v = float(line[9:])
                except ValueError:
                    return 'ERR 101 Expected: SETPOINT <mbar>'
                if not 0.1 <= v <= 100:
                    return 'ERR 102 Outside 0.1 to 100 mbar'
                if v <= self.band_min:
                    return 'ERR 212 Setpoint must be above Band min'
                self.sp = round(v, 3)
                self.event('NET', f'Text port: setpoint {fmt(self.sp)} mbar')
                return None
            if line == 'MODE IDLE' or line == 'STOP':
                self.event('STOP', 'STOP (text port): both valves off')
                self.to_idle()
                return None
            if line == 'MODE MANUAL':
                return 'ERR 212 Manual is on the screen only'
            if line in ('MODE PURGE', 'MODE LOW TEMP', 'MODE HIGH TEMP', 'MODE SAMPLE CHANGE'):
                why = self.start_why(line[5:])
                if why:
                    return why
                self.enter(line[5:])
                return None
            if line.startswith('MODE'):
                return 'ERR 101 Expected: MODE IDLE, PURGE, LOW TEMP, HIGH TEMP or SAMPLE CHANGE'
            if line == 'TURN ON':
                if self.off:
                    self.off = False
                    self.event('OFF', 'Turned on (text port): Idle')
                return None
            if line == 'ALARM RESET':
                if not self.faults:
                    return None
                left = [t for t in self.faults if t in self.causes]
                self.faults = left
                if left:
                    return 'ERR 210 Not reset, cause still present: ' + ', '.join(left)
                self.event('NET', 'Text port: fault reset')
                return None
            if line.startswith('TIME SET'):
                if not re.fullmatch(r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d', line[9:]):
                    return 'ERR 101 Expected: TIME SET <YYYY-MM-DD> <HH:MM:SS>'
                self.clock = datetime.strptime(line[9:], '%Y-%m-%d %H:%M:%S') - datetime.now()
                return None
        return 'ERR 100 Unknown command'

    def test(self, what):
        """A state only the screen or the rig reaches (stand-in only)."""
        if what == 'OFF':
            self.to_idle()
            self.off = True
        elif what in ('REMOTE 0', 'REMOTE 1'):
            self.remote = what.endswith('1')
        elif what.startswith(('FAULT ', 'CAUSE ')):
            tag = what[6:]
            if tag not in self.faults:
                self.faults.append(tag)
            if what.startswith('CAUSE'):
                self.causes.add(tag)
            self.event(tag, FAULT_TEXT.get(tag, 'Test fault'))
            self.to_idle()
        elif what == 'CLEAR':
            self.causes.clear()
        elif what in ('HELIUM LOW', 'HELIUM OK'):
            self.supply = what.endswith('OK')
        elif what in ('PT1 NONE', 'PT1 OK'):
            self.pt1 = what.endswith('OK')
        elif what in ('PUMP FAULT', 'PUMP OK'):
            self.pump_fault = what.endswith('FAULT')
        else:
            return 'ERR 100 Unknown command'
        return None


def serve(port):
    board = Board()

    def physics():
        last = time.time()
        while True:
            time.sleep(0.1)
            now = time.time()
            board.step_on(now - last)
            last = now

    threading.Thread(target=physics, daemon=True).start()
    srv = socket.create_server(('127.0.0.1', port))
    print(f'fake xGC on port {port}', flush=True)
    while True:
        conn, _ = srv.accept()
        threading.Thread(target=client, args=(board, conn), daemon=True).start()


def client(board, conn):
    try:
        buf = b''
        while True:
            data = conn.recv(1024)
            if not data:
                break
            buf += data
            while b'\n' in buf or b'\r' in buf:
                i = min(x for x in (buf.find(b'\n'), buf.find(b'\r')) if x >= 0)
                line, buf = buf[:i].decode().strip(), buf[i + 1:]
                if line:
                    reply = board.chain(line)
                    if reply is not None:
                        conn.sendall((reply + '\r\n').encode())
    except OSError:
        pass
    finally:
        conn.close()


if __name__ == '__main__':
    serve(int(sys.argv[1]) if len(sys.argv) > 1 else 5025)
