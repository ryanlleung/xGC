"""Frappy (SECoP) driver for the xGC exchange gas controller.

The xGC is reached over its text port (TCP 5025). Six modules share one
connection (names as in cfg/xgc_cfg.py):

    mode           value = the controller mode, target = the mode to run
                   (writing it starts the mode, or IDLE ends the running
                   one), stop, _step, _purged
    sample_space   value = sample space pressure (mbar), _setpoint (the Low
                   temp setpoint, writable)
    pump_line      value = pump line pressure (mbar)
    helium_valve   value = helium valve opening (%)
    pump_valve     value = pump valve position (SHUT, OPEN, MOVING, FAULT)
    system         the whole controller: _alarm_text, reset, _turn_on,
                   _helium_supply, _time, _sync_time, _events, _last_event,
                   _firmware, _serial, _run_time

Every command gets one reply line: a query its words and value
(PURGED? -> PURGED 1), a set command nothing unless refused (ERR <code>
<text>), so each set line here ends with a query. Each poll chains its
queries on one line with ';'. EVENT? is the one reply of several lines (a
count, then the events) and goes on a line of its own.

Nothing here drives a valve by hand (Manual is on the screen only), shuts
the controller down or changes a setting other than the Low temp setpoint.
The board starts OFF at every power-up; while OFF the mode module reads
DISABLED and every start is refused with the board's reason, and turn_on on
the system module turns it on (TURN ON), as a double tap on the screen does.
"""

import re
import time
from datetime import datetime

from frappy.core import BUSY, DISABLED, ERROR, IDLE, ArrayOf, BoolType, Command, Drivable, EnumType, \
    FloatRange, HasIO, IntRange, Module, Parameter, Readable, StatusType, StringIO, StringType, nopoll
from frappy.errors import CommunicationFailedError, ImpossibleError


class XgcIO(StringIO):
    """Line link to the xGC text port: one reply line per command."""
    end_of_line = '\n'   # the board ends lines with CR LF; CR is stripped
    timeout = 3
    identification = [('*IDN?', r'MercShore,xGC,')]

    def do(self, command):
        """Send one line and read its reply; an ERR is raised to the client.
        Set commands reply only when refused, so a line that sets something
        ends with a query (MODE PURGE;MODE?) to always get one line back."""
        reply = self.communicate(command).strip()   # the CR of CR LF
        if reply.startswith('ERR'):
            raise ImpossibleError(reply[3:].strip())
        for part in reply.split(';'):
            if part.startswith('ERR'):
                raise ImpossibleError(part[3:].strip())
        return reply

    def get(self, *queries):
        """Values of queries, sent as one chained line, without their
        leading words or unit: get('PURGED?', 'MODE?') -> ['1', 'IDLE'].
        None where the board answers NONE."""
        parts = self.do(';'.join(queries)).split(';')
        if len(parts) != len(queries):
            raise CommunicationFailedError(f'{len(parts)} replies to {len(queries)} queries')
        values = []
        for query, part in zip(queries, parts):
            words = query[:-1]
            if not part.startswith(words + ' '):
                raise CommunicationFailedError(f'unexpected reply to {query}: {part}')
            value = part[len(words) + 1:]
            if value == 'NONE':
                value = None
            elif value.endswith((' mbar', ' %', ' h')):
                value = value.rsplit(' ', 1)[0]
            values.append(value)
        return values

    def events(self, n):
        """The last n events (EVENT? n), newest first, each (age in s, tag,
        text). The reply is a count line (EVENT <k>) and then k lines
        <age s>,<tag>,<text>, read here in one piece so that no other
        module's poll falls between them."""
        with self._lock:
            head = self.do(f'EVENT? {n}')
            if not head.startswith('EVENT '):
                raise CommunicationFailedError(f'unexpected reply to EVENT?: {head}')
            found = []
            for _ in range(int(head[6:])):
                age, tag, text = self.line().split(',', 2)
                found.append((float(age), tag, text))
            return found

    def line(self):
        """One more line of a reply of several lines (within self._lock)."""
        try:
            return self._conn.readline(self.timeout).decode(self.encoding).strip()
        except Exception as e:
            self.closeConnection()   # the rest of the reply must not answer the next query
            raise CommunicationFailedError(f'EVENT? reply cut short: {e!r}') from None


