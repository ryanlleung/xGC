"""Run the Frappy driver against a stand-in board.

    python secop/tests/run.py          the fake board (tests/fake_xgc.py)
    python secop/tests/run.py --sim    the simulated board: the firmware
                                       itself, compiled to WebAssembly
                                       (simulator/tests/tcp-board.js, needs node)

Needs frappy-core (pip install frappy-core). Starts the board and
frappy-server on spare local ports, talks SECoP to it with the Frappy
client, and prints PASS or FAIL for each check.

The fake board covers every state through its TEST lines. The simulated
board is started three times: Network control On, Network control Off
(read only), and OFF as at power-up (then turned on with turn_on).
"""

import os
import re
import socket
import subprocess
import sys
import tempfile
import time
from datetime import datetime
from pathlib import Path

from frappy.client import SecopClient

HERE = Path(__file__).resolve().parent
SECOP = HERE.parent
REPO = SECOP.parent
failures = 0

SIM_SPEED = 20   # a whole Purge into Low temp takes about 25 s
VERSION = re.search(r'XGC_FW_VERSION\s+"([^"]+)"', (REPO / 'firmware' / 'xgc_config.h').read_text()).group(1)
STAMP = r'\d{4}-\d\d-\d\d \d\d:\d\d:\d\d'


def clock_off(text):
    """How far a board time (YYYY-MM-DD HH:MM:SS) is from this computer's, s."""
    return abs((datetime.strptime(text, '%Y-%m-%d %H:%M:%S') - datetime.now()).total_seconds())


def check(name, ok, detail=''):
    global failures
    print(('PASS ' if ok else 'FAIL ') + name + (f'  ({detail})' if detail and not ok else ''))
    failures += not ok


def wait_until(pred, timeout=15):
    end = time.time() + timeout
    while time.time() < end:
        try:
            if pred():
                return True
        except Exception:
            pass
        time.sleep(0.3)
    return False


def refused(action, text):
    """True if action raises an error whose message holds text."""
    try:
        action()
    except Exception as e:
        return text in str(e)
    return False


def fake_test(port, line):
    """A TEST line to the fake board (its own connection; it takes several)."""
    with socket.create_connection(('127.0.0.1', port)) as s:
        s.sendall((line + '\n').encode())
        time.sleep(0.3)


def start_board(kind, port, *flags):
    if kind == 'fake':
        cmd = [sys.executable, str(HERE / 'fake_xgc.py'), str(port)]
    else:
        cmd = ['node', str(REPO / 'simulator' / 'tests' / 'tcp-board.js'), str(port), str(SIM_SPEED), *flags]
    board = subprocess.Popen(cmd, stdout=subprocess.PIPE, text=True)
    board.stdout.readline()   # the port is open
    return board