def number(text):
    """A reading as a float, None when the board had no value."""
    return None if text is None or text == 'NONE' else float(text)


def pressures(text):
    """Sample space and pump line from a PRESSURE? value ('1.00E+03
    1.00E-03'), each None where the board had no reading."""
    if text is None:
        return None, None
    parts = text.split()
    if len(parts) != 2:
        raise CommunicationFailedError(f'unexpected reply to PRESSURE?: {text}')
    return number(parts[0]), number(parts[1])


VALVES = re.compile(r'PUMP (\S+) HELIUM (\S+)')


def valves(text):
    """Pump valve word and helium valve % from a VALVES? value ('PUMP SHUT
    HELIUM 0.0'); the word is NONE when the I/O board does not answer."""
    m = VALVES.fullmatch(text or '')
    if not m:
        raise CommunicationFailedError(f'unexpected reply to VALVES?: {text}')
    return m.group(1), float(m.group(2))


def alarm_tags(text):
    """Tags of the latched faults from ALARM? ('' if none)."""
    return '' if text is None else ','.join(a.split(',')[0] for a in text.split('|'))


def alarm_texts(text):
    """The latched faults from ALARM?, each tag with the fault's detail as
    the screen's Cause row has it: 'F-3 Helium supply switch PSL-1 open
    for 2 s' ('' if none). Each part of the reply is <tag>,<0|1>,<text>."""
    if text is None:
        return ''
    parts = [a.split(',', 2) for a in text.split('|')]
    return '; '.join(f'{p[0]} {p[2]}' if len(p) == 3 else p[0] for p in parts)


OFF_TEXT = 'controller off: _turn_on on the system module, or a double tap on the screen, turns it on'

# The board's mode words (MODE?) and the names on the node.
MODES = {'IDLE': 0, 'PURGE': 1, 'LOW TEMP': 2, 'HIGH TEMP': 3, 'SAMPLE CHANGE': 4, 'MANUAL': 5, 'OFF': 6}
MODE_ENUM = EnumType('mode', IDLE=0, PURGE=1, LOW_TEMP=2, HIGH_TEMP=3, SAMPLE_CHANGE=4, MANUAL=5, OFF=6)
TARGET_ENUM = EnumType('mode', IDLE=0, PURGE=1, LOW_TEMP=2, HIGH_TEMP=3, SAMPLE_CHANGE=4)
WORDS = {v: k for k, v in MODES.items()}


class Mode(HasIO, Drivable):
    """The controller mode and its sequence.

    Writing target starts that mode (MODE PURGE, MODE LOW TEMP, ...), with
    the board's start checks: the controller on, Idle, no fault, both gauges
    reading, the helium supply there, the pump valve shut, the pump ready,
    and Purged for LOW_TEMP and HIGH_TEMP. Writing IDLE ends the running
    mode with both valves off, as stop does. A mode is changed through
    IDLE: a start while another mode runs is refused (Go to Idle first).
    target follows the board when the mode changes by itself (Purge going
    on into Low temp, a fault ending in Idle).
    """

    ioClass = XgcIO

    status = Parameter(datatype=StatusType(Drivable, 'DISABLED'))
    value = Parameter('the controller mode', MODE_ENUM)
    target = Parameter('the mode to run; IDLE ends the running one', TARGET_ENUM, readonly=False)
    step = Parameter('the mode and its step, as the screen gives it: PURGE 2/3 FILL', StringType(), default='')
    purged = Parameter('Purged: set at the end of Purge, needed by LOW_TEMP and HIGH_TEMP',
                       BoolType(), default=False)

    def read_value(self):
        mode, step, purged, alarm = self.io.get('MODE?', 'STEP?', 'PURGED?', 'ALARM?')
        self.step = step or ''
        self.purged = purged == '1'
        if mode not in MODES:
            raise CommunicationFailedError(f'unknown mode: {mode}')
        value = MODES[mode]
        self.target = value if value <= 4 else 0
        tags = alarm_tags(alarm)
        if tags:
            self.status = ERROR, f'fault {tags} (see _alarm_text on the system module; its reset clears the fault once the cause has gone)'
        elif mode == 'OFF':
            self.status = DISABLED, OFF_TEXT
        elif mode == 'PURGE':
            self.status = BUSY, self.step
        else:
            self.status = IDLE, self.step
        return value

    def write_target(self, value):
        value = int(value)
        if value == self.read_value():
            return value
        self.io.do(f'MODE {WORDS[value]};MODE?')
        self.read_value()
        return value

    @nopoll
    def read_step(self):
        self.read_value()
        return self.step

    @nopoll
    def read_purged(self):
        self.read_value()
        return self.purged

    @Command()
    def stop(self):
        """End the running mode: both valves off, Idle (STOP)."""
        self.io.do('STOP;MODE?')
        self.read_value()


class SampleSpace(HasIO, Readable):
    """Sample space pressure, and the Low temp setpoint.

    Writing setpoint saves it on the board, as in Mode settings on the
    screen. It is taken in Low temp too, and kept through a power cycle.
    It must be above the Band min setting.

    gauge is the sample space gauge, set on the board's Gauges page.
    """

    ioClass = XgcIO

    value = Parameter('sample space pressure', FloatRange(unit='mbar', fmtstr='%.3g'))
    setpoint = Parameter('the Low temp setpoint, saved on the board',
                         FloatRange(0.1, 100, unit='mbar', fmtstr='%.3g'), readonly=False)
    gauge = Parameter('the sample space gauge: PCR 280 via OmniControl, RPT 200 AR (on RS-485) '
                      'or PCR 280 direct (on the rear DIN socket)',
                      StringType(), default='')

    def read_value(self):
        p, sp = self.io.get('PRESSURE?', 'SETPOINT?')
        p = pressures(p)[0]
        if sp is not None:
            self.setpoint = float(sp)
        if p is None:
            self.status = ERROR, 'no reading'
            return self.value
        self.status = IDLE, ''
        return p

    @nopoll
    def read_setpoint(self):
        self.read_value()
        return self.setpoint

    def write_setpoint(self, value):
        reply = self.io.do(f'SETPOINT {value:.3f};SETPOINT?')
        return float(reply.split()[1])

    def read_gauge(self):
        return self.io.get('GAUGE?')[0]


class PumpLine(HasIO, Readable):
    """Pump line pressure."""

    ioClass = XgcIO

    value = Parameter('pump line pressure', FloatRange(unit='mbar', fmtstr='%.3g'))

    def read_value(self):
        p = pressures(*self.io.get('PRESSURE?'))[1]
        if p is None:
            self.status = ERROR, 'no reading'
            return self.value
        self.status = IDLE, ''
        return p


class HeliumValve(HasIO, Readable):
    """Helium valve opening, as the board commands it."""

    ioClass = XgcIO

    value = Parameter('helium valve opening', FloatRange(0, 100, unit='%', fmtstr='%.1f'))

    def read_value(self):
        _, helium = valves(*self.io.get('VALVES?'))
        self.status = IDLE, 'open' if helium > 0 else 'shut'
        return helium


PUMP_ENUM = EnumType('pump_valve', SHUT=0, OPEN=1, MOVING=2, FAULT=3)


class PumpValve(HasIO, Readable):
    """Pump valve position, from its two valve switches."""

    ioClass = XgcIO

    value = Parameter('pump valve position', PUMP_ENUM)

    def read_value(self):
        word, _ = valves(*self.io.get('VALVES?'))
        if word == 'NONE':
            self.status = ERROR, 'I/O board not answering'
            return self.value
        if word not in ('SHUT', 'OPEN', 'MOVING', 'FAULT'):
            raise CommunicationFailedError(f'unknown pump valve position: {word}')
        if word == 'FAULT':
            self.status = ERROR, 'both valve switches closed, or a switch wire cut'
        elif word == 'MOVING':
            self.status = BUSY, 'moving'
        else:
            self.status = IDLE, word.lower()
        return PUMP_ENUM(word)


def stamp(age=0.0):
    """The date and time age seconds ago, by this computer's clock, in the
    board's form (YYYY-MM-DD HH:MM:SS)."""
    return datetime.fromtimestamp(time.time() - age).strftime('%Y-%m-%d %H:%M:%S')