def with_server(kind, board_port, secop_port, checks, *flags):
    """Start the board and the Frappy server, run checks(client, get), stop both."""
    tmp = tempfile.mkdtemp()
    env = dict(os.environ, XGC_URI=f'tcp://127.0.0.1:{board_port}',
               FRAPPY_CONFDIR=str(SECOP / 'cfg'), FRAPPY_LOGDIR=tmp, FRAPPY_PIDDIR=tmp,
               PYTHONPATH=str(SECOP) + os.pathsep + os.environ.get('PYTHONPATH', ''))
    board = start_board(kind, board_port, *flags)
    server = subprocess.Popen(['frappy-server', '-q', '-p', str(secop_port),
                               '-c', str(SECOP / 'cfg' / 'xgc_cfg.py'), 'xgc'], env=env,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    try:
        client = SecopClient(f'localhost:{secop_port}')
        wait_until(lambda: client.connect(1) or True, 20)
        get = lambda m, p: client.getParameter(m, p)[0]
        checks(client, get)
        client.disconnect()
    finally:
        server.terminate()
        err, _ = server.communicate(timeout=10)
        board.terminate()
        board.wait(timeout=10)
    return err


def mode(get):
    return get('mode', 'value').name


def main_checks(kind):
    def checks(client, get):
        check('reads the sample space at 1000 mbar',
              wait_until(lambda: abs(get('sample_space', 'value') - 1000) < 20), get('sample_space', 'value'))
        check('reads the pump line pumped', wait_until(lambda: get('pump_line', 'value') < 0.01),
              get('pump_line', 'value'))
        check('reads the setpoint, 10 mbar', wait_until(lambda: abs(get('sample_space', 'setpoint') - 10) < 1e-6),
              get('sample_space', 'setpoint'))
        check('starts in IDLE, IDLE status, not purged', wait_until(
            lambda: mode(get) == 'IDLE' and get('mode', 'status')[0].name == 'IDLE'
            and get('mode', 'purged') is False), (get('mode', 'value'), get('mode', 'status')))
        check('valves: pump valve SHUT, helium valve 0 %', wait_until(
            lambda: get('pump_valve', 'value').name == 'SHUT' and get('helium_valve', 'value') == 0),
            (get('pump_valve', 'value'), get('helium_valve', 'value')))
        check('helium supply OK, no faults', wait_until(
            lambda: get('system', 'helium_supply') == 'OK' and get('system', 'alarm_text') == ''))
        check(f'firmware reads {VERSION}, with a chip id', wait_until(
            lambda: get('system', 'firmware') == VERSION and len(get('system', 'serial')) == 24),
            (get('system', 'firmware'), get('system', 'serial')))
        hours = 336.0 if kind == 'fake' else 0.0
        check(f'run time reads {hours} h', wait_until(lambda: get('system', 'run_time') == hours),
              get('system', 'run_time'))
        check('sample space gauge reads PCR 280 via OmniControl',
              wait_until(lambda: get('sample_space', 'gauge') == 'PCR 280 via OmniControl'),
              get('sample_space', 'gauge'))

        check('LOW_TEMP before Purge refused (ERR 221)',
              refused(lambda: client.setParameter('mode', 'target', 'LOW_TEMP'), 'Purge first'))
        check('HIGH_TEMP before Purge refused (ERR 221)',
              refused(lambda: client.setParameter('mode', 'target', 'HIGH_TEMP'), 'Purge first'))
        check('setpoint at Band min refused (ERR 212)',
              refused(lambda: client.setParameter('sample_space', 'setpoint', 5), 'above Band min'))
        check('setpoint above 100 mbar refused (the driver\'s range)',
              refused(lambda: client.setParameter('sample_space', 'setpoint', 200), ''))
        client.setParameter('sample_space', 'setpoint', 8)
        check('setpoint 8 mbar written and read back',
              wait_until(lambda: abs(client.getParameter('sample_space', 'setpoint', trycache=False)[0] - 8) < 1e-6),
              get('sample_space', 'setpoint'))

        client.setParameter('mode', 'target', 'PURGE')
        check('PURGE started: BUSY, the step in the status', wait_until(
            lambda: mode(get) == 'PURGE' and get('mode', 'status')[0].name == 'BUSY'
            and get('mode', 'status')[1].startswith('PURGE 1/') and get('mode', 'step').startswith('PURGE 1/')),
            (get('mode', 'value'), get('mode', 'status')))
        check('Purge pumps: pump valve OPEN', wait_until(lambda: get('pump_valve', 'value').name == 'OPEN'),
              get('pump_valve', 'value'))
        check('another mode while Purge runs refused (ERR 220)',
              refused(lambda: client.setParameter('mode', 'target', 'SAMPLE_CHANGE'), 'Go to Idle first'))
        check('Purge fills: helium valve open, pump valve shut', wait_until(
            lambda: get('helium_valve', 'value') > 0 and get('pump_valve', 'value').name == 'SHUT', 30),
            (get('helium_valve', 'value'), get('pump_valve', 'value')))
        check('Purge goes on into Low temp: Purged, target follows, IDLE status', wait_until(
            lambda: mode(get) == 'LOW_TEMP' and get('mode', 'target').name == 'LOW_TEMP'
            and get('mode', 'purged') is True and get('mode', 'status')[0].name == 'IDLE', 60),
            (get('mode', 'value'), get('mode', 'target'), get('mode', 'purged')))
        check('Low temp fills towards 8 mbar', wait_until(
            lambda: 4 < get('sample_space', 'value') < 12, 30), get('sample_space', 'value'))
        client.execCommand('mode', 'stop')
        check('stop: IDLE, both valves off', wait_until(
            lambda: mode(get) == 'IDLE' and get('helium_valve', 'value') == 0), get('mode', 'value'))
        client.setParameter('mode', 'target', 'HIGH_TEMP')
        check('HIGH_TEMP after Purge: started, pump valve OPEN', wait_until(
            lambda: mode(get) == 'HIGH_TEMP' and get('pump_valve', 'value').name == 'OPEN'),
            (get('mode', 'value'), get('pump_valve', 'value')))
        client.setParameter('mode', 'target', 'HIGH_TEMP')
        check('HIGH_TEMP again while it runs: nothing to do', mode(get) == 'HIGH_TEMP')
        client.setParameter('mode', 'target', 'IDLE')
        check('target IDLE ends the mode', wait_until(lambda: mode(get) == 'IDLE'), get('mode', 'value'))
        if kind == 'sim':   # the pump valve shuts through its switches, then the pump line must be ready
            wait_until(lambda: get('pump_valve', 'value').name == 'SHUT' and get('pump_line', 'value') < 0.01, 30)
        client.setParameter('mode', 'target', 'SAMPLE_CHANGE')
        check('SAMPLE_CHANGE started, helium valve opens', wait_until(
            lambda: mode(get) == 'SAMPLE_CHANGE' and get('helium_valve', 'value') > 0),
            (get('mode', 'value'), get('helium_valve', 'value')))
        client.execCommand('mode', 'stop')
        check('stop ends Sample change', wait_until(lambda: mode(get) == 'IDLE'))

        clock_checks(client, get, kind)
        event_checks(client, get)
        client.execCommand('system', 'reset')
        check('reset with no fault: nothing to do', get('system', 'alarm_text') == '')
        names = {m: set(client.modules[m]['parameters']) | set(client.modules[m]['commands'])
                 for m in client.modules}
        check('no raw text link on the node', 'xgc_io' not in names, sorted(names))
        check('MANUAL cannot be asked for', refused(lambda: client.setParameter('mode', 'target', 'MANUAL'), ''))

        if kind == 'fake':
            fake_checks(client, get)

    return checks


def clock_checks(client, get, kind):
    if kind == 'fake':   # the stand-in's clock is not set at start
        check('clock not set: time reads empty', wait_until(lambda: get('system', 'time') == ''),
              get('system', 'time'))
    now = client.execCommand('system', 'sync_time')[0]
    check('sync_time sets the board clock to this computer\'s', clock_off(now) < 60, now)
    check('time reads the board clock', wait_until(lambda: clock_off(get('system', 'time')) < 120),
          get('system', 'time'))


def event_checks(client, get):
    events = client.execCommand('system', 'events', 30)[0]
    check('events gives the log, each line a date and time, a tag and a text',
          len(events) >= 5 and all(re.fullmatch(STAMP + r', [^,]+, .+', e) for e in events), events[:3])
    check('events is newest first', any('STOP' in e for e in events[:3])
          and events.index(next(e for e in events if 'Sample change started' in e))
          < events.index(next(e for e in events if 'Purge started' in e)), events[:6])
    check('events 1 gives one event', len(client.execCommand('system', 'events', 1)[0]) == 1)
    check('events 0 and 101 refused (the driver\'s range)',
          refused(lambda: client.execCommand('system', 'events', 0), '')
          and refused(lambda: client.execCommand('system', 'events', 101), ''))
    check('last_event shows the newest event', wait_until(
        lambda: re.fullmatch(STAMP + r', .*(?i:stop).*', get('system', 'last_event')), 15),
        get('system', 'last_event'))


def fake_checks(client, get):
    """The states only the screen or the rig reaches, through the fake board's TEST lines."""
    port = PORTS['fake'][0]

    client.setParameter('mode', 'target', 'LOW_TEMP')
    wait_until(lambda: mode(get) == 'LOW_TEMP')
    fake_test(port, 'TEST FAULT F-3')
    check('fault: mode ERROR, back in IDLE, alarm_text gives its text', wait_until(
        lambda: get('mode', 'status')[0].name == 'ERROR' and 'F-3' in get('mode', 'status')[1]
        and mode(get) == 'IDLE' and get('system', 'alarm_text') == 'F-3 Helium supply lost'),
        (get('mode', 'status'), get('system', 'alarm_text')))
    check('fault: the log has it', wait_until(lambda: 'F-3, Helium supply lost' in get('system', 'last_event')),
          get('system', 'last_event'))
    check('fault: a start refused (ERR 203)',
          refused(lambda: client.setParameter('mode', 'target', 'PURGE'), 'Reset the fault first'))
    client.execCommand('system', 'reset')
    check('reset clears the fault', get('system', 'alarm_text') == ''
          and wait_until(lambda: get('mode', 'status')[0].name == 'IDLE'), get('mode', 'status'))

    fake_test(port, 'TEST CAUSE F-5')
    check('reset with the cause still there refused (ERR 210), the fault stays',
          wait_until(lambda: get('system', 'alarm_text') == 'F-5 Pump not ready')
          and refused(lambda: client.execCommand('system', 'reset'), 'cause still present')
          and get('system', 'alarm_text') == 'F-5 Pump not ready', get('system', 'alarm_text'))
    fake_test(port, 'TEST CLEAR')
    client.execCommand('system', 'reset')
    check('reset once the cause has gone clears it', get('system', 'alarm_text') == '')

    fake_test(port, 'TEST HELIUM LOW')
    check('helium supply LOW read', wait_until(lambda: get('system', 'helium_supply') == 'LOW'))
    check('no helium supply: a start refused (ERR 222)',
          refused(lambda: client.setParameter('mode', 'target', 'SAMPLE_CHANGE'), 'No helium supply'))
    fake_test(port, 'TEST HELIUM OK')
    fake_test(port, 'TEST PT1 NONE')
    check('sample space gauge unplugged: ERROR, no reading', wait_until(
        lambda: get('sample_space', 'status') == (get('sample_space', 'status')[0], 'no reading')
        and get('sample_space', 'status')[0].name == 'ERROR'), get('sample_space', 'status'))
    check('no valid pressure: a start refused (ERR 205)',
          refused(lambda: client.setParameter('mode', 'target', 'PURGE'), 'No valid pressure'))
    fake_test(port, 'TEST PT1 OK')
    fake_test(port, 'TEST PUMP FAULT')
    check('pump valve switches wrong: FAULT, ERROR', wait_until(
        lambda: get('pump_valve', 'value').name == 'FAULT' and get('pump_valve', 'status')[0].name == 'ERROR'))
    check('pump valve not shown shut: a start refused (ERR 224)',
          refused(lambda: client.setParameter('mode', 'target', 'PURGE'), 'Pump valve not shown shut'))
    fake_test(port, 'TEST PUMP OK')

    fake_test(port, 'TEST REMOTE 0')
    net_off_checks(client, get)
    fake_test(port, 'TEST REMOTE 1')

    fake_test(port, 'TEST OFF')
    off_checks(client, get)


def net_off_checks(client, get):
    check('Network control Off: a start refused (ERR 211)',
          refused(lambda: client.setParameter('mode', 'target', 'PURGE'), 'Read only over the network'))
    check('Network control Off: stop refused (ERR 211)',
          refused(lambda: client.execCommand('mode', 'stop'), 'Read only over the network'))
    check('Network control Off: setpoint refused (ERR 211)',
          refused(lambda: client.setParameter('sample_space', 'setpoint', 20), 'Read only over the network'))
    check('Network control Off: turn_on refused (ERR 211)',
          refused(lambda: client.execCommand('system', 'turn_on'), 'Read only over the network'))
    check('Network control Off: sync_time refused (ERR 211)',
          refused(lambda: client.execCommand('system', 'sync_time'), 'Read only over the network'))
    check('Network control Off: events still read', len(client.execCommand('system', 'events', 1)[0]) == 1)
    check('Network control Off: readings still read',
          client.getParameter('sample_space', 'value', trycache=False)[0] > 0)


def off_checks(client, get):
    check('OFF: mode reads OFF, DISABLED', wait_until(
        lambda: mode(get) == 'OFF' and get('mode', 'status')[0].name == 'DISABLED'),
        (get('mode', 'value'), get('mode', 'status')))
    check('OFF: a start refused (ERR 213)',
          refused(lambda: client.setParameter('mode', 'target', 'PURGE'), 'Controller is off'))
    check('OFF: readings still read', get('sample_space', 'value') > 0)
    client.execCommand('system', 'turn_on')
    check('turn_on: IDLE', wait_until(
        lambda: mode(get) == 'IDLE' and get('mode', 'status')[0].name == 'IDLE'), get('mode', 'status'))
    client.execCommand('system', 'turn_on')
    check('turn_on when on: still IDLE', mode(get) == 'IDLE')
    client.setParameter('mode', 'target', 'SAMPLE_CHANGE')
    check('turned on: a mode starts', wait_until(lambda: mode(get) == 'SAMPLE_CHANGE'), get('mode', 'value'))
    client.execCommand('mode', 'stop')


def read_only_checks(client, get):
    check('reads a pressure', wait_until(lambda: get('sample_space', 'value') > 0))
    net_off_checks(client, get)
    check('Network control Off: still IDLE', mode(get) == 'IDLE')


def log_errors(err, what):
    bad = [l for l in err.splitlines() if 'ERROR' in l or 'Traceback' in l]
    check(f'server log has no errors ({what})', not bad, '; '.join(bad[:3]))


PORTS = {'fake': (15611, 15711), 'sim': (15612, 15712)}

if __name__ == '__main__':
    kind = 'sim' if '--sim' in sys.argv else 'fake'
    board_port, secop_port = PORTS[kind]
    print(f'-- {kind} board')
    log_errors(with_server(kind, board_port, secop_port, main_checks(kind)), kind)
    if kind == 'sim':
        print('-- simulated board, Network control Off')
        log_errors(with_server(kind, board_port + 10, secop_port + 10, read_only_checks, '--remote-off'),
                   'read only')
        print('-- simulated board, OFF as at power-up, then turn_on')
        log_errors(with_server(kind, board_port + 20, secop_port + 20, off_checks, '--off'), 'OFF')
    print('all passed' if not failures else f'{failures} failed')
    sys.exit(1 if failures else 0)