class System(HasIO, Module):
    """The whole controller: its faults, turning it on, the helium supply,
    its clock, its event log, its identity and its run time.

    alarm_text is the latched faults; reset clears those whose cause has
    gone. turn_on turns the controller on from OFF.

    sync_time sets the board clock from the clock of the computer the Frappy
    server runs on. events gives the last events of the board's log (the
    last 100 are kept; the log empties at a restart). The board sends each
    event's age; the date and time given here are worked out from it with
    this computer's clock.
    """

    ioClass = XgcIO

    alarm_text = Parameter('the latched faults with their texts, empty if none', StringType(), default='')
    helium_supply = Parameter('the helium supply switch: OK, LOW, or empty when the I/O board does not answer',
                              StringType(), default='')
    time = Parameter('the board clock, YYYY-MM-DD HH:MM:SS; empty when it is not set',
                     StringType(), default='')
    last_event = Parameter('the newest event in the board log: date and time, tag, text',
                           StringType(), default='')
    firmware = Parameter('firmware version', StringType(), default='')
    serial = Parameter('chip id of the board', StringType(), default='')
    run_time = Parameter('time the controller has been powered over its life, in 0.1 h; '
                         'saved on the board every 10 min and at Shut down',
                         FloatRange(0, unit='h', fmtstr='%.1f'), default=0)

    _last = None       # (time, tag, text) of the event last_event shows
    _last_read = 0.0   # when last_event was last read
    EVENT_EVERY = 5    # s between reads of the newest event

    def doPoll(self):
        """The faults and the helium supply at every poll, the newest event every 5 s."""
        self.read_alarm_text()
        if time.time() - self._last_read >= self.EVENT_EVERY:
            self.read_last_event()

    def read_alarm_text(self):
        alarm, helium = self.io.get('ALARM?', 'HELIUM?')
        self.helium_supply = helium or ''
        return alarm_texts(alarm)

    @nopoll
    def read_helium_supply(self):
        self.read_alarm_text()
        return self.helium_supply

    @Command()
    def turn_on(self):
        """Turn the controller on from OFF, as a double tap on its screen:
        Idle, both valves off. Does nothing when the controller is on."""
        self.io.do('TURN ON;ALARM?')

    @Command()
    def reset(self):
        """Clear latched faults whose cause has gone, as Reset fault on the
        screen. While a cause is still there it is refused with the board's
        reason, and that fault stays."""
        try:
            self.io.do('ALARM RESET;ALARM?')
        finally:
            self.read_alarm_text()

    def read_time(self):
        return self.io.get('TIME?')[0] or ''

    @nopoll
    def read_last_event(self):
        self._last_read = time.time()
        found = self.io.events(1)
        if not found:
            self._last = None
            return ''
        age, tag, text = found[0]
        at = time.time() - age
        # the same event read again keeps its time: the age comes in 0.1 s steps
        if not self._last or self._last[1:] != (tag, text) or abs(self._last[0] - at) > 2:
            self._last = (at, tag, text)
        return f'{stamp(time.time() - self._last[0])}, {tag}, {text}'

    def read_firmware(self):
        idn = self.io.do('*IDN?').split(',')
        if len(idn) != 4:
            raise CommunicationFailedError(f'unexpected reply to *IDN?: {idn}')
        self.serial = idn[2]
        return idn[3]

    @nopoll
    def read_serial(self):
        self.read_firmware()
        return self.serial

    def read_run_time(self):
        return float(self.io.get('HOURS?')[0])

    @Command(result=StringType())
    def sync_time(self):
        """Set the board clock from the clock of the computer this server
        runs on. Gives back the board clock as it then reads."""
        self.io.do(f'TIME SET {stamp()};TIME?')
        return self.read_time()

    @Command(IntRange(1, 100), result=ArrayOf(StringType(), 0, 100))
    def events(self, value):
        """The last events of the board log, newest first, as many as
        asked for (1 to 100): date and time, tag, text."""
        return [f'{stamp(age)}, {tag}, {text}' for age, tag, text in self.io.events(value)]
