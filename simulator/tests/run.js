// Scenarios against the firmware build (xgc-wasm.js), in node:
//   node simulator/tests/run.js [--png <dir>]
// Each case boots a new board over the simulated rig (wasm/sim_io.c) and
// checks the firmware's replies, events and outputs. Most cases start modes
// through the test hooks (sim-node.js), as the Mode page's tiles do, or by
// MODE on the text port; the screen cases at the end tap the screen.
const { load, CFG, RIG, MODE } = require('./sim-node.js');
const fs = require('fs'), path = require('path');
const firmwareVersion = fs.readFileSync(path.join(__dirname, '../../firmware/xgc_config.h'), 'utf8')
  .match(/#define\s+XGC_FW_VERSION\s+"([^"]+)"/)[1];
const pngDir = process.argv.includes('--png') ? process.argv[process.argv.indexOf('--png') + 1] : null;
let failed = 0;
function check(name, ok, detail) {
  console.log((ok ? 'ok   ' : 'FAIL ') + name + (ok || !detail ? '' : '\n     ' + detail));
  if (!ok) failed++;
}
function shot(s, name) { if (pngDir) s.png(path.join(pngDir, name + '.png')); }
const evText = s => s.events().join('\n');
const tail = (t, n = 600) => t.length > n ? '...' + t.slice(-n) : t;

// A board up and reading, Network control On.
function board(opts = {}) { return load().boot(opts.flash, opts).run(2000); }
// A Purge running to its end: Purged set and Low temp started. The time
// taken, or -1.
const purgeDone = (s, ms = 900000, step = 1000) => s.until(() => s.mode() === MODE.LOW && s.purged(), ms, step);
// A short Purge (one cycle), then the Low temp it starts holding at the setpoint.
function purgedBoard(opts = {}) {
  const s = board(opts);
  s.save(CFG.PU_CYCLES, 1);
  if (s.start(MODE.PURGE)) throw new Error('Purge refused: ' + s.why());
  if (purgeDone(s) < 0) throw new Error('Purge did not go on into Low temp with Purged set:\n' + tail(evText(s)));
  if (s.until(() => s.step() === 'Low temp hold', 900000, 1000) < 0) throw new Error('Low temp did not reach its hold:\n' + tail(evText(s)));
  s.tap(200, 20, 300);   // a touch: lights the screen if the fill took past the 10 min dim
  return s;
}
// High temp pumped to the pumped down alarm level: its vacuum check armed
// (it has no Pump to). The time taken, or -1.
function highArmed(s, ms) {
  const t = s.until(() => s.step() === 'High temp pump' && s.reading(0) <= s.setting(CFG.CK_VAC_LVL), ms, 1000);
  s.run(1000);
  return t;
}
// The outputs never both on: sampled every 10 ms while f runs the board.
function watchBoth(s, ms) {
  let both = 0, gap = Infinity, lastOff = null, prev = { p: false, h: false };
  for (let t = 0; t < ms; t += 10) {
    s.x.sim_run(10); s.drain();
    const p = !!s.get(RIG.PILOT), h = s.get(RIG.HE_CMD) > 0;
    if (p && h) both++;
    // Dead time: from one output going off to the other coming on.
    if ((prev.p && !p) || (prev.h && !h)) lastOff = t;
    if (((!prev.p && p) || (!prev.h && h)) && lastOff !== null) gap = Math.min(gap, t - lastOff);
    prev = { p, h };
  }
  return { both, gap };
}

{ // A stale committed bundle must not silently test an older firmware release.
  const s = load();
  check('bundle matches XGC_FW_VERSION', s.version() === firmwareVersion, s.version() + ' vs ' + firmwareVersion);
}

{ // Power-up: Idle, both valves off, nothing sent unasked.
  const s = load().boot(null, { remote: false }).run(3000);
  check('boot sends nothing unasked', s.out === '', s.out);
  check('boot Idle, both outputs off', s.mode() === MODE.IDLE && !s.get(RIG.PILOT) && s.get(RIG.HE_CMD) === 0);
  const st = s.cmd('MODE?;STEP?;VALVES?;HELIUM?;PURGED?;ALARM?');
  check('boot status', st === 'MODE IDLE;STEP IDLE;VALVES PUMP SHUT HELIUM 0.0 %;HELIUM OK;PURGED 0;ALARM NONE\r\n', st);
  check('boot events', /SYS Started, xGC .* Off, both valves off/.test(evText(s)) && /CFG No saved settings/.test(evText(s)), evText(s));
  check('boot readings', s.cmd('PRESSURE?') === 'PRESSURE 1.00E+03 1.00E-03 mbar\r\n', s.out);
  check('*IDN?', /^MercShore,xGC,[0-9A-F]{24},/.test(s.cmd('*IDN?')) && s.out.trim().endsWith(firmwareVersion), s.out);
  shot(s, 'home-idle');
  // Network control Off (the factory default): queries answer, set commands do not.
  check('Remote Off refuses set commands', s.cmd('MODE PURGE') === 'ERR 211 Read only over the network\r\n' &&
    s.cmd('STOP') === 'ERR 211 Read only over the network\r\n' && s.mode() === MODE.IDLE, s.out);
}

{ // OFF: every start. Starts refused (213), the screen black with the
  // power symbol, the backlight dark 30 s after the last touch; one tap
  // lights it, a double tap turns it on (the logo and bar, then Home in
  // Idle). Power options on Home: Shut down from Idle, refused while a mode
  // runs. TURN ON on the text port. A restart is OFF again.
  const lum = (s, x, y) => { const c = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[y * 480 + x];
    return ((c >> 11) & 31) * 2 + ((c >> 5) & 63) + (c & 31) * 2; };
  const homeUp = s => { const v = lum(s, 300, 20); return v > 10 && v < 150; };   // the header, not the OFF layer
  const s = load().boot(null, { off: true }).run(2000);
  check('OFF at start: both outputs off, starts refused 213', s.off() && !s.get(RIG.PILOT) && s.get(RIG.HE_CMD) === 0 &&
        s.start(MODE.PURGE) === 213 && s.why() === 'Controller is off: turn it on first', s.why());
  check('OFF: MODE OFF, STEP OFF', s.cmd('MODE?;STEP?') === 'MODE OFF;STEP OFF\r\n', s.out);
  check('OFF: MODE PURGE refused 213', s.cmd('MODE PURGE') === 'ERR 213 Controller is off: turn it on first\r\n', s.out);
  check('OFF: Manual refused', s.x.sim_manual_pump(1) === 0 && !s.get(RIG.PILOT), s.why());
  check('OFF: black, the power symbol grey', lum(s, 10, 10) === 0 && lum(s, 240, 80) > 100, lum(s, 10, 10) + ' ' + lum(s, 240, 80));
  shot(s, 'off');
  s.run(27000);
  check('OFF: lit until 30 s after the last touch', s.x.sim_backlight() === 255, String(s.x.sim_backlight()));
  s.run(2000);
  check('OFF: dark after 30 s', s.x.sim_backlight() === 0, String(s.x.sim_backlight()));
  s.tap(240, 136, 800);
  check('OFF: one tap lights it, still off', s.x.sim_backlight() === 255 && s.off(), s.x.sim_backlight() + ' ' + s.off());
  s.tap(240, 136, 100);
  s.tap(240, 136, 100);
  check('Double tap: on, the logo on white', !s.off() && lum(s, 10, 10) > 150 && s.mode() === MODE.IDLE, lum(s, 10, 10));
  shot(s, 'turning-on');
  s.run(3000);
  check('Turned on: Home in Idle', s.screen() === 'Home' && homeUp(s) && s.cmd('MODE?') === 'MODE IDLE\r\n',
        s.screen() + ' ' + lum(s, 300, 20) + ' ' + s.out);
  check('Turned on: the event', /OFF Turned on \(screen\): Idle/.test(evText(s)), tail(evText(s)));
  // Power options: Cancel, Restart, Shut down.
  s.run(1000);
  s.tap(22, 20, 600);
  check('Power options', /^Power options\n/.test(s.popupText()), s.popupText());
  shot(s, 'power-options');
  s.tap(377, 145, 600);   // Shut down
  check('Shut down: OFF, both outputs off', s.off() && !s.popup() && !s.get(RIG.PILOT) && s.get(RIG.HE_CMD) === 0 &&
        lum(s, 10, 10) === 0 && /OFF Shut down \(screen\): both valves off, Off/.test(evText(s)), tail(evText(s)));
  check('TURN ON', s.cmd('TURN ON') === '' && !s.off() && /NET Text port: turned on/.test(evText(s)) &&
        /OFF Turned on \(text port\): Idle/.test(evText(s)), s.out + tail(evText(s)));
  s.run(300);
  check('TURN ON: the logo and bar, as the double tap', lum(s, 10, 10) > 150, String(lum(s, 10, 10)));
  s.run(3000);
  check('TURN ON: then Home', s.screen() === 'Home' && homeUp(s), s.screen() + ' ' + lum(s, 300, 20));
  const ev = s.events().length;
  check('TURN ON when on: nothing', s.cmd('TURN ON') === '' && s.events().length === ev, s.out);
  check('TURN OFF: 101', s.cmd('TURN OFF') === 'ERR 101 Expected: TURN ON\r\n', s.out);
  check('Shut down refused while a mode runs', s.start(MODE.SAMPLE) === 0 && s.x.sim_shut_down() === 0 && !s.off() &&
        s.why() === 'Go to Idle first', s.why());
  s.run(1000);
  s.tap(22, 20, 600);
  check('Power icon while a mode runs: Go to Idle first', /^Go to Idle first/.test(s.popupText()) && s.mode() === MODE.SAMPLE,
        s.popupText());
  const r = load().boot(s.flash(), { reset: 2, off: true }).run(2000);
  check('A restart is OFF again', r.off() && r.mode() === MODE.IDLE && lum(r, 10, 10) === 0, String(r.off()));
}

{ // Start-up: the I/O boards' wait. The board's own start outlasts the
  // DIGI I/O's 600 ms watchdog (sim_main.c), and a Click can be slow to
  // answer after power-up: neither is F-1. One that never answers is F-1
  // once the 10 s wait is over. The turning-on screen waits with it.
  const white = s => { const c = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[10 * 480 + 10];
    return ((c >> 11) & 31) * 2 + ((c >> 5) & 63) + (c & 31) * 2 > 150; };   // the logo's white, not Home's header
  // Dark text on the step line under the bar (y 226 to 245).
  const stepLine = s => { const fb = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272); let n = 0;
    for (let y = 226; y < 246; y++) for (let x = 140; x < 340; x++) { const c = fb[y * 480 + x]; if (((c >> 11) & 31) < 20) n++; }
    return n; };
  const ioEv = s => s.events().filter(e => /^IO /.test(e)).join('\n');
  const a = load().boot(null, { off: true }).run(3000);
  check('Power-up: no F-1, no I/O event, the watchdog run out while the board started cleared', a.faults() === '' &&
    ioEv(a) === '' && a.cmd('ALARM?') === 'ALARM NONE\r\n', a.faults() + '\n' + tail(evText(a)));
  a.tap(240, 136, 100); a.tap(240, 136, 100);
  check('Turning on after the wait: no step line', white(a) && stepLine(a) === 0, String(stepLine(a)));
  a.run(3000);
  check('Turning on after the wait: Home', a.screen() === 'Home' && !white(a), a.screen());
  // The DIGI I/O answering 4 s after power-up, turned on at once.
  const b = load().boot(null, { off: true, rig: { [RIG.DIO_LATE]: 4 } }).run(300);
  b.tap(240, 136, 100); b.tap(240, 136, 100);
  b.run(2500);
  check('DIGI I/O slow to start: the turning-on screen waits, "Connecting to the I/O boards"', !b.off() && white(b) &&
    stepLine(b) > 30 && b.faults() === '', stepLine(b) + ' ' + b.faults());
  shot(b, 'turning-on-connecting');
  b.run(3500);
  check('DIGI I/O slow to start: then Home, no F-1', b.screen() === 'Home' && !white(b) && b.faults() === '' &&
    b.cmd('ALARM?') === 'ALARM NONE\r\n', b.screen() + ' ' + b.faults() + '\n' + tail(evText(b)));
  check('DIGI I/O slow to start: the event says when', /IO Both I\/O boards answering, 4\.\d s after start-up/.test(ioEv(b)) &&
    !/not answering/.test(ioEv(b)), ioEv(b));
  // The AD-SWIO answering 3 s after power-up: no F-1, and no F-2 from its gauges.
  const c = load().boot(null, { rig: { [RIG.AIO_LATE]: 3 } }).run(6000);
  check('AD-SWIO slow to start: no fault, the gauges read', c.faults() === '' && c.reading(0) !== -2147483648 &&
    c.reading(1) !== -2147483648, c.faults() + ' ' + c.reading(0) + '\n' + tail(evText(c)));
  // A DIGI I/O that never answers: the turning-on screen waits 10 s, then F-1 with its reason.
  const d = load().boot(null, { off: true, rig: { [RIG.DIO_DEAD]: 1 } }).run(300);
  d.tap(240, 136, 100); d.tap(240, 136, 100);
  d.run(8000);
  check('DIGI I/O never answering: no F-1 inside the 10 s wait, the turning-on screen up', d.faults() === '' && white(d) &&
    stepLine(d) > 30, d.faults() + ' ' + stepLine(d));
  const t = d.until(() => d.faults() !== '', 4000, 50);
  check('DIGI I/O never answering: F-1 at the end of the wait, then Home', d.faults() === 'F-1' && t >= 0 &&
    /Digital I\/O board \(.*\) not answering at start-up/.test(ioEv(d)) && /^ALARM F-1,0,Digital I\/O board .* not answering/.test(d.cmd('ALARM?')),
    d.faults() + ' at ' + t + '\n' + ioEv(d) + '\n' + d.out);
  d.run(1500);
  check('DIGI I/O never answering: Home shows F-1', d.screen() === 'Home' && !white(d), d.screen());
  d.set(RIG.DIO_DEAD, 0).run(3000);
  check('DIGI I/O answering later: F-1 reset', d.cmd('ALARM RESET') === '' && d.faults() === '' &&
    /Digital I\/O board .* answering again/.test(ioEv(d)), d.out + d.faults() + '\n' + ioEv(d));
}

{ // The text port's rules.
  const s = board();
  check('unknown command', s.cmd('VALVE?') === 'ERR 100 Unknown command\r\n', s.out);
  check('queries joined by ;', s.cmd('MODE?; HELIUM? ;PURGED?') === 'MODE IDLE;HELIUM OK;PURGED 0\r\n', s.out);
  check('first refusal ends the line', s.cmd('MODE?;BOGUS;HELIUM?') === 'MODE IDLE;ERR 100 Unknown command\r\n', s.out);
  check('EVENT? alone on its line', s.cmd('MODE?;EVENT?') === 'MODE IDLE;ERR 104 EVENT? must be on its own line\r\n', s.out);
  check('EVENT? n', /^EVENT 2\r\n.*\r\n.*\r\n$/.test(s.cmd('EVENT? 2', 1000)), s.out);
  check('line too long', s.cmd('MODE?' + ' '.repeat(300)) === 'ERR 103 Line too long\r\n', s.out);
  check('MODE word refused', s.cmd('MODE WARM') === 'ERR 101 Expected: MODE IDLE, PURGE, LOW TEMP, HIGH TEMP or SAMPLE CHANGE\r\n', s.out);
  check('MODE MANUAL refused', s.cmd('MODE MANUAL') === 'ERR 212 Manual is on the screen only\r\n', s.out);
  check('SETPOINT? factory', s.cmd('SETPOINT?') === 'SETPOINT 1.00E+01 mbar\r\n', s.out);
  check('SETPOINT plain', s.cmd('SETPOINT 7') === '' && s.cmd('SETPOINT?') === 'SETPOINT 7.00E+00 mbar\r\n', s.out);
  check('SETPOINT at or below Band min refused', s.cmd('SETPOINT 5') === 'ERR 212 Setpoint must be above Band min\r\n' &&
    s.setting(CFG.LT_SP) === 7000, s.out);
  check('SETPOINT exponent', s.cmd('SETPOINT 1.5E+01') === '' && s.setting(CFG.LT_SP) === 15000, String(s.setting(CFG.LT_SP)));
  check('SETPOINT range', s.cmd('SETPOINT 0.05') === 'ERR 102 Outside 0.1 to 100 mbar\r\n' &&
    s.cmd('SETPOINT 101') === 'ERR 102 Outside 0.1 to 100 mbar\r\n' && s.setting(CFG.LT_SP) === 15000, s.out);
  check('SETPOINT form', s.cmd('SETPOINT ten') === 'ERR 101 Expected: SETPOINT <mbar>\r\n', s.out);
  check('SETPOINT too long refused, not cut short', s.cmd('SETPOINT ' + '0'.repeat(22) + '10000') === 'ERR 101 Expected: SETPOINT <mbar>\r\n' &&
    s.setting(CFG.LT_SP) === 15000, s.out);
  check('SETPOINT logged', /NET Text port: setpoint 15\.0 mbar/.test(evText(s)), tail(evText(s)));
  // Saved at once: a power cycle keeps it.
  const t = load().boot(s.flash()).run(2000);
  check('SETPOINT kept over a power cycle', t.setting(CFG.LT_SP) === 15000, String(t.setting(CFG.LT_SP)));
  check('TIME SET', s.cmd('TIME SET 2026-12-01 08:30:00') === '' && /^TIME 2026-12-01 08:30:0/.test(s.cmd('TIME?')), s.out);
}

{ // A pressure as a person reads it (gauge_text): three figures, in plain
  // decimals from 1 mbar up and in exponent form with one exponent digit
  // below; rounded first, then the row.
  const s = load();
  const cases = [[1013.2, '1013'], [900, '900'], [735.4, '735'], [100, '100'], [99.96, '100'], [99.94, '99.9'],
    [10.13, '10.1'], [10, '10.0'], [9.996, '10.0'], [9.64, '9.64'], [1, '1.00'], [0.9996, '1.00'], [0.999, '9.99E-1'],
    [0.108, '1.08E-1'], [0.1, '1.00E-1'], [0.09996, '1.00E-1'], [0.0999, '9.99E-2'], [0.02, '2.00E-2'],
    [0.0196, '1.96E-2'], [0.00123, '1.23E-3'], [0.001, '1.00E-3'], [0.0009996, '1.00E-3'], [0.000994, '9.94E-4'],
    [0.00052, '5.20E-4'], [0.00005, '5.00E-5'], [0.00009996, '1.00E-4'], [0.000001, '1.00E-6'], [0, '0'], [-1, '0']];
  const bad = cases.map(([v, t]) => [v, t, s.cstr(s.x.sim_gauge_text(v))]).filter(c => c[1] !== c[2]);
  check('gauge_text: every row and the carries', bad.length === 0, bad.map(c => c[0] + ' -> ' + c[2] + ', not ' + c[1]).join('; '));
  let wide = 0;
  for (let e = -6; e < 6; e += 0.001) wide = Math.max(wide, s.cstr(s.x.sim_gauge_text(10 ** e)).length);
  check('gauge_text: 7 characters at most', wide <= 7, String(wide));
  const dec = [-6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4].map(d => s.cstr(s.x.sim_gauge_decade(d))).join(' ');
  check('gauge_decade: the axis labels', dec === '1E-6 1E-5 1E-4 1E-3 1E-2 1E-1 1 10 100 1000 10000', dec);
}

// Trend's axes: whole decades, the top one 1000 mb at the most.
{
  const s = board();
  const dec = pump => { const v = s.x.sim_trend_decades(pump ? 1 : 0); return v < 0 ? 'none' : (Math.floor(v / 100) - 10) + '..' + (v % 100 - 10); };
  s.run(20000);
  check('Trend axis: air in the sample space, 100 to 1000 mb', dec(false) === '2..3', dec(false));
  check('Trend axis: the pump line at 0.001 mb, 1E-4 to 1E-3', dec(true) === '-4..-3', dec(true));
  s.set(RIG.P1, 1200).run(5000);
  check('Trend axis: 1200 mb in the sample space, still 100 to 1000 mb', dec(false) === '2..3', dec(false));
  s.set(RIG.P1, 1000).run(1000);
  if (s.start(MODE.PURGE)) throw new Error('Purge refused: ' + s.why());
  s.until(() => s.get(RIG.P1) < 0.05, 300000, 500);
  check('Trend axis: a pump-down from air, 1E-2 to 1000 mb', dec(false) === '-2..3', dec(false));
}

{ // Start checks, in the operation manual's order.
  const s = board();
  check('Low temp before Purge: 221', s.start(MODE.LOW) === 221 && s.why() === 'Purge first', s.why());
  s.set(RIG.SUPPLY_OK, 0).run(500);
  check('no helium supply: 222', s.start(MODE.PURGE) === 222 && s.why() === 'No helium supply', s.why());
  s.set(RIG.SUPPLY_OK, 1).set(RIG.PUMP, 0).set(RIG.P2, 5).run(500);
  check('pump not ready: 223', s.start(MODE.PURGE) === 223 && s.why() === 'Pump not ready', s.why());
  s.set(RIG.PUMP, 1).run(10000);
  check('pump ready again', s.start(MODE.PURGE) === 0 && s.mode() === MODE.PURGE, s.why());
  check('a second start: 220', s.start(MODE.PURGE) === 220, s.why());
  check('MODE over the port while running: 220', s.cmd('MODE PURGE') === 'ERR 220 Go to Idle first\r\n', s.out);
  check('MODE IDLE stops', s.cmd('MODE IDLE') === '' && s.mode() === MODE.IDLE && !s.get(RIG.PILOT), s.out);
  const g = board({ rig: { [RIG.PT1_FAIL]: 1 } });
  g.run(2000);
  check('no valid pressure: F-2, then 203', g.faults() === 'F-2' && g.start(MODE.PURGE) === 203, g.faults() + ' ' + g.why());
  const h = purgedBoard();
  h.stop();
  check('High temp after Purge', h.start(MODE.HIGH) === 0, h.why());
}

{ // Purge: pump, shut, settle, fill, the cycles, then Idle with Purged set; outputs never both on, 200 ms dead time.
  const s = board();
  check('Purge factory: pump to 0.020 mbar, settle 5 s', s.setting(CFG.PUMP_TO) === 20 && s.setting(CFG.PU_SETTLE) === 5,
    s.setting(CFG.PUMP_TO) + ' ' + s.setting(CFG.PU_SETTLE));
  s.save(CFG.PU_CYCLES, 2);
  check('Purge starts', s.start(MODE.PURGE) === 0 && s.mode() === MODE.PURGE && s.purged() === false, s.why());
  // Sampled every 10 ms: both outputs, and from the pilot going off to the
  // helium command rising in each cycle (the shut and the settle).
  let both = 0, gap = Infinity, lastOff = null, prev = { p: false, h: false }, pilotOff = null, settle = [], endPump = [];
  for (let t = 0; t < 420000; t += 10) {
    s.x.sim_run(10); s.drain();
    const p = !!s.get(RIG.PILOT), h = s.get(RIG.HE_CMD) > 0;
    if (p && h) both++;
    if ((prev.p && !p) || (prev.h && !h)) lastOff = t;
    if (((!prev.p && p) || (!prev.h && h)) && lastOff !== null) gap = Math.min(gap, t - lastOff);
    if (prev.p && !p) { pilotOff = t; endPump.push(s.reading(0)); }
    if (!prev.h && h && pilotOff !== null && s.mode() === MODE.PURGE) { settle.push(t - pilotOff); pilotOff = null; }
    prev = { p, h };
  }
  check('Purge: the valves never both on', both === 0, both + ' samples');
  check('Purge: dead time 200 ms or more', gap >= 200, 'shortest ' + gap + ' ms');
  check('Purge: both valves off 5 s or more before each fill', settle.length === 2 && settle.every(d => d >= 5000),
    settle.join(', ') + ' ms');
  check('Purge: each pump-down ends at or below 0.020 mbar', endPump.length >= 3 && endPump.every(r => r <= 20), endPump.join(', '));
  purgeDone(s, 400000, 100);
  const ev = evText(s);
  check('Purge ran its cycles', /STEP Purge 1\/2 pump down/.test(ev) && /STEP Purge 1\/2 settle 5 s, both valves shut/.test(ev) &&
    /STEP Purge 2\/2 fill to 900 mbar/.test(ev) && /STEP Purge 1\/2 pump down to 2\.00E-2 mbar/.test(ev) &&
    /STEP Purge final pump down/.test(ev) && /MODE Purge complete: Purged set, Low temp starts/.test(ev), tail(ev, 900));
  check('Purge goes on into Low temp with Purged set', s.mode() === MODE.LOW && s.purged() &&
    /MODE Low temp started \(after Purge\)/.test(ev) && s.cmd('PURGED?;MODE?') === 'PURGED 1;MODE LOW TEMP\r\n',
    s.mode() + ' ' + s.step() + ' ' + s.out + tail(ev, 300));
  s.until(() => s.step() === 'Low temp hold', 400000, 1000);
  const p = s.reading(0);
  check('Low temp holds at the setpoint', p >= 9500 && p <= 10500, String(p));
  shot(s, 'home-low-temp');
  // Purged is not kept: a restart is Idle with both valves off, not purged,
  // and Low temp asks for a Purge first.
  const t = load().boot(s.flash(), { reset: 2 }).run(2000);
  check('restart: Idle, both off, not purged', t.mode() === MODE.IDLE && !t.get(RIG.PILOT) && t.get(RIG.HE_CMD) === 0 &&
    !t.purged() && t.cmd('PURGED?') === 'PURGED 0\r\n' && t.start(MODE.LOW) === 221, t.mode() + ' ' + t.purged() + ' ' + t.why());
  // Shut down clears it too.
  const sd = purgedBoard();
  sd.stop();
  check('Shut down clears Purged', sd.purged() && sd.mode() === MODE.IDLE && sd.x.sim_shut_down() === 1 && !sd.purged() &&
    /OFF Shut down \(screen\): both valves off, Purged cleared, Off/.test(evText(sd)), tail(evText(sd)));
}

{ // Low temp: refills in pulses when the gas cools away and stays inside the band.
  const s = purgedBoard();
  check('Low temp factory: band 10 %, band min 5 mb, opening 20 %, pulse 0.4 s, settle 5 s', s.setting(CFG.LT_BAND) === 100 &&
    s.setting(CFG.LT_BAND_MIN) === 5000 && s.setting(CFG.LT_FILL_OPEN) === 200 && s.setting(CFG.LT_PULSE) === 4 &&
    s.setting(CFG.LT_SETTLE) === 50, [CFG.LT_BAND, CFG.LT_BAND_MIN, CFG.LT_FILL_OPEN, CFG.LT_PULSE, CFG.LT_SETTLE].map(s.setting).join(' '));
  s.x.sim_apply(CFG.LT_BAND_MIN, 500);   // 0.5 mb (over 10 % of 10 mb), so the 180 s below hold several refills
  s.x.sim_apply(CFG.LT_BAND, 0);
  s.set(RIG.SINK, 0.001);   // 0.005 mbar/s at 10 mbar
  // Sampled every 10 ms for 180 s: the helium command only 0 or the fill
  // opening; each opening at most the pulse and one tick (600 ms);
  // 5 s or more between openings (the wait for a steady reading).
  const open = s.setting(CFG.LT_FILL_OPEN) / 10;
  let lo = Infinity, hi = 0, other = [], stretch = 0, longest = 0, lastOff = null, gaps = [], opens = 0, holdMs = 0;
  for (let t = 0; t < 180000; t += 10) {
    s.x.sim_run(10); s.drain();
    const p = s.reading(0), he = s.get(RIG.HE_CMD);
    if (t % 100 === 0 && s.step() === 'Low temp hold') holdMs += 100;
    lo = Math.min(lo, p); hi = Math.max(hi, p);
    if (he !== 0 && he !== open) other.push(he);
    if (he > 0) {
      if (stretch === 0) { opens++; if (lastOff !== null) gaps.push(t - lastOff); }
      stretch += 10;
    } else if (stretch) { longest = Math.max(longest, stretch); stretch = 0; lastOff = t; }
  }
  const sp = s.setting(CFG.LT_SP), band = Math.max(sp * s.setting(CFG.LT_BAND) / 1000, s.setting(CFG.LT_BAND_MIN));
  check('Low temp refills within the band', lo >= sp - band - 300 && hi <= sp + band + 300, 'from ' + lo + ' to ' + hi);
  check('Low temp helium only 0 or the fill opening', opens >= 3 && other.length === 0, opens + ' openings, other: ' + other.slice(0, 5));
  check('Low temp each pulse 600 ms or less', longest > 0 && longest <= 600, 'longest ' + longest + ' ms');
  check('Low temp 5 s or more between pulses', gaps.length >= 2 && Math.min(...gaps) >= 5000, 'shortest ' + Math.min(...gaps) + ' ms');
  check('Low temp no faults', s.faults() === '' && s.mode() === MODE.LOW, s.faults());
  // A pulse that reaches the setpoint ends the fill: Hold until under the
  // setpoint less the band, not a pulse every wait at the setpoint.
  check('Low temp holds between refills', holdMs >= 60000 && opens <= 20, (holdMs / 1000) + ' s in Hold, ' + opens + ' openings');
  // The settings are read live: a new fill opening is the next pulse's.
  s.x.sim_apply(CFG.LT_FILL_OPEN, 600);
  let seen = 0;
  s.until(() => (seen = s.get(RIG.HE_CMD)) > 0, 120000, 10);
  check('Low temp takes a new fill opening at the next pulse', seen === 60, 'opened to ' + seen + ' %');
  s.x.sim_apply(CFG.LT_FILL_OPEN, open * 10);
  // STOP from the screen.
  s.tap(415, 240, 600);
  check('STOP on the screen: Idle, both off', s.mode() === MODE.IDLE && !s.get(RIG.PILOT) && s.get(RIG.HE_CMD) === 0 &&
    /STOP STOP \(screen\): Low temp ended, both valves off/.test(evText(s)), tail(evText(s)));
  // Above the band: Low temp holds with both valves shut; nothing is raised.
  const u = purgedBoard();
  u.set(RIG.P1, 20).run(60000);
  check('Low temp above the band: holds, no alarm', u.faults() === '' && u.mode() === MODE.LOW && u.step() === 'Low temp hold' &&
    u.get(RIG.HE_CMD) === 0 && u.cmd('ALARM?') === 'ALARM NONE\r\n', u.step() + ' ' + u.out);
  check('ALARM OK is no command', /^ERR 100 Unknown command/.test(u.cmd('ALARM OK')), u.out);
  // Gas cooling during the fill takes the reading back under half the
  // setpoint after each feed: the next feed stops half way to the setpoint,
  // so the fill gets there (it stayed at half the setpoint).
  const w = board();
  w.save(CFG.PU_CYCLES, 1);
  w.start(MODE.PURGE);
  purgeDone(w, 900000, 1000);
  w.set(RIG.SINK, 0.01);
  let top = 0;
  const at = w.until(() => { top = Math.max(top, w.reading(0)); return w.reading(0) >= 9900; }, 600000, 100);
  w.run(60000);
  check('Low temp gets to the setpoint while the gas cools', at >= 0 && top <= 10300 && w.reading(0) >= 9000 && !w.faults(),
        'at ' + at + ' ms, highest ' + top + ', now ' + w.reading(0) + ' ' + w.step());
  // From vacuum: under half the setpoint the fill opening without a break,
  // then pulses; the settle step first.
  const v = board();
  v.save(CFG.PU_CYCLES, 1);
  v.start(MODE.PURGE);
  purgeDone(v, 900000, 100);
  let feed = 0, run = 0, pulses = 0, prevOn = false, peak = 0;
  const t0 = v.until(() => v.step() === 'Low temp fill', 120000, 10);
  for (let t = 0; t < 900000 && v.step() !== 'Low temp hold'; t += 10) {
    v.x.sim_run(10); v.drain();
    const on = v.get(RIG.HE_CMD) > 0;
    if (on) run += 10;
    else if (prevOn) { if (run > 1000) feed = Math.max(feed, run); else pulses++; run = 0; }
    prevOn = on;
    peak = Math.max(peak, v.get(RIG.P1));
  }
  const vev = evText(v);
  check('Low temp settle step before the fill', t0 >= 5000 && /STEP Low temp settle: both valves shut until the reading is steady/.test(vev),
    t0 + ' ms\n' + tail(vev));
  check('Low temp from vacuum: one feed, then pulses, to hold', feed > 1000 && pulses >= 5 && v.step() === 'Low temp hold',
    'feed ' + feed + ' ms, ' + pulses + ' pulses, ' + v.step());
  check('Low temp from vacuum: small overshoot', peak <= 10.3, 'peak ' + peak.toFixed(3) + ' mbar');
  // A slow gauge (2 s): the waits stretch, the setpoint holds.
  const g = board();
  g.save(CFG.PU_CYCLES, 1);
  g.set(RIG.PT1_LAG, 2);
  g.start(MODE.PURGE);
  purgeDone(g);
  g.run(600000);
  const gr = g.reading(0);
  check('Low temp with a 2 s gauge: no fault, near the setpoint', g.faults() === '' && g.mode() === MODE.LOW &&
    gr >= 9500 && gr <= 11000, g.faults() + ' ' + gr);
  // A space the pulses cannot fill (fill opening 0): the fill goes on, no fault.
  const f = purgedBoard();
  f.stop();
  f.save(CFG.LT_FILL_OPEN, 0); f.set(RIG.P1, 1).run(500);
  check('Low temp start from 1 mbar', f.start(MODE.LOW) === 0, f.why());
  f.run(20 * 60000);
  check('Low temp cannot reach the band: still filling after 20 min, no fault', f.faults() === '' && f.mode() === MODE.LOW &&
    f.step() === 'Low temp fill' && f.cmd('ALARM?') === 'ALARM NONE\r\n', f.faults() + ' ' + f.step() + '\n' + tail(evText(f)));
}

{ // High temp: pumps the space and keeps pumping; a leak the pump holds
  // under the fault level is no fault, one it cannot hold is F-5 after 60 s.
  const s = purgedBoard();
  s.stop();
  check('High temp starts', s.start(MODE.HIGH) === 0, s.why());
  s.until(() => s.reading(0) <= s.setting(CFG.PUMP_TO), 120000, 1000);
  s.run(30000);
  check('High temp: one step, no target, pumping on past Pump to', s.step() === 'High temp pump' && s.get(RIG.PILOT) === 1 &&
    s.reading(0) <= s.setting(CFG.PUMP_TO) && /STEP High temp pump: pump valve open until the mode ends/.test(evText(s)) &&
    !/High temp hold|High temp pump down/.test(evText(s)), s.step() + ' ' + s.reading(0) + '\n' + tail(evText(s)));
  s.set(RIG.LEAK, 0.02).run(60000);   // a leak the pump holds above Pump to, under the ready level
  check('High temp, a leak held under the ready level: pumping on, no alarm', s.faults() === '' && s.mode() === MODE.HIGH &&
    s.get(RIG.PILOT) === 1 && s.reading(0) > s.setting(CFG.PUMP_TO) && s.reading(0) <= s.setting(CFG.CK_READY) &&
    s.cmd('ALARM?') === 'ALARM NONE\r\n', s.reading(0) + ' ' + s.out);
  s.set(RIG.LEAK, 0.2).run(120000);   // a leak the pump holds between the ready level and the pumped down level
  check('High temp, a leak held between the ready level and the pumped down level: pumping on, no alarm', s.faults() === '' &&
    s.mode() === MODE.HIGH && s.get(RIG.PILOT) === 1 && s.reading(0) > s.setting(CFG.CK_READY) &&
    s.reading(0) <= s.setting(CFG.CK_VAC_LVL), s.faults() + ' ' + s.reading(0));
  s.set(RIG.LEAK, 5);   // a leak the pump cannot hold under the pumped down level, the pump line above it too
  const t = s.until(() => s.faults() !== '', 120000, 500);
  check('High temp, vacuum lost: F-5 after 60 s, Idle, both valves off',
    s.faults() === 'F-5' && s.mode() === MODE.IDLE && !s.get(RIG.PILOT) && s.get(RIG.HE_CMD) === 0 && t >= 59000 && t <= 63000,
    s.faults() + ' at ' + t + ' ms\n' + tail(evText(s)));
  check('High temp, vacuum lost: its detail and the end of the mode', /F-5 Vacuum lost: [\d.]+ mbar for 60 s with the pump valve open/
    .test(evText(s)) && /MODE High temp ended by F-5/.test(evText(s)), tail(evText(s)));
  check('ALARM? F-5 vacuum lost: no reset while the pump line is up', /^ALARM F-5,0,Vacuum lost: /.test(s.cmd('ALARM?')), s.out);
  s.run(10000);   // the pump valve shut, the pump empties its line
  check('ALARM? F-5 vacuum lost: reset possible once the pump line is down', /^ALARM F-5,1,Vacuum lost: /.test(s.cmd('ALARM?')), s.out);
}

{ // F-5 with the pump valve open: the pump stops and air comes back
  // through it, in High temp's hold and in a pump-down from 1000 mb; and
  // no false alarm in every normal pump-down.
  const h = purgedBoard();
  h.stop();
  h.start(MODE.HIGH);
  highArmed(h, 120000);
  // The Pump page (Menu at 415,184, its tile at 84,128) names the check in
  // force, then counts it down; Home's status line keeps to the step.
  const lab = () => { h.x.sim_textfit_all(1); const x = h.cstr(h.x.sim_textfit()); h.x.sim_textfit_all(0); return x; };
  check('High temp: Home\'s status line the step only, no target', lab().includes('"High temp pump"') && !/High temp pump, to|Watching|F-5 in/.test(lab()), lab());
  h.tap(415, 184, 600); h.tap(84, 128, 600); h.tap(182, 72, 600);   // Pump settings, Valve open
  check('High temp pumped down: the Pump page watching with the pumped down alarm', /"Pumped down alarm"/.test(lab()) &&
    /"Watching"/.test(lab()), lab());
  h.set(RIG.PUMP, 0).set(RIG.PUMP_LEAK, 20);
  h.run(20000);
  check('High temp, vacuum lost: the Pump page counts down to F-5', /"F-5 in 4\d s"/.test(lab()) &&
    !/Watching|F-5 in/.test((lab().match(/^.*"High temp pump.*$/m) || [''])[0]) &&
    h.faults() === '', lab());
  const t = 20000 + h.until(() => h.faults() !== '', 120000, 500);
  check('High temp, pump vented: F-5 in 60 s above the fault level', h.faults() === 'F-5' && h.mode() === MODE.IDLE &&
    t >= 60000 && t <= 64000, h.faults() + ' at ' + t);
  check('F-5 not reset while the pump line is up', /^ERR 210 Not reset, cause still present: F-5/.test(h.cmd('ALARM RESET')), h.out);
  h.set(RIG.PUMP, 1).set(RIG.PUMP_LEAK, 0).run(5000);
  check('F-5 reset with the pump back', h.cmd('ALARM RESET') === '' && h.faults() === '', h.out + h.faults());
  // A pump-down that stops falling, before the fault level: from 1000 mb,
  // after a High temp that reached it, the pump stops at about 50 mb and air
  // comes back: F-5 "stalled" once it has not fallen 10 % in 2 min.
  const d = purgedBoard();
  d.stop();
  d.start(MODE.HIGH);
  highArmed(d, 120000);
  d.stop(); d.run(2000);
  d.set(RIG.P1, 1000).run(1000);
  d.start(MODE.HIGH);
  d.until(() => d.reading(0) < 50000, 60000, 100);
  d.set(RIG.PUMP, 0).set(RIG.PUMP_LEAK, 200);
  const td = d.until(() => d.faults() !== '', 180000, 500);
  check('High temp pump-down, pump vented at 50 mb: F-5 stalled in 2 min, Idle, both valves off',
    d.faults() === 'F-5' && d.mode() === MODE.IDLE && !d.get(RIG.PILOT) && d.get(RIG.HE_CMD) === 0 && td >= 110000 && td <= 122000 &&
    /F-5 Pump-down stalled at [\d.]+ mbar: not 10 % lower in 120 s, pump valve open/.test(evText(d)),
    d.faults() + ' at ' + td + '\n' + tail(evText(d)));
  // The pump stopped, nothing coming back: the reading stops falling, F-5 too.
  const w = purgedBoard();
  w.stop();
  w.set(RIG.P1, 1000).run(1000);
  w.start(MODE.HIGH);
  w.until(() => w.reading(0) < 50000, 60000, 100);
  w.set(RIG.PUMP, 0);
  const tw = w.until(() => w.faults() !== '', 180000, 500);
  check('High temp pump-down, pump stopped, no air back: F-5 stalled', w.faults() === 'F-5' && w.mode() === MODE.IDLE &&
    tw >= 110000 && tw <= 125000, w.faults() + ' at ' + tw + '\n' + tail(evText(w)));
  // The pump stopped under 10 mb, above the fault level: nothing watches the
  // pump-down there, no F-5 (there is no time limit on a pump-down).
  const u = purgedBoard();
  u.stop();
  u.set(RIG.P1, 1000).run(1000);
  u.start(MODE.HIGH);
  u.until(() => u.reading(0) < 5000, 60000, 100);
  u.set(RIG.PUMP, 0).run(300000);
  check('High temp pump-down, pump stopped under 10 mb: no F-5', u.faults() === '' && u.mode() === MODE.HIGH &&
    u.step() === 'High temp pump', u.faults() + ' ' + u.step() + ' ' + u.reading(0));
  // The pumping down level 50 mb: the pump-down is watched above it only;
  // under it nothing until the pumped down level.
  const fl = purgedBoard();
  fl.stop();
  fl.run(3000);
  check('Pumping down alarm level 50 mb set', fl.save(CFG.CK_STALL_LVL, 50000), fl.why());
  fl.set(RIG.P1, 1000).run(1000);
  fl.start(MODE.HIGH);
  fl.until(() => fl.reading(0) < 30000, 60000, 100);
  fl.set(RIG.PUMP, 0).run(300000);
  check('High temp pump-down, pumping down level 50 mb, pump stopped at 30 mb: no F-5', fl.faults() === '' && fl.mode() === MODE.HIGH &&
    fl.step() === 'High temp pump', fl.faults() + ' ' + fl.step() + ' ' + fl.reading(0));
  // The pumping down level 1 mb: a pump-down stopped at 5 mb is F-5.
  const fs1 = purgedBoard();
  fs1.stop();
  fs1.run(3000);
  check('Pumping down alarm level 1 mb set', fs1.save(CFG.CK_STALL_LVL, 1000), fs1.why());
  fs1.set(RIG.P1, 1000).run(1000);
  fs1.start(MODE.HIGH);
  fs1.until(() => fs1.reading(0) < 5000, 60000, 100);
  fs1.set(RIG.PUMP, 0);
  fs1.until(() => fs1.faults() !== '', 300000, 500);
  check('High temp pump-down, pumping down level 1 mb, pump stopped at 5 mb: F-5', fs1.faults() === 'F-5' && fs1.mode() === MODE.IDLE,
    fs1.faults() + ' ' + fs1.reading(0) + '\n' + tail(evText(fs1)));
  // Pump to above the pumped down level (Manual, the pump valve opened by
  // hand): the vacuum counts as lost above Pump to. A leak the pump holds
  // between the two is no fault; the pump vented is.
  const pt = board();
  check('Pump to 5 mb set, above the pumped down level', pt.save(CFG.PUMP_TO, 5000) && pt.setting(CFG.CK_VAC_LVL) === 1000, pt.why());
  pt.set(RIG.LEAK, 1);
  pt.manualPump(true);
  pt.until(() => pt.reading(0) <= pt.setting(CFG.PUMP_TO), 120000, 1000);
  pt.run(180000);
  check('Manual, Pump to above the pumped down level, held between the two: no F-5', pt.faults() === '' && pt.mode() === MODE.MANUAL &&
    pt.reading(0) > pt.setting(CFG.CK_VAC_LVL) && pt.reading(0) <= pt.setting(CFG.PUMP_TO),
    pt.faults() + ' ' + pt.step() + ' ' + pt.reading(0));
  pt.set(RIG.PUMP, 0).set(RIG.PUMP_LEAK, 20);
  const tp = pt.until(() => pt.faults() !== '', 180000, 500);
  check('Manual, Pump to above the pumped down level, pump vented: F-5 vacuum lost', pt.faults() === 'F-5' && pt.mode() === MODE.IDLE &&
    /F-5 Vacuum lost: [\d.]+ mbar for 60 s with the pump valve open/.test(evText(pt)), pt.faults() + ' at ' + tp + '\n' + tail(evText(pt)));
  // The alarm times as set: the vacuum alarm time 20 s, the pump-down alarm
  // time 60 s.
  const at = purgedBoard();
  at.stop();
  at.run(3000);
  check('Alarm times set: vacuum 20 s, pump-down 60 s', at.save(CFG.CK_VAC, 20) && at.save(CFG.CK_STALL, 60), at.why());
  at.start(MODE.HIGH);
  highArmed(at, 120000);
  at.set(RIG.PUMP, 0).set(RIG.PUMP_LEAK, 20);
  const ta = at.until(() => at.faults() !== '', 120000, 500);
  check('High temp, pump vented: F-5 in the vacuum alarm time', at.faults() === 'F-5' && ta >= 20000 && ta <= 24000 &&
    /F-5 Vacuum lost: [\d.]+ mbar for 20 s with the pump valve open/.test(evText(at)), at.faults() + ' at ' + ta + '\n' + tail(evText(at)));
  at.set(RIG.PUMP, 1).set(RIG.PUMP_LEAK, 0).run(10000);
  at.cmd('ALARM RESET');
  at.set(RIG.P1, 1000).run(1000);
  at.start(MODE.HIGH);
  at.until(() => at.reading(0) < 50000, 60000, 100);
  at.set(RIG.PUMP, 0);
  const tb = at.until(() => at.faults() !== '', 180000, 500);
  check('High temp pump-down, pump stopped: F-5 stalled in the pump-down alarm time', at.faults() === 'F-5' && tb >= 50000 && tb <= 65000 &&
    /F-5 Pump-down stalled at [\d.]+ mbar: not 10 % lower in 60 s, pump valve open/.test(evText(at)),
    at.faults() + ' at ' + tb + '\n' + tail(evText(at)));
  // Purge: the pump stopped part way down a pump-down (50 mb), and with the
  // pump stopped during a fill, at the next pump-down: F-5 stalled.
  for (const [at, what] of [[50000, 'part way down'], [null, 'during the fill']]) {
    const g = board();
    g.start(MODE.PURGE);
    if (at) g.until(() => g.reading(0) < at, 120000, 100);
    else g.until(() => g.step() === 'Purge 1/3 fill', 120000, 100);
    g.set(RIG.PUMP, 0);
    const tg = g.until(() => g.faults() !== '', 600000, 500);
    check('Purge, pump stopped ' + what + ': F-5 stalled, Idle, both valves off', g.faults() === 'F-5' && g.mode() === MODE.IDLE &&
      !g.get(RIG.PILOT) && g.get(RIG.HE_CMD) === 0 && /F-5 Pump-down stalled at /.test(evText(g)),
      g.faults() + ' at ' + tg + ' ' + g.step() + '\n' + tail(evText(g)));
  }
  // Every normal pump-down: Purge's three from 1000 mb and its final one,
  // Low temp's from above its band, High temp's from 1000 mb, with PT-3
  // lagging the space: no F-5, and High temp pumps on 10 min.
  const n = board({ rig: { [RIG.PT1_LAG]: 2 } });
  n.start(MODE.PURGE);
  const done = purgeDone(n);
  n.until(() => n.step() === 'Low temp hold', 900000, 1000);
  n.stop(); n.run(2000);
  n.set(RIG.P1, 500).run(3000);
  n.start(MODE.LOW);
  const lowPumped = n.until(() => n.step() === 'Low temp settle', 300000, 500);
  n.until(() => n.step() === 'Low temp hold', 900000, 1000);
  n.stop(); n.run(2000);
  n.set(RIG.P1, 1000).run(3000);
  n.start(MODE.HIGH);
  highArmed(n, 300000);
  n.run(600000);
  check('No F-5 in normal pump-downs: Purge (3 cycles), Low temp from 500 mb, High temp from 1000 mb and 10 min on',
    done >= 0 && lowPumped >= 0 && n.faults() === '' && n.mode() === MODE.HIGH && !/F-5/.test(evText(n)),
    [done, lowPumped, n.faults(), n.step()].join(' ') + '\n' + tail(evText(n)));
  // A gauge plug pulled for 0.3 s in High temp: no F-5 (and no F-2).
  n.set(RIG.PT1_FAIL, 1).run(300).set(RIG.PT1_FAIL, 0).run(40000);
  check('High temp, PT-3 out for 0.3 s: no fault', n.faults() === '' && n.mode() === MODE.HIGH, n.faults());
  // Manual: the pump valve opened by hand, Pump to reached, the pump vented: F-5 too.
  const m = board();
  m.manualPump(true);
  m.until(() => m.reading(0) <= m.setting(CFG.PUMP_TO), 300000, 1000);
  m.run(1000);
  m.set(RIG.PUMP, 0).set(RIG.PUMP_LEAK, 20);
  m.until(() => m.faults() !== '', 120000, 500);
  check('Manual, pump valve open, pump vented: F-5, Idle', m.faults() === 'F-5' && m.mode() === MODE.IDLE && !m.get(RIG.PILOT),
    m.faults() + ' ' + m.mode());
}

{ // Sample change: the pump valve shut, then the helium valve at its one
  // opening until the mode ends, whatever the pressure.
  const s = purgedBoard();
  s.stop();
  check('Sample change starts and clears Purged', s.start(MODE.SAMPLE) === 0 && !s.purged(), s.why());
  let pilot = 0, early = 0;
  for (let t = 0; t < 30000 && s.step() !== 'Sample change flow'; t += 50) {
    s.run(50);
    pilot |= s.get(RIG.PILOT);
    if (s.get(RIG.HE_CMD) && s.step() !== 'Sample change flow') early++;
  }
  s.run(1000);
  check('Sample change: the pump valve shut, then the helium valve at the opening', s.step() === 'Sample change flow' &&
    s.get(RIG.HE_CMD) === s.setting(CFG.SC_OPEN) / 10 && s.setting(CFG.SC_OPEN) === 500 && !pilot && !early &&
    /STEP Sample change flow: helium valve 50\.0 %/.test(evText(s)), s.step() + ' ' + s.get(RIG.HE_CMD) + '\n' + tail(evText(s)));
  s.x.sim_textfit_all(1);
  const home = s.cstr(s.x.sim_textfit());
  s.x.sim_textfit_all(0);
  check('Sample change: Home says the step and its opening', home.includes('"Sample change flow, helium 50 %"'), home);
  s.set(RIG.VENT, 1).run(120000);
  check('Sample change with the stick out keeps the space just above the room', s.get(RIG.HE_CMD) === 50 && s.get(RIG.P1) > 1013,
    s.get(RIG.P1).toFixed(1));
  s.set(RIG.VENT, 0).run(600000);
  check('Sample change with the space sealed: the flow goes on, no fault', s.get(RIG.HE_CMD) === 50 && s.mode() === MODE.SAMPLE &&
    s.faults() === '' && s.get(RIG.P1) > 1100, s.get(RIG.HE_CMD) + ' ' + s.get(RIG.P1).toFixed(1) + ' ' + s.faults());
  check('Sample change: a new opening in use at once', s.save(CFG.SC_OPEN, 205) && s.get(RIG.HE_CMD) === 20.5, s.get(RIG.HE_CMD) + ' ' + s.why());
  s.stop();
  check('Sample change ends at STOP: helium off', s.get(RIG.HE_CMD) === 0 && s.mode() === MODE.IDLE, String(s.get(RIG.HE_CMD)));
}

{ // Faults: each one stops the mode, both valves off, Idle; Reset fault as the operation manual says.
  // F-4: the pump valve does not reach open.
  const a = board({ rig: { [RIG.STUCK]: 1 } });
  a.start(MODE.PURGE); a.run(7000);
  check('F-4 valve does not move', a.faults() === 'F-4' && a.mode() === MODE.IDLE && !a.get(RIG.PILOT), a.faults() + '\n' + tail(evText(a)));
  check('F-4 can always be reset', a.cmd('ALARM RESET') === '' && a.faults() === '', a.out + a.faults());
  // F-3: the helium supply switch opens while a mode runs.
  const b = board();
  b.start(MODE.PURGE); b.run(3000); b.set(RIG.SUPPLY_OK, 0).run(1500);
  check('F-3 waits 2 s', b.faults() === '' && b.mode() === MODE.PURGE, b.faults());
  b.run(1000);
  check('F-3 helium supply lost', b.faults() === 'F-3' && b.mode() === MODE.IDLE, b.faults());
  check('F-3 not reset while open: 210', /^ERR 210 Not reset, cause still present: F-3/.test(b.cmd('ALARM RESET')), b.out);
  b.set(RIG.SUPPLY_OK, 1).run(500);
  check('F-3 reset once closed', b.cmd('ALARM RESET') === '' && b.faults() === '', b.out);
  // F-5: the pump line rises with the pump valve shut.
  const c = purgedBoard();
  c.set(RIG.PUMP, 0).set(RIG.P2, 5).run(31000);
  check('F-5 pump not ready', c.faults() === 'F-5' && c.mode() === MODE.IDLE, c.faults());
  // The pump line between the ready level and the fault level with the pump
  // valve shut: no F-5 while the mode runs; an F-5 is reset there, and the
  // next start waits for the ready level.
  const cb = purgedBoard();
  cb.set(RIG.PUMP, 0).set(RIG.P2, 0.5).run(120000);
  check('Pump line between the ready level and the fault level, the pump valve shut: no F-5', cb.faults() === '' &&
    cb.mode() === MODE.LOW && cb.reading(1) > cb.setting(CFG.CK_READY) && cb.reading(1) <= cb.setting(CFG.CK_FAULT),
    cb.faults() + ' ' + cb.reading(1));
  cb.set(RIG.P2, 5).run(31000);
  check('Pump line above the fault level: F-5', cb.faults() === 'F-5' && cb.mode() === MODE.IDLE, cb.faults());
  cb.set(RIG.P2, 0.5).run(2000);
  check('F-5 reset with the pump line at or below the fault level', cb.cmd('ALARM RESET') === '' && cb.faults() === '', cb.out + cb.faults());
  check('A start with the pump line above the ready level: 223', cb.start(MODE.LOW) === 223 && cb.why() === 'Pump not ready',
    cb.why());
  // Purge cannot fill to its level (the supply below it): the fill goes on, no fault.
  const d = board();
  d.set(RIG.SUPPLY, 800);
  d.start(MODE.PURGE);
  d.until(() => d.step() === 'Purge 1/3 fill', 200000, 1000);
  d.run(20 * 60000);
  check('Purge fill below the supply: still filling after 20 min, no fault', d.faults() === '' && d.mode() === MODE.PURGE &&
    d.step() === 'Purge 1/3 fill' && d.get(RIG.HE_CMD) > 0, d.faults() + ' ' + d.step() + '\n' + tail(evText(d)));
  // A sample space above 1100 mb is the relief valve's: no fault, the helium valve not refused.
  const e = purgedBoard();
  e.set(RIG.P1, 1200).run(1000);
  check('1200 mb in Low temp: no fault', e.faults() === '' && e.mode() === MODE.LOW, e.faults());
  const f = board();
  f.set(RIG.P1, 1200).run(1000);
  check('1200 mb in Idle: helium valve not refused', f.faults() === '' && f.manualHelium(500), f.faults() + ' ' + f.why());
  f.manualEnd();
  // F-1: a Click stops answering, in any mode; the outputs off.
  const g = board();
  g.start(MODE.PURGE); g.run(3000); g.set(RIG.DIO_DEAD, 1).run(1000);
  check('F-1 DIGI I/O not answering', g.faults() === 'F-1' && g.mode() === MODE.IDLE && !g.get(RIG.PILOT), g.faults());
  const h = board();
  h.set(RIG.AIO_RESTART, 1).run(1000);
  check('F-1 AD-SWIO restarted by itself', h.faults() === 'F-1' && /Analog I\/O board/.test(h.cmd('ALARM?')), h.out);
  check('DIGI I/O not answering: reeds and supply not shown', g.cmd('VALVES?;HELIUM?') === 'VALVES PUMP NONE HELIUM 0.0 %;HELIUM NONE\r\n', g.out);
  // The AD-SWIO's ADC stops converting (its readings would stay as they are).
  const n = board();
  n.start(MODE.PURGE); n.run(3000); n.set(RIG.ADC_STOP, 1).run(1500);
  check('F-1 AD-SWIO ADC stopped converting', n.faults() === 'F-1' && n.mode() === MODE.IDLE && n.get(RIG.HE_CMD) === 0 &&
    /ADC stopped converting/.test(evText(n)), n.faults() + '\n' + tail(evText(n)));
  n.run(3000);
  check('AD-SWIO set up again after its ADC stopped', n.get(RIG.ADC_STOP) === 0 && /Analog I\/O board .* answering again/.test(evText(n)), tail(evText(n)));
  const k = board();
  k.set(RIG.DIO_FAULT, 4).run(1000);
  check('F-1 24 V field supply', k.faults() === 'F-1' && /24 V/.test(k.cmd('ALARM?')), k.out);
  // F-2: a gauge signal out of range.
  const m = board();
  m.set(RIG.PT2_FAIL, 2).run(2000);
  check('F-2 PT-1 signal lost', m.faults() === 'F-2' && m.cmd('PRESSURE?') === 'PRESSURE 1.00E+03 NONE mbar\r\n', m.faults() + ' ' + m.out);
  shot(m, 'home-fault');
}

{ // Manual (the Valves page, through the hooks): the interlock refuses both open.
  const s = board();
  check('Manual pump open', s.manualPump(true) && s.mode() === MODE.MANUAL, s.why());
  s.run(2000);
  check('Manual helium refused with the pump valve open', !s.manualHelium(300) && s.why() === 'Shut the pump valve first', s.why());
  s.manualPump(false); s.run(100);
  check('Manual helium refused in the dead time', !s.manualHelium(300) && /Wait for the pump valve to shut|Pump valve not shown shut/.test(s.why()), s.why());
  s.run(2000);
  check('Manual helium after the valve shut', s.manualHelium(300) && s.get(RIG.HE_CMD) === 30, s.why());
  check('Manual pump refused with helium on', !s.manualPump(true) && s.why() === 'Shut the helium valve first', s.why());
  s.manualEnd();
  check('Manual end: Idle, both off', s.mode() === MODE.IDLE && s.get(RIG.HE_CMD) === 0 && !s.get(RIG.PILOT));
}

{ // Settings: save, keep over a power cycle, factory reset in Idle only.
  const s = board();
  check('save a setting', s.save(CFG.LT_BAND, 800) && s.setting(CFG.LT_BAND) === 800, s.why());
  check('Sample change opening over 100 % refused', !s.save(CFG.SC_OPEN, 1001) && s.setting(CFG.SC_OPEN) === 500, s.why());
  check('pulse 0 refused', !s.save(CFG.LT_PULSE, 0) && s.setting(CFG.LT_PULSE) === 4, s.why());
  check('Low temp settle 0.9 s refused, 1 s and 3600 s taken, over 3600 s refused', !s.save(CFG.LT_SETTLE, 9) &&
        s.save(CFG.LT_SETTLE, 10) && s.setting(CFG.LT_SETTLE) === 10 && s.save(CFG.LT_SETTLE, 36000) &&
        !s.save(CFG.LT_SETTLE, 36001) && s.setting(CFG.LT_SETTLE) === 36000, s.why());
  check('Purge settle 0 refused, 1 s and 3600 s taken, over 3600 s refused', !s.save(CFG.PU_SETTLE, 0) &&
        s.save(CFG.PU_SETTLE, 3600) && !s.save(CFG.PU_SETTLE, 3601) && s.save(CFG.PU_SETTLE, 1) &&
        s.setting(CFG.PU_SETTLE) === 1, s.why());
  const t = load().boot(s.flash()).run(2000);
  check('settings kept over a power cycle', t.setting(CFG.LT_BAND) === 800 && /CFG Settings saved .* loaded/.test(evText(t)),
    t.setting(CFG.LT_BAND) + '\n' + tail(evText(t)));
  t.start(MODE.PURGE);
  check('factory reset refused while running', !t.factory() && t.why() === 'Go to Idle first', t.why());
  t.stop();
  check('factory reset in Idle', t.factory() && t.setting(CFG.LT_BAND) === 100, t.why());
}

{ // A version 1 settings record (fixtures/cfg-v1.b64: saved with LT_BAND 800,
  // PU_CYCLES 2, the cap 70 %, Purged set) loads through the converter.
  const v1 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v1.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v1, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { LT_BAND: 0, LT_BAND_MIN: 800, PU_CYCLES: 2, PUMP_TO: 20, LT_FILL_OPEN: 700, LT_PULSE: 4, LT_SETTLE: 50,
    PU_SETTLE: 5, LT_SP: 10000, SC_OPEN: 500, CK_READY: 100, CK_FAULT: 1000, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 1000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('version 1 record converted, its Purged not taken', got(s).length === 0 && !s.purged(), got(s).join(', ') + ' purged ' + s.purged());
  check('version 1 record: its event', /CFG Settings saved .* loaded/.test(evText(s)) &&
    /CFG Version 1 record: Low temp opening from the cap; pulse, settle times at factory/.test(evText(s)), tail(evText(s)));
  check('version 1 record: saved as version 8', s.save(CFG.LT_BAND, 700) && new DataView(s.flash().buffer).getUint32(0x7EB004, true) === 8,
    s.why());
  const t = load().boot(s.flash(), { remote: false }).run(2000);
  want.LT_BAND = 700;
  check('version 8 record over a power cycle', got(t).length === 0 && !t.purged() && !/Version 1 record/.test(evText(t)),
    got(t).join(', ') + '\n' + tail(evText(t)));
  const bg = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[44 * 480 + 5];
  check('version 1 record: light colours', bg === ((0xDC >> 3) << 11 | (0xE3 >> 2) << 5 | (0xEA >> 3)), bg.toString(16));
}

{ // A version 2 settings record (fixtures/cfg-v2.b64: every setting off its
  // factory value, Purged set) loads through the converter; the settings
  // version 3 does not have are dropped, High temp's pump-down target with
  // them (Pump to is version 2's Purge pump to).
  const v2 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v2.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v2, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { PUMP_TO: 30, PU_CYCLES: 4, PU_FILL_TO: 800000, PU_FILL_OPEN: 900, PU_SETTLE: 15,
    LT_SP: 12000, LT_BAND: 0, LT_BAND_MIN: 700, LT_FILL_OPEN: 300, LT_PULSE: 8, LT_SETTLE: 900, SC_OPEN: 400,
    CK_READY: 150, CK_FAULT: 1000, CK_SETTLE: 40, CK_WAIT: 6, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 1000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('version 2 record converted, its Purged not taken', got(s).length === 0 && !s.purged() && /CFG Settings saved .* loaded/.test(evText(s)) &&
    !/Saved record not used|Version 1 record/.test(evText(s)), got(s).join(', ') + '\n' + tail(evText(s)));
  check('version 2 record: saved as version 8', s.save(CFG.LT_BAND, 600), s.why());
  const t = load().boot(s.flash(), { remote: false }).run(2000);
  want.LT_BAND = 600;
  check('version 8 record from version 2 over a power cycle', got(t).length === 0 && !t.purged(), got(t).join(', '));
  // The same record with Purge settle and Low temp band at their version 2
  // factory values (10 s, 0.5 mb): they take this version's.
  const r = Buffer.from(v2), dv = new DataView(r.buffer, r.byteOffset, r.length);
  dv.setInt32(16 + 22 * 4, 10, true);
  dv.setInt32(16 + 10 * 4, 500, true);
  let c = 0xFFFFFFFF;
  for (let i = 0; i < r.length - 4; i++) { c ^= r[i]; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; }
  dv.setUint32(r.length - 4, (c ^ 0xFFFFFFFF) >>> 0, true);
  flash.set(r, 0x7EA000);
  const u = load().boot(flash, { remote: false }).run(2000);
  check('version 2 record: factory settle and band take the new factory', u.setting(CFG.PU_SETTLE) === 5 &&
    u.setting(CFG.LT_BAND) === 100 && u.setting(CFG.LT_BAND_MIN) === 5000 && u.setting(CFG.PUMP_TO) === 30,
    u.setting(CFG.PU_SETTLE) + ' ' + u.setting(CFG.LT_BAND) + '\n' + tail(evText(u)));
}

{ // A version 3 settings record (fixtures/cfg-v3.b64: every setting off its
  // factory value, Low temp band 2 mbar at setpoint 12 mbar) loads through
  // the converter: the band in mbar becomes the band minimum, the percent
  // 0, the settings after it one slot on. At its factory 5 mbar it takes
  // the factory band and minimum.
  const v3 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v3.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v3, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { PUMP_TO: 30, PU_CYCLES: 4, PU_FILL_TO: 800000, PU_FILL_OPEN: 900, PU_SETTLE: 15, LT_SP: 12000, LT_BAND: 0,
    LT_BAND_MIN: 2000, LT_FILL_OPEN: 300, LT_PULSE: 8, LT_SETTLE: 900, SC_OPEN: 400,
    CK_READY: 150, CK_FAULT: 1000, CK_SETTLE: 40, CK_WAIT: 6, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 1000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('version 3 record converted', got(s).length === 0 && /CFG Settings saved .* loaded/.test(evText(s)) &&
    !/Saved record not used/.test(evText(s)), got(s).join(', ') + '\n' + tail(evText(s)));
  const r = Buffer.from(v3), dv = new DataView(r.buffer, r.byteOffset, r.length);
  dv.setInt32(16 + 6 * 4, 5000, true);
  let c = 0xFFFFFFFF;
  for (let i = 0; i < r.length - 4; i++) { c ^= r[i]; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; }
  dv.setUint32(r.length - 4, (c ^ 0xFFFFFFFF) >>> 0, true);
  flash.set(r, 0x7EA000);
  const u = load().boot(flash, { remote: false }).run(2000);
  check('version 3 record: the factory band takes the new factory', u.setting(CFG.LT_BAND) === 100 &&
    u.setting(CFG.LT_BAND_MIN) === 5000 && u.setting(CFG.CK_WAIT) === 6, [u.setting(CFG.LT_BAND), u.setting(CFG.LT_BAND_MIN)].join(' '));
}

{ // A version 4 settings record (fixtures/cfg-v4.b64: every setting off its
  // factory value, Low temp settle 7 s) loads through the converter: Low
  // temp settle in whole seconds becomes 0.1 s, the rest as saved.
  const v4 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v4.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v4, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { PUMP_TO: 30, PU_CYCLES: 4, PU_FILL_TO: 800000, PU_FILL_OPEN: 900, PU_SETTLE: 15, LT_SP: 12000, LT_BAND: 150,
    LT_BAND_MIN: 2000, LT_FILL_OPEN: 300, LT_PULSE: 8, LT_SETTLE: 70, SC_OPEN: 400,
    CK_READY: 150, CK_FAULT: 1000, CK_SETTLE: 40, CK_WAIT: 6, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 1000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('version 4 record converted: Low temp settle 7 s as 70 (0.1 s)', got(s).length === 0 && /CFG Settings saved .* loaded/.test(evText(s)) &&
    !/Saved record not used/.test(evText(s)), got(s).join(', ') + '\n' + tail(evText(s)));
  check('version 4 record: saved as version 8', s.save(CFG.LT_BAND, 120) && new DataView(s.flash().buffer).getUint32(0x7EB004, true) === 8,
    s.why());
  const t = load().boot(s.flash(), { remote: false }).run(2000);
  want.LT_BAND = 120;
  check('version 8 record from version 4 over a power cycle', got(t).length === 0, got(t).join(', '));
}

{ // A version 5 settings record (fixtures/cfg-v5.b64: every setting off its
  // factory value, Sample change fill to 990 mb, hold opening 40 %, shut
  // above 1040 mb, Low temp settle 7.5 s) loads through the converter: the
  // hold opening becomes the opening, fill to and shut above are dropped,
  // the rest as saved.
  const v5 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v5.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v5, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { PUMP_TO: 30, PU_CYCLES: 4, PU_FILL_TO: 800000, PU_FILL_OPEN: 900, PU_SETTLE: 15, LT_SP: 12000, LT_BAND: 150,
    LT_BAND_MIN: 2000, LT_FILL_OPEN: 300, LT_PULSE: 8, LT_SETTLE: 75, SC_OPEN: 400, CK_READY: 150, CK_FAULT: 1000, CK_SETTLE: 40, CK_WAIT: 6, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 1000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('version 5 record converted: the hold opening is the opening', got(s).length === 0 && /CFG Settings saved .* loaded/.test(evText(s)) &&
    /CFG Version 5 record: Sample change opening from its hold opening/.test(evText(s)) && !/Saved record not used/.test(evText(s)),
    got(s).join(', ') + '\n' + tail(evText(s)));
  check('version 5 record: saved as version 8, the slots past its settings 0', s.save(CFG.LT_BAND, 120) &&
    new DataView(s.flash().buffer).getUint32(0x7EB004, true) === 8 &&
    [20, 21].every(k => new DataView(s.flash().buffer).getInt32(0x7EB010 + k * 4, true) === 0), s.why());
  const t = load().boot(s.flash(), { remote: false }).run(2000);
  want.LT_BAND = 120;
  check('version 8 record from version 5 over a power cycle', got(t).length === 0 && !/Version 5 record/.test(evText(t)),
    got(t).join(', ') + '\n' + tail(evText(t)));
}

{ // A version 6 record holding settles under 1 s (fixtures/cfg-v6.b64: every
  // setting off its factory value, Purge settle 0 s, Low temp settle 0.5 s)
  // loads through the converter with 1 s for both, the fault level at its
  // factory 1 mb, the rest as saved, and says so.
  const v6 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v6.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v6, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { PUMP_TO: 30, PU_CYCLES: 4, PU_FILL_TO: 800000, PU_FILL_OPEN: 900, PU_SETTLE: 1, LT_SP: 12000, LT_BAND: 150,
    LT_BAND_MIN: 2000, LT_FILL_OPEN: 300, LT_PULSE: 8, LT_SETTLE: 10, SC_OPEN: 400, CK_READY: 150, CK_FAULT: 1000, CK_SETTLE: 40, CK_WAIT: 6, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 1000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('settles under 1 s in a saved record: 1 s in use, the rest as saved', got(s).length === 0 &&
    /CFG Settings saved .* loaded/.test(evText(s)) && /CFG Settle under 1 s in the saved settings: 1 s in use/.test(evText(s)) &&
    !/Saved record not used/.test(evText(s)), got(s).join(', ') + '\n' + tail(evText(s)));
  check('version 6 record: the fault level at factory, said once', /CFG Version 6 record: Fault level 1\.00 mbar/.test(evText(s)) &&
    !/Sample change opening from its hold opening/.test(evText(s)), tail(evText(s)));
  check('settles under 1 s in a saved record: a save keeps 1 s', s.save(CFG.LT_BAND, 120) &&
    new DataView(s.flash().buffer).getUint32(0x7EB004, true) === 8 &&
    !/Settle under 1 s|Version 6 record/.test(evText(load().boot(s.flash(), { remote: false }).run(2000))), s.why());
  // A ready level above the factory fault level: the fault level takes it.
  const r = Buffer.from(v6), dv = new DataView(r.buffer, r.byteOffset, r.length);
  dv.setInt32(16 + 12 * 4, 5000, true);
  let c = 0xFFFFFFFF;
  for (let i = 0; i < r.length - 4; i++) { c ^= r[i]; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; }
  dv.setUint32(r.length - 4, (c ^ 0xFFFFFFFF) >>> 0, true);
  flash.set(r, 0x7EA000);
  const u = load().boot(flash, { remote: false }).run(2000);
  check('version 6 record, ready level 5 mb: the fault level 5 mb, the pumped down level from it',
    u.setting(CFG.CK_READY) === 5000 && u.setting(CFG.CK_FAULT) === 5000 && u.setting(CFG.CK_VAC_LVL) === 5000 &&
    u.setting(CFG.CK_STALL_LVL) === 10000,
    [CFG.CK_READY, CFG.CK_FAULT, CFG.CK_VAC_LVL, CFG.CK_STALL_LVL].map(k => u.setting(k)).join(' '));
}

{ // A version 7 record (fixtures/cfg-v7.b64: every setting off its factory
  // value, the fault level 2 mb) loads through the converter: its one fault
  // level becomes the pump line and pumped down levels, the pumping down
  // level 10 mb (the fault level if higher), the rest as saved, and says so.
  const v7 = Buffer.from(fs.readFileSync(path.join(__dirname, 'fixtures/cfg-v7.b64'), 'utf8'), 'base64');
  const flash = new Uint8Array(8 * 1024 * 1024).fill(0xff);
  flash.set(v7, 0x7EA000);
  const s = load().boot(flash, { remote: false }).run(2000);
  const want = { PUMP_TO: 30, PU_CYCLES: 4, PU_FILL_TO: 800000, PU_FILL_OPEN: 900, PU_SETTLE: 15, LT_SP: 12000, LT_BAND: 150,
    LT_BAND_MIN: 2000, LT_FILL_OPEN: 300, LT_PULSE: 8, LT_SETTLE: 75, SC_OPEN: 400, CK_READY: 150, CK_FAULT: 2000, CK_SETTLE: 40,
    CK_WAIT: 6, CK_VAC: 60, CK_STALL: 120, CK_VAC_LVL: 2000, CK_STALL_LVL: 10000 };
  const got = s2 => Object.keys(want).filter(k => s2.setting(CFG[k]) !== want[k]).map(k => k + ' ' + s2.setting(CFG[k]));
  check('version 7 record converted: alarm levels from the fault level', got(s).length === 0 &&
    /CFG Settings saved .* loaded/.test(evText(s)) && !/Saved record not used|Version 7 record: Fault level/.test(evText(s)) &&
    /CFG Version 7 record: pumped down level 2\.00 mbar, pumping down 10\.0 mbar/.test(evText(s)),
    got(s).join(', ') + '\n' + tail(evText(s)));
  check('version 7 record: saved as version 8', s.save(CFG.LT_BAND, 120) &&
    new DataView(s.flash().buffer).getUint32(0x7EB004, true) === 8, s.why());
  const t = load().boot(s.flash(), { remote: false }).run(2000);
  want.LT_BAND = 120;
  check('version 8 record from version 7 over a power cycle', got(t).length === 0 && !/Version 7 record/.test(evText(t)),
    got(t).join(', ') + '\n' + tail(evText(t)));
  // The fault level 50 mb: the pumping down level 50 mb too.
  const r = Buffer.from(v7), dv = new DataView(r.buffer, r.byteOffset, r.length);
  dv.setInt32(16 + 13 * 4, 50000, true);
  let c = 0xFFFFFFFF;
  for (let i = 0; i < r.length - 4; i++) { c ^= r[i]; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; }
  dv.setUint32(r.length - 4, (c ^ 0xFFFFFFFF) >>> 0, true);
  flash.set(r, 0x7EA000);
  const u = load().boot(flash, { remote: false }).run(2000);
  check('version 7 record, fault level 50 mb: every alarm level 50 mb', [CFG.CK_FAULT, CFG.CK_VAC_LVL, CFG.CK_STALL_LVL].every(k => u.setting(k) === 50000),
    [CFG.CK_FAULT, CFG.CK_VAC_LVL, CFG.CK_STALL_LVL].map(k => u.setting(k)).join(' '));
}

// Screen places (480 x 272): the Home column, the Mode page's tiles, the Menu tiles, the keypad.
const HOME = [22, 20], MODE_BTN = [415, 72], MENU = [415, 184], STOP = [415, 240];
const MODE_TILE = { Sample: [81, 128], Purge: [240, 128], Low: [399, 86], High: [399, 170] };
const TILE = { Trend: [84, 72], Events: [240, 72], 'Mode settings': [396, 72], 'Pump settings': [84, 128], 'Valves control': [240, 128],
  Gauges: [396, 128], System: [84, 184], Diagnostics: [240, 184] };
const KEY = { 0: [237, 183], 1: [45, 235], 2: [109, 235], 3: [173, 235], 4: [45, 183], 5: [109, 183], 6: [173, 183],
  7: [45, 131], 8: [109, 131], 9: [173, 131], '.': [237, 235], set: [309, 209] };
function type(s, text) { for (const k of text + '') s.tap(...KEY[k], 200); s.tap(...KEY.set, 600); }
function open(s, tile) { s.tap(...MENU, 600); s.tap(...TILE[tile], 600); }
// Every label on the screen with its text (textfit.c).
const labels = s => { s.x.sim_textfit_all(1); const t = s.cstr(s.x.sim_textfit()); s.x.sim_textfit_all(0); return t; };
// Home's pump valve and helium valve as shown (their places on the card).
const homeShown = (s, at) => (labels(s).match(new RegExp('Home \\| "([^"]*)" \\| text \\d+x\\d+, box \\d+x\\d+ at ' + at + '\\b')) || [])[1];
const pumpShown = s => homeShown(s, '100,124'), heShown = s => homeShown(s, '101,56');
// A question's right hand (primary) button.
function answer(s) {
  const b = s.clickables().filter(c => c[2] === 150 && c[3] === 48).pop();
  if (b) s.tap(b[0], b[1], 600);
}

{ // The Mode page: a tile starts its mode and goes Home; STOP ends it.
  const s = board();
  s.save(CFG.PU_CYCLES, 1);
  s.tap(...MODE_BTN, 600);
  check('Mode opens the Mode page', s.screen() === 'Mode', s.screen());
  shot(s, 'mode');
  // The tiles in the order of the work, in three columns 142 px wide with
  // 17 px between them: the first two tall, the third column's two one
  // over the other.
  const at = s.clickables().filter(c => c[3] === 160 || (c[2] === 142 && c[3] === 76)).map(c => c.join(' ')).join(', ');
  check('Mode page: Sample change, Purge, then Low temp over High temp, three equal columns',
        at === '80 127 142 160, 239 127 142 160, 398 85 142 76, 398 169 142 76', at);
  const subs = ['Flow, %', '50.0', 'Cycles', 'Purge first'].filter(t => !labels(s).includes('"' + t + '"'));
  check('Mode page: what each tile does, Purge with its cycles', subs.length === 0, 'missing: ' + subs.join(', '));
  s.tap(...MODE_TILE.Purge, 600);
  check('Mode > Purge starts Purge, Home', s.mode() === MODE.PURGE && s.screen() === 'Home', s.mode() + ' ' + s.screen());
  s.run(4000);
  shot(s, 'home-purge');
  s.tap(...STOP, 600);
  check('STOP ends it', s.mode() === MODE.IDLE);
  s.tap(...MENU, 600);
  check('Menu opens', s.screen() === 'Menu', s.screen());
  shot(s, 'menu');
  s.tap(...TILE.System, 600);
  check('System opens', s.screen() === 'System', s.screen());
  shot(s, 'system');
}

// A question's left hand button (Cancel).
function cancel(s) {
  const b = s.clickables().filter(c => c[2] === 150 && c[3] === 48)[0];
  if (b) s.tap(b[0], b[1], 600);
}

{ // Sample change asks first when it clears Purged; not purged, it starts.
  const n = board();
  n.tap(...MODE_BTN, 600);
  n.tap(...MODE_TILE.Sample, 600);
  check('Sample change not purged: no question', n.mode() === MODE.SAMPLE && n.screen() === 'Home', n.mode() + ' ' + n.popupText());
  // A mode running: a tile asks, then changes to its mode in place.
  const c = purgedBoard();
  c.tap(...MODE_BTN, 600);
  check('Mode page, Low temp running', c.screen() === 'Mode', c.screen());
  shot(c, 'mode-running');
  c.tap(...MODE_TILE.Low, 600);   // running
  check('Mode page: the running tile says STOP ends it', c.popupText() === 'Low temp is running. STOP ends it.' && c.mode() === MODE.LOW,
    c.popupText());
  answer(c);
  c.tap(...MODE_TILE.Sample, 600);
  check('Mode page asks to change', /^Change to Sample change\?\nLow temp ends first\. Purge will be\s+cleared\./.test(c.popupText()),
    c.popupText());
  shot(c, 'mode-change-ask');
  cancel(c);
  check('Cancel leaves Low temp running', c.mode() === MODE.LOW && c.purged() && !c.popup(), c.mode() + ' ' + c.popupText());
  c.tap(...MODE_TILE.Sample, 600);
  answer(c);
  const cev = evText(c);
  check('Change: Sample change in place of Low temp, Home, Purged cleared', c.mode() === MODE.SAMPLE && c.screen() === 'Home' &&
    !c.purged() && /MODE Low temp ended: change to Sample change \(screen\)\nMODE Sample change started \(screen\)/.test(cev),
    c.mode() + ' ' + c.screen() + '\n' + tail(cev));
  const s = purgedBoard();
  s.stop();
  // From Idle, purged: the third column's tiles say what they do and start
  // Low temp and High temp.
  s.tap(...MODE_BTN, 600);
  const does = ['Hold 10.0 mb', 'Pump non-stop'].filter(t => !labels(s).includes('"' + t + '"'));
  check('Mode page, purged: what Low temp and High temp do', does.length === 0, 'missing: ' + does.join(', '));
  s.tap(...HOME, 600);
  for (const [tile, m] of [['Low', MODE.LOW], ['High', MODE.HIGH]]) {
    s.tap(...MODE_BTN, 600);
    s.tap(...MODE_TILE[tile], 600);
    check('Mode > ' + tile + ' temp starts it, Home', s.mode() === m && s.screen() === 'Home', s.mode() + ' ' + s.screen() + ' ' + s.popupText());
    s.stop();
    s.run(8000);   // the pump valve shut and the pump line down again
  }
  s.tap(...MODE_BTN, 600);
  s.tap(...MODE_TILE.Sample, 600);
  check('Sample change asks first', /^Start Sample change\?\nPurge will be cleared\./.test(s.popupText()), s.popupText());
  shot(s, 'mode-sample-ask');
  answer(s);
  check('Sample change starts, Purged cleared', s.mode() === MODE.SAMPLE && s.screen() === 'Home' && !s.purged(),
    s.mode() + ' ' + s.screen());
  s.run(5000);
  shot(s, 'home-sample');
}

{ // Mode changes as the Mode page makes them (the hook): the running mode
  // ends in the safe state, the next starts through the dead time.
  // From one output going off to the other coming on, sampled every 10 ms.
  // act: what to do at the start, once the outputs as they are are noted.
  function watchCross(s, ms, act) {
    let both = 0, gap = Infinity, pOff = null, hOff = null;
    let prev = { p: !!s.get(RIG.PILOT), h: s.get(RIG.HE_CMD) > 0 };
    for (let t = 0; t < ms; t += 10) {
      if (t === 0 && act) act(); else { s.x.sim_run(10); s.drain(); }
      const p = !!s.get(RIG.PILOT), h = s.get(RIG.HE_CMD) > 0;
      if (p && h) both++;
      if (prev.p && !p) pOff = t;
      if (prev.h && !h) hOff = t;
      if (!prev.p && p && hOff !== null) gap = Math.min(gap, t - hOff);
      if (!prev.h && h && pOff !== null) gap = Math.min(gap, t - pOff);
      prev = { p, h };
    }
    return { both, gap };
  }
  const h = purgedBoard();
  h.stop();
  h.start(MODE.HIGH);
  highArmed(h, 120000);
  let err = -1;
  let w = watchCross(h, 30000, () => { err = h.change(MODE.PURGE); });
  check('change: High temp to Purge', err === 0 && h.mode() === MODE.PURGE && !h.purged(), h.why());
  check('change: High temp to Purge, never both on, 200 ms or more between', w.both === 0 && w.gap >= 200 && w.gap < Infinity,
    w.both + ' samples, ' + w.gap + ' ms');
  check('change: to the mode running refused', h.change(MODE.PURGE) === 220 && h.why() === 'Already running', h.why());
  check('change: to Low temp while Purge runs refused', h.change(MODE.LOW) === 221 && h.why() === 'Purge first', h.why());
  check('change: to Idle refused', h.change(MODE.IDLE) === 101 && h.mode() === MODE.PURGE, h.why());
  const k = purgedBoard();
  k.stop();
  k.start(MODE.SAMPLE);
  k.until(() => k.step() === 'Sample change flow', 30000, 100);
  k.run(2000);
  check('change: Sample change flow, helium open', k.get(RIG.HE_CMD) > 0, String(k.get(RIG.HE_CMD)));
  w = watchCross(k, 5000, () => { err = k.change(MODE.PURGE); });
  check('change: Sample change to Purge', err === 0 && k.mode() === MODE.PURGE, k.why());
  check('change: Sample change to Purge, helium off 200 ms or more before the pump valve', w.both === 0 && w.gap >= 200 &&
    w.gap < Infinity && k.get(RIG.PILOT) === 1, w.both + ' samples, ' + w.gap + ' ms');
  // Purge pumping from the room: PT-1 reads the sample space through the
  // open pump valve, so the pump-ready check is left out.
  const m = board();
  m.start(MODE.PURGE); m.run(3000);
  check('change: Purge pumping, pump line high', m.reading(1) > m.setting(CFG.CK_READY), String(m.reading(1)));
  check('change: Purge to Sample change while pumping', m.change(MODE.SAMPLE) === 0 && m.mode() === MODE.SAMPLE, m.why());
  const n = board();
  n.manualPump(true);
  check('change: refused in Manual', n.change(MODE.PURGE) === 220 && n.mode() === MODE.MANUAL, n.why());
}

{ // Valves: the first change starts Manual; one valve at a time; leaving
  // with a valve open asks, then shuts both and goes to Idle.
  const s = board();
  open(s, 'Valves control');
  check('Valves opens', s.screen() === 'Valves control', s.screen());
  // The pump valve's open and shut switches as read: "Off / On" shut,
  // "On / Off" open.
  const sw = () => (/"Open \/ shut switch" \|[^\n]*\n[^"]*"([^"]*)"/.exec(labels(s)) || [])[1];
  const shutSw = sw();
  s.tap(64, 184, 600);
  check('Valves Open: Manual, pump valve open', s.mode() === MODE.MANUAL && s.get(RIG.PILOT), s.mode() + ' ' + s.get(RIG.PILOT));
  s.run(2000);
  check('Valves: the pump valve\'s switches, open / shut, "Off / On" shut and "On / Off" open', shutSw === 'Off / On' &&
        sw() === 'On / Off', shutSw + ' ' + sw() + '\n' + labels(s));
  shot(s, 'valves-pump-open');
  s.tap(298, 184, 600);
  check('Valves Set % refused with the pump valve open', s.popupText() === 'Shut the pump valve first', s.popupText());
  answer(s);
  s.tap(181, 184, 600);
  s.run(2000);
  check('Valves Shut', !s.get(RIG.PILOT) && s.mode() === MODE.MANUAL, s.get(RIG.PILOT) + ' ' + s.mode());
  s.tap(298, 184, 600);
  check('Valves Set % opens the keypad', /Helium valve, %/.test(s.popupText()), s.popupText());
  type(s, '25');
  check('Valves helium 25 %', s.get(RIG.HE_CMD) === 25, String(s.get(RIG.HE_CMD)));
  s.run(1000);
  shot(s, 'valves-helium');
  s.tap(...HOME, 600);
  check('Leaving with a valve open asks', /^Leave Valves control\?/.test(s.popupText()), s.popupText());
  shot(s, 'valves-leave');
  answer(s);
  check('Shut and leave: Idle, both off, Home', s.mode() === MODE.IDLE && !s.get(RIG.PILOT) && s.get(RIG.HE_CMD) === 0 &&
    s.screen() === 'Home', s.mode() + ' ' + s.get(RIG.HE_CMD) + ' ' + s.screen());
  open(s, 'Valves control');
  s.tap(64, 184, 600); s.tap(181, 184, 600); s.run(2000);
  s.tap(...HOME, 600);
  check('Leaving with both shut: no question, Idle', s.mode() === MODE.IDLE && s.screen() === 'Home', s.mode() + ' ' + s.screen());
  s.start(MODE.PURGE);
  open(s, 'Valves control');
  s.tap(64, 184, 600);
  check('Valves read only while a mode runs', s.mode() === MODE.PURGE && /Go to Idle first/.test(s.popupText()), s.popupText());
}

{ // Valves control times the pump valve's moves (Pump settings, Switches),
  // as a mode's steps do; Open on a valve already open is not a move.
  const s = board();
  open(s, 'Valves control');
  s.tap(64, 184, 600); s.run(2000);
  s.tap(64, 184, 600); s.run(2000);   // Open again
  s.tap(181, 184, 600); s.run(2000);
  s.tap(...HOME, 600);
  open(s, 'Pump settings');
  s.tap(294, 72, 600);   // Switches tab
  const t = /"(\d+\.\d) \/ (\d+\.\d)"/.exec(labels(s)) || [];
  check('Valves control: the pump valve\'s open and shut timed, about its 0.8 s stroke',
        +t[1] >= 0.5 && +t[1] <= 1.2 && +t[2] >= 0.5 && +t[2] <= 1.2, t[0] + '\n' + labels(s));
}

{ // Valves with no helium supply (PSL-1 open): Open and Set % greyed (the
  // helium works the pump valve too), each refused at the tap; back with
  // the supply.
  const s = board();
  open(s, 'Valves control');
  const fb = (x, y) => new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[y * 480 + x];
  const rgb = (r, g, b) => ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
  const WHITE = rgb(255, 255, 255), DIS = rgb(0xE9, 0xEE, 0xF2);
  const before = [fb(20, 170), fb(254, 170)];
  s.set(RIG.SUPPLY_OK, 0).run(1500);
  const none = [fb(20, 170), fb(254, 170)];
  shot(s, 'valves-no-supply');
  check('Valves, no helium supply: Open and Set % greyed', before.every(c => c === WHITE) && none.every(c => c === DIS),
    before.join(' ') + ' / ' + none.join(' '));
  s.tap(64, 184, 600);
  check('Valves, no helium supply: Open refused', s.mode() === MODE.IDLE && !s.get(RIG.PILOT) &&
    /No helium supply/.test(s.popupText()), s.mode() + ' ' + s.popupText());
  answer(s);
  s.tap(298, 184, 600);
  check('Valves, no helium supply: Set % refused at the tap', s.popupText() === 'No helium supply' && s.mode() === MODE.IDLE,
    s.popupText());
  answer(s);
  s.set(RIG.SUPPLY_OK, 1).run(1500);
  check('Valves, supply back: Open and Set % as before', fb(20, 170) === WHITE && fb(254, 170) === WHITE,
    fb(20, 170) + ' ' + fb(254, 170));
}

{ // Mode settings: two tabs, Purge (with Pump to, which Low temp and High
  // temp use too) and Low temp; a change is in use at once, Save keeps it.
  // Purge's cycles are on the Mode page's Purge tile, Sample change's
  // opening on its Sample change tile, not on the tabs.
  const s = board();
  open(s, 'Mode settings');
  check('Mode settings opens', s.screen() === 'Mode settings', s.screen());
  const tabs = labels(s);
  check('Mode settings: two tabs, Purge first with Pump to', /"Purge"/.test(tabs) && /"Low temp"/.test(tabs) &&
        !/"Sample"|"High temp"/.test(tabs) && /"Pump to, mb"/.test(tabs) && /"Fill to, mb"/.test(tabs) &&
        /"Opening, %"/.test(tabs) && /"Settle, s"/.test(tabs), tabs);
  shot(s, 'modes-purge');
  // Help shows the open tab's text, titled with its mode.
  s.tap(224, 72, 600);   // Low temp tab
  s.tap(415, 72, 600);   // Help
  const lowHelp = s.popupText();
  s.tap(180, 240, 600);  // the greyed strip closes it
  s.tap(140, 72, 600);   // Purge tab
  s.tap(415, 72, 600);
  const purgeHelp = s.popupText();
  s.tap(180, 240, 600);
  check('Mode settings Help follows the tab', /^Low temp/.test(lowHelp) && /^Purge/.test(purgeHelp) && !s.popup(),
        lowHelp + ' | ' + purgeHelp);
  check('Mode settings > Purge: no Cycles', !/"Cycles"/.test(labels(s)) && /"Settle, s"/.test(labels(s)), labels(s));
  s.tap(269, 184, 600);  // Settle
  type(s, '7');
  check('Mode settings Settle 7 in use', s.setting(CFG.PU_SETTLE) === 7, String(s.setting(CFG.PU_SETTLE)));
  shot(s, 'modes-unsaved');
  s.tap(415, 128, 600);  // Save
  check('Mode settings Save', /CFG Settings saved/.test(evText(s)), tail(evText(s)));
  const t = load().boot(s.flash()).run(2000);
  check('Mode settings change kept over a power cycle', t.setting(CFG.PU_SETTLE) === 7, String(t.setting(CFG.PU_SETTLE)));
}

{ // Low temp: the sparkline on Home's strip, the setpoint in Mode settings; the
  // Trend, Diagnostics, Gauges, Pump and Events pages.
  const s = purgedBoard();
  s.run(30000);
  shot(s, 'home-lowtemp');
  s.tap(300, 240, 600);
  check('Home in Low temp: the sparkline opens Trend', s.screen() === 'Trend' && !s.popup(), s.screen() + ' ' + s.popupText());
  s.tap(...HOME, 600);
  open(s, 'Mode settings');
  s.tap(220, 72, 600);   // Low temp tab
  s.tap(93, 128, 600);   // Setpoint
  check('Mode settings > Low temp > Setpoint opens the keypad', /Setpoint, mb/.test(s.popupText()), s.popupText());
  type(s, '5');
  check('Mode settings > Low temp > Setpoint 5 refused with Band min 5', /Band min must be below Setpoint/.test(s.popupText()) &&
        s.setting(CFG.LT_SP) === 10000, s.popupText());
  s.tap(309, 131, 600);   // Cancel
  s.tap(93, 128, 600);
  type(s, '15');
  check('Mode settings > Low temp > Setpoint 15 in use', s.setting(CFG.LT_SP) === 15000, String(s.setting(CFG.LT_SP)));
  shot(s, 'modes-low');
  for (const p of ['Trend', 'Diagnostics', 'Gauges', 'Pump settings', 'Events']) {
    if (s.screen() !== 'Home') s.tap(...HOME, 600);
    open(s, p);
    check(p + ' opens', s.screen() === p, s.screen());
    shot(s, p.toLowerCase());
  }
}

{ // Pump: tabs by the pump valve's state (screen 70,72 Valve shut, 182,72
  // Valve open, 294,72 Switches). Each alarm's card has its level and its
  // time in boxes (screen x 210 and 307, rows y 128 and 184) that open their
  // keypads; the ready level's box spans both (254).
  const s = board();
  check('Pump page: Purge starts', s.start(MODE.PURGE) === 0, s.why());
  s.until(() => /fill/i.test(s.step()), 600000, 1000);
  s.run(3000);
  open(s, 'Pump settings');
  let t = labels(s);
  check('Pump page: Valve shut tab, the pump line alarm watched in a fill', s.screen() === 'Pump settings' &&
        /"Pump line alarm"/.test(t) && /"Watching"/.test(t) && /"Pump line now, mb"/.test(t) && !/F-5 in/.test(t), t);
  shot(s, 'pump-purge');
  s.tap(254, 128, 600);  // Ready at or below
  check('Pump page: Ready level opens its keypad', /^Pump ready level, mb/.test(s.popupText()), s.popupText());
  type(s, '0.2');
  check('Pump page: Ready level 0.2 in use', s.setting(CFG.CK_READY) === 200, String(s.setting(CFG.CK_READY)));
  check('Ready level above the pump line alarm level refused', !s.save(CFG.CK_READY, 5000) &&
        /Pump line alarm under the Ready level/.test(s.why()) && s.setting(CFG.CK_READY) === 200, s.why());
  s.tap(210, 184, 600);  // the pump line alarm's level
  check('Pump page: the pump line alarm level opens its keypad', /^Pump line alarm, mb/.test(s.popupText()), s.popupText());
  type(s, '0.1');
  check('Pump page: the pump line alarm level under the Ready level refused',
        /Pump line alarm under the Ready level/.test(s.popupText()) && s.setting(CFG.CK_FAULT) === 1000, s.popupText());
  s.tap(309, 131, 600);  // Cancel
  s.tap(210, 184, 600);
  type(s, '2');
  check('Pump page: the pump line alarm level 2 in use', s.setting(CFG.CK_FAULT) === 2000, String(s.setting(CFG.CK_FAULT)));
  s.tap(307, 184, 600);  // the pump line alarm's time
  check('Pump page: the pump line alarm time opens its keypad', /^Pump line alarm, s/.test(s.popupText()), s.popupText());
  type(s, '40');
  check('Pump page: the pump line alarm time 40 s in use', s.setting(CFG.CK_SETTLE) === 40, String(s.setting(CFG.CK_SETTLE)));
  shot(s, 'pump-fault-level');
  s.tap(182, 72, 600);   // Valve open tab
  t = labels(s);
  check('Pump page: Valve open tab, the pumping down and pumped down alarms, each level beside its time',
        /"Pumping down alarm"/.test(t) && /"Pumped down alarm"/.test(t) && /"Stalled, s"/.test(t) && /"For, s"/.test(t) &&
        /"Above, mb"/.test(t) && /"10\.0"/.test(t) && /"1\.00"/.test(t) && /"120"/.test(t) && /"60"/.test(t) &&
        (t.match(/"Not now"/g) || []).length === 2, t);
  shot(s, 'pump-valve-open');
  for (const [x, y, title, key, typed, v] of [[210, 128, 'Pumping down alarm, mb', 'CK_STALL_LVL', '20', 20000],
                                              [307, 128, 'Pumping down alarm, s', 'CK_STALL', '300', 300],
                                              [210, 184, 'Pumped down alarm, mb', 'CK_VAC_LVL', '3', 3000],
                                              [307, 184, 'Pumped down alarm, s', 'CK_VAC', '90', 90]]) {
    s.tap(x, y, 600);
    check('Pump page: ' + title + ' opens its keypad', s.popupText().startsWith(title), s.popupText());
    type(s, typed);
    check('Pump page: ' + title + ' ' + typed + ' in use', s.setting(CFG[key]) === v, String(s.setting(CFG[key])));
  }
  s.save(CFG.CK_SETTLE, 30); s.save(CFG.CK_VAC, 60); s.save(CFG.CK_STALL, 120);
  s.save(CFG.CK_VAC_LVL, 1000); s.save(CFG.CK_STALL_LVL, 10000);
  s.tap(294, 72, 600);   // Switches tab
  t = labels(s);
  check('Pump page: the Switches tab, the valve times', /"\d+\.\d \/ \d+\.\d"/.test(t) && /"Disable valve switches"/.test(t) &&
        /"Off: its switches show the position"/.test(t), t);
  shot(s, 'pump-valve');
  // The times kept over a restart (a log in the serial flash): the same
  // on a board started from this one's flash; "--" on a new board.
  const took = (/"(\d+\.\d \/ \d+\.\d)"/.exec(t) || [])[1];
  const kept = load().boot(s.flash(), { reset: 2 }).run(2000), fresh = board();
  for (const b of [kept, fresh]) { open(b, 'Pump settings'); b.tap(294, 72, 600); }
  check('Pump page: the valve times kept over a restart, "-- / --" on a new board',
        took && labels(kept).includes('"' + took + '"') && /"-- \/ --"/.test(labels(fresh)),
        took + '\n' + labels(kept) + '\n' + labels(fresh));
  s.tap(280, 128, 600);  // Alarm after, valve row
  check('Pump page: the valve row\'s Alarm after opens its keypad', /^Slow valve alarm, s/.test(s.popupText()), s.popupText());
  s.tap(309, 131, 600);  // Cancel
  s.tap(180, 184, 600);  // Disable valve switches, while Purge runs
  check('Pump page: Disable valve switches refused while a mode runs',
        !/Valve switches disabled/.test(evText(s)) && /Go to Idle first/.test(s.popupText()), s.popupText());
  s.tap(318, 138, 600);  // OK
  s.stop();
  s.run(3000);
  s.tap(70, 72, 600);    // Valve shut tab
  check('Pump page: Sample change starts', s.start(MODE.SAMPLE) === 0, s.why());
  s.run(3000);
  s.set(RIG.PUMP, 0);
  s.set(RIG.P2, 5);
  s.run(6000);
  t = labels(s);
  check('Pump page: the pump line alarm counts towards F-5', /"F-5 in 2[3-7] s"/.test(t) && /"Pump line alarm"/.test(t), t);
  shot(s, 'pump-not-ready');
  s.stop(); s.run(3000);
  t = labels(s);
  check('Pump page: the alarm Off in Idle', /"Pump line alarm"/.test(t) && /"Off in Idle"/.test(t), t);
}

{ // Disable valve switches (Pump page, Pump valve tab, screen 180,184): with
  // both reeds unwired and the switches in use, Idle says the valve is not
  // shown shut and starts are refused (224); a valve that stops showing its
  // position while a mode runs is F-4. With them disabled, the valve counts
  // as moved the valve switch wait after each command, and Purge runs
  // through.
  const u = board();
  u.set(RIG.REEDS, 2);   // neither reed closes
  u.run(1000);
  check('Valve switches: unwired, in use: Idle says so, starts refused', u.start(MODE.PURGE) === 224 &&
        u.why() === 'Pump valve not shown shut' && /"Pump valve not shown shut. Starts refused"/.test(labels(u)) &&
        /"Moving"/.test(labels(u)), u.why() + '\n' + labels(u));
  u.set(RIG.REEDS, 0).run(1000);
  u.save(CFG.PU_CYCLES, 1);
  u.start(MODE.PURGE);
  u.run(3000);
  u.set(RIG.REEDS, 2).run(2000);
  check('Valve switches: unwired while a mode runs: F-4', /F-4/.test(u.faults()), u.faults() + '\n' + tail(evText(u)));
  const s = board();
  s.set(RIG.REEDS, 2);
  s.save(CFG.PU_CYCLES, 1);
  open(s, 'Pump settings');
  s.tap(294, 72, 600);
  s.tap(180, 184, 600);
  let t = labels(s);
  check('Valve switches: disabled, saved at once', /IO Valve switches disabled \(screen\)/.test(evText(s)) &&
        /System settings saved/.test(evText(s)) && /"On: taken as moved 5 s after a command"/.test(t) && /"Not timed"/.test(t),
        t + '\n' + tail(evText(s)));
  shot(s, 'pump-valve-disabled');
  s.tap(...HOME, 600);
  open(s, 'Valves control');
  check('Valve switches: Valves shows the pump valve by its command, its switches not used', /"Shut"/.test(labels(s)) &&
        /"Open \/ shut switch" \|[^\n]*\n[^"]*"Not used"/.test(labels(s)), labels(s));
  s.tap(...HOME, 600);
  check('Valve switches: Purge starts', s.start(MODE.PURGE) === 0, s.why());
  s.until(() => /pump/.test(s.step()), 20000, 100);
  s.run(1000);
  check('Valve switches: Home shows the position commanded at once', pumpShown(s) === 'Open' && !/PUMP OPEN/.test(s.cmd('VALVES?')),
        pumpShown(s) + ' ' + s.out);
  check('Valve switches: Purge goes on into Low temp, no fault', purgeDone(s) >= 0 && !s.faults(),
        s.faults() + '\n' + tail(evText(s)));
  s.stop();
  s.run(1000);
  const r = load().boot(s.flash(), { off: true }).run(3000);
  r.set(RIG.REEDS, 2);
  check('Valve switches: kept over a restart', /Valve switches disabled \(settings loaded\)/.test(evText(r)), tail(evText(r)));
  r.tap(240, 136, 100);
  r.tap(240, 136, 100);
  r.run(3000);
  check('Valve switches: said once after turning on', /"Valve switches disabled"/.test(labels(r)), labels(r));
  check('Valve switches: Factory reset turns it Off', r.factory() && /valve switches in use/.test(evText(r)), tail(evText(r)));
  r.run(1000);
  check('Valve switches: in use again after Factory reset: starts refused', r.start(MODE.PURGE) === 224, r.why());
}

{ // Valve changes on screen at once: every page redraws on the next 100 ms
  // tick after a valve, switch or board change, not at the 500 ms refresh.
  // The pump valve reads Moving from the command until its switch shows it
  // there; a helium opening reads Shut as it shuts.
  const s = board();
  check('Valves on Home: Manual pump open', s.manualPump(true), s.why());
  s.run(100);
  check('Pump valve opening: Home reads Moving within 0.1 s of the command', pumpShown(s) === 'Moving', pumpShown(s));
  s.until(() => /PUMP OPEN/.test(s.cmd('VALVES?')), 20000, 10);
  s.run(100);
  check('Pump valve open: Home reads Open within 0.1 s of its switch', pumpShown(s) === 'Open', pumpShown(s));
  s.run(3000);
  s.manualPump(false);
  s.run(100);
  check('Pump valve shutting: Home reads Moving within 0.1 s of the command', pumpShown(s) === 'Moving', pumpShown(s));
  s.until(() => /PUMP SHUT/.test(s.cmd('VALVES?')), 20000, 10);
  s.run(100);
  check('Pump valve shut: Home reads Shut within 0.1 s of its switch', pumpShown(s) === 'Shut', pumpShown(s));
  s.run(1000);
  check('Valves on Home: Manual helium 30 %', s.manualHelium(300), s.why());
  s.run(100);
  check('Helium valve opened: Home reads 30 % within 0.1 s', /^30/.test(heShown(s) || ''), heShown(s));
  s.run(3000);
  s.manualHelium(0);
  s.run(100);
  check('Helium valve shut after 3 s open: Home reads Shut within 0.1 s', heShown(s) === 'Shut', heShown(s));
  // A pump valve that does not follow: Moving for the valve switch wait at
  // most, then where its switches show it.
  s.run(1000);
  check('Valves on Home: Manual pump open again', s.manualPump(true), s.why());
  s.until(() => /PUMP OPEN/.test(s.cmd('VALVES?')), 20000, 10);
  s.run(3000);
  s.set(RIG.STUCK, 1);
  s.manualPump(false);
  s.run(1000);
  check('Pump valve stuck open: Moving at first', pumpShown(s) === 'Moving', pumpShown(s));
  s.run(4500);
  check('Pump valve stuck open: Open after the valve switch wait', pumpShown(s) === 'Open', pumpShown(s) + ' ' + s.faults());
}

{ // The sparkline (Home's strip, screen x 268-339, y 222-257) takes its
  // range from its own trace: a steady reading is a level line at mid
  // height, a pump-down fills the height.
  const dark = s => {
    const fb = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272), ys = [];
    for (let y = 222; y <= 257; y++)
      for (let x = 268; x <= 339; x++) {
        const c = fb[y * 480 + x];
        if (((c >> 11) << 3) + (((c >> 5) & 63) << 2) + ((c & 31) << 3) < 300) { ys.push(y); break; }
      }
    return ys;
  };
  const s = board();
  s.run(90000);
  let ys = dark(s);
  check('Sparkline at atmosphere in Idle: a level line at mid height',
    ys.length > 0 && ys.every(y => Math.abs(y - 239.5) <= 3), 'rows ' + ys.join(' '));
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => / fill/.test(s.step()), 600000);
  s.run(2000);
  ys = dark(s);
  check('Sparkline after a Purge pump-down: the full height', ys.length && ys[ys.length - 1] - ys[0] >= 26, 'rows ' + ys.join(' '));
}

{ // The cryostat's colour (Home, screen 286,108) fades with the sample space
  // pressure on a log scale: none at and below 1 mb, full at 1000 mb. Blue
  // with helium in it, grey with gas that is not known to be helium.
  const px = s => {
    const c = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[108 * 480 + 286];
    return [(c >> 11) << 3, ((c >> 5) & 63) << 2, (c & 31) << 3];
  };
  const FULL = [0x7F, 0xB2, 0xE0], white = c => c.every(v => v >= 240);
  const near = (c, d) => c.every((v, i) => Math.abs(v - FULL[i]) <= d);
  const GREY = [0xAE, 0xB9, 0xC4], grey = (c, d) => c.every((v, i) => Math.abs(v - GREY[i]) <= d);
  const s = board();
  check('Grey: full in Idle at 1013 mb, not purged', grey(px(s), 16), px(s).join(','));
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => / fill/.test(s.step()), 600000);
  s.until(() => !/ fill/.test(s.step()), 600000, 100);
  check('Blue: full after Purge\'s fill to 900 mb', near(px(s), 16), px(s).join(',') + ' at ' + s.reading(0));
  purgeDone(s, 900000, 100);
  s.run(1000);
  check('Blue: none after Purge\'s last pump-down', white(px(s)), px(s).join(',') + ' at ' + s.reading(0));
  s.until(() => s.step() === 'Low temp hold', 900000, 1000);
  s.run(2000);
  const lt = px(s);
  check('Blue: part way in Low temp hold at 10 mb', !white(lt) && !near(lt, 24) && lt[0] > FULL[0] && lt[0] < 240, lt.join(','));
  s.stop();
  s.run(1000);
  // The helium is the controller's to know: leaving Home and coming back
  // with both valves shut keeps it blue.
  open(s, 'Events');
  s.tap(...HOME, 600);
  const back = px(s);
  check('Blue: kept after leaving Home and coming back', s.screen() === 'Home' && back.every((v, i) => Math.abs(v - lt[i]) <= 16),
        back.join(',') + ' was ' + lt.join(',') + ' on ' + s.screen());
  // The sample space gauge's plug pulled and put back: one low reading on
  // its way to 0 V (the space itself untouched), F-2, the reading back and
  // Reset. Only a pump-down takes the helium out: still blue.
  const p1 = s.get(RIG.P1);
  s.set(RIG.P1, 0.3).run(150);
  s.set(RIG.PT1_FAIL, 1).set(RIG.P1, p1).run(2000);
  s.set(RIG.PT1_FAIL, 0).run(1000);
  s.cmd('ALARM RESET');
  s.run(1000);
  const plug = px(s);
  check('Blue: kept over the gauge plug pulled and put back', s.faults() === '' && plug.every((v, i) => Math.abs(v - lt[i]) <= 16) &&
        plug[2] - plug[0] >= lt[2] - lt[0] - 6,
        plug.join(',') + ' was ' + lt.join(',') + ', faults ' + s.faults());
  s.start(MODE.HIGH);
  s.until(() => s.reading(0) <= s.setting(CFG.PUMP_TO), 600000, 1000);
  s.run(2000);
  check('Blue: none in High temp, pumped out', white(px(s)), px(s).join(',') + ' at ' + s.reading(0));
  // At start-up nothing is known of the gas (Purged is not kept): grey
  // part way at 10 mb after a Purge, none under 1 mb.
  const v = load().boot(s.flash(), { rig: { [RIG.P1]: 10 } }).run(3000);
  const g = px(v);
  check('Grey at start-up: part way at 10 mb, not purged', !white(g) && !grey(g, 24) && Math.abs(g[0] - g[2]) <= 40 && !v.purged(), g.join(',') + ' purged ' + v.purged());
  const u = load().boot(s.flash(), { rig: { [RIG.P1]: 0.5 } }).run(3000);
  check('Grey at start-up: none under 1 mb', white(px(u)), px(u).join(','));
  // Shut down forgets the helium as it clears Purged (the space may be
  // opened while off): helium let in from the Valves page, blue; Shut down
  // and on again, grey.
  const w = board();
  w.manualHelium(500); w.run(1000); w.manualEnd(); w.run(1000);
  const on = px(w);
  w.x.sim_shut_down(); w.run(1000); w.turnOn(); w.run(4000);
  check('Grey after Shut down: helium let in before it', near(on, 24) && grey(px(w), 24), on.join(',') + ' then ' + px(w).join(','));
}

{ // Mode's Purge tile: the cycles in a box (screen 270,175) that opens the
  // keypad; Set saves the number, within 1 to 10; greyed while Purge runs.
  // The Sample change tile says its opening.
  const s = board();
  const cyc = t => (/Mode \| "(\d+)" \|/.exec(labels(t)) || [])[1];
  const K = { 2: [109, 235], 5: [109, 183], 0: [237, 183], 1: [45, 235], Set: [309, 209] };
  const kp = () => /Purge cycles/.test(s.popupText());
  const typeCyc = (...k) => { s.tap(270, 175, 600); for (const c of k) s.tap(...K[c], 300); s.tap(...K.Set, 600); };
  s.tap(415, 72, 600);
  check('Mode page: Sample change has its flow in a box', /"Flow, %"/.test(labels(s)) && /Mode \| "50\.0" \|/.test(labels(s)),
        labels(s));
  check('Cycles: 3 on a new board, in the tile', cyc(s) === '3' && /"Cycles"/.test(labels(s)) && !/too wide|runs into/.test(labels(s)), labels(s));
  s.tap(270, 175, 600);
  check('Cycles: the box opens the keypad, Idle kept', kp() && s.mode() === MODE.IDLE, s.screen());
  s.tap(...K[5], 300);
  s.tap(...K.Set, 600);
  check('Cycles: 5 typed and set', !kp() && cyc(s) === '5' && s.screen() === 'Mode', cyc(s) + ' ' + s.screen());
  typeCyc(1, 1);
  check('Cycles: 11 not taken', /Out of range: 1 to 10/.test(s.popupText()), s.popupText());
  s.tap(309, 131, 600);   // Cancel
  check('Cycles: 5 kept', !kp() && cyc(s) === '5', cyc(s));
  typeCyc(2);
  const t = load().boot(s.flash()).run(3000);
  t.tap(415, 72, 600);
  check('Cycles: kept over a restart', cyc(t) === '2', labels(t));
  s.tap(...MODE_TILE.Purge, 600);
  s.run(2000);
  check('Cycles: Purge runs the number on the tile', /^Purge 1\/2 /.test(s.step()), s.step());
  s.tap(415, 72, 600);
  s.tap(270, 175, 600);
  check('Cycles: the box is off while Purge runs, no message', !s.popup() && cyc(s) === '2' && s.mode() === MODE.PURGE,
        s.popupText() + ' ' + cyc(s) + ' ' + s.step());
  s.stop();
  // A keypad left open when Purge starts: its Set is refused.
  s.run(5000);
  s.tap(270, 175, 600);
  const st = s.start(MODE.PURGE);
  s.run(1000);
  s.tap(...K[5], 300);
  s.tap(...K.Set, 600);
  check('Cycles: Set refused once Purge runs', /Purge is running/.test(s.popupText()) && s.setting(CFG.PU_CYCLES) === 2 &&
        /^Purge 1\/2 /.test(s.step()), st + ' ' + s.why() + ' ' + s.popupText() + ' ' + s.step());
  // Set saves the cycles alone: a Mode settings change in use, not saved, stays so.
  const d = board();
  d.save(CFG.SC_OPEN, 125);
  d.tap(415, 72, 600);
  check('Mode page: the opening as set', /Mode \| "12\.5" \|/.test(labels(d)), labels(d));
  d.tap(...HOME, 600);
  open(d, 'Mode settings');
  d.tap(220, 72, 600);   // Low temp tab
  d.tap(93, 128, 600);   // Setpoint
  type(d, '15');
  d.tap(...HOME, 600);
  d.tap(415, 72, 600);
  d.tap(270, 175, 600);
  d.tap(...K[5], 300);
  d.tap(...K.Set, 600);
  const saves = evText(d).split('Settings saved').length;
  d.tap(270, 175, 600);
  d.tap(...K[5], 300);
  d.tap(...K.Set, 600);
  check('Cycles: Set with the number in use saves nothing', evText(d).split('Settings saved').length === saves &&
        (evText(d).match(/Purge cycles set to 5 \(screen\), saved/g) || []).length === 1, tail(evText(d)));
  // The number in use but not saved (by the test hook): the box's Set saves it.
  d.x.sim_apply(CFG.PU_CYCLES, 7);
  d.tap(...HOME, 600);
  d.tap(415, 72, 600);
  d.tap(270, 175, 600);
  d.tap(...K[5], 300);
  d.tap(...K.Set, 600);
  d.x.sim_apply(CFG.PU_CYCLES, 2);
  d.tap(...HOME, 600);
  d.tap(415, 72, 600);
  d.tap(270, 175, 600);
  d.tap(...K[2], 300);
  d.tap(...K.Set, 600);
  const q = load().boot(d.flash()).run(3000);
  check('Cycles: a number in use, not saved, is saved by Set', d.setting(CFG.PU_CYCLES) === 2 && q.setting(CFG.PU_CYCLES) === 2,
        d.setting(CFG.PU_CYCLES) + ' ' + q.setting(CFG.PU_CYCLES));
  d.tap(270, 175, 600);
  d.tap(...K[5], 300);
  d.tap(...K.Set, 600);
  const r = load().boot(d.flash()).run(3000);
  check('Cycles: saved alone, the unsaved setpoint not saved with it', d.setting(CFG.LT_SP) === 15000 && d.setting(CFG.PU_CYCLES) === 5 &&
        r.setting(CFG.PU_CYCLES) === 5 && r.setting(CFG.LT_SP) === 10000 && r.setting(CFG.SC_OPEN) === 125,
        [d.setting(CFG.LT_SP), r.setting(CFG.PU_CYCLES), r.setting(CFG.LT_SP), r.setting(CFG.SC_OPEN)].join(' '));
}

{ // Mode's Sample change tile: the flow (the helium valve's opening) in a
  // box (screen 83,176) that opens the keypad; Set saves it alone, within
  // 0 to 100 %; live while Sample change runs, a new opening in use at once.
  const s = board();
  const K = { 1: [45, 235], 2: [109, 235], 5: [109, 183], 6: [173, 183], 0: [237, 183], '.': [237, 235], Set: [309, 209] };
  const flow = t => (/Mode \| "(\d+\.\d)" \|/.exec(labels(t)) || [])[1];
  const typeFlow = (...k) => { s.tap(83, 176, 600); for (const c of k) s.tap(...K[c], 300); s.tap(...K.Set, 600); };
  s.tap(415, 72, 600);
  check('Flow: 50.0 on a new board, fitting', flow(s) === '50.0' && !/too wide|runs into|wraps/.test(labels(s).split('\n')
        .filter(l => /"Flow, %"|"50\.0"/.test(l)).join('\n')), labels(s));
  s.tap(83, 176, 600);
  check('Flow: the box opens the keypad, Idle kept', /Sample change flow, %/.test(s.popupText()) && s.mode() === MODE.IDLE,
        s.popupText());
  s.tap(309, 131, 600);   // Cancel
  // A Mode settings change in use, not saved, stays so.
  s.tap(...HOME, 600);
  open(s, 'Mode settings');
  s.tap(220, 72, 600);    // Low temp tab
  s.tap(93, 128, 600);    // Setpoint
  type(s, '15');
  s.tap(...HOME, 600);
  s.tap(415, 72, 600);
  typeFlow(6, 2, '.', 5);
  check('Flow: 62.5 typed and set, saved', s.setting(CFG.SC_OPEN) === 625 && flow(s) === '62.5' &&
        /CFG Sample change opening set to 62\.5 % \(screen\), saved/.test(evText(s)), flow(s) + '\n' + tail(evText(s)));
  typeFlow(1, 0, 1);
  check('Flow: 101 not taken', /Out of range/.test(s.popupText()) && s.setting(CFG.SC_OPEN) === 625, s.popupText());
  s.tap(309, 131, 600);   // Cancel
  const t = load().boot(s.flash()).run(3000);
  check('Flow: saved alone, the unsaved setpoint not saved with it', t.setting(CFG.SC_OPEN) === 625 &&
        t.setting(CFG.LT_SP) === 10000 && s.setting(CFG.LT_SP) === 15000, t.setting(CFG.SC_OPEN) + ' ' + t.setting(CFG.LT_SP));
  check('Sample change starts from the tile', s.start(MODE.SAMPLE) === 0, s.why());
  s.until(() => s.step() === 'Sample change flow', 30000, 100);
  s.tap(...HOME, 600);
  s.tap(415, 72, 600);
  shot(s, 'mode-sample-running');
  typeFlow(2, 0);
  check('Flow: set while Sample change runs, in use at once', s.setting(CFG.SC_OPEN) === 200 && s.get(RIG.HE_CMD) === 20 &&
        s.mode() === MODE.SAMPLE, s.setting(CFG.SC_OPEN) + ' ' + s.get(RIG.HE_CMD) + ' ' + s.popupText());
}

{ // Home's Mode button has a dark tag under its name: "Purged" and a white
  // tick with Purged set, a cross with it clear (the cross's top left arm
  // and the tick's short arm, screen 427,77 and 426,81). The IP tile has
  // the address in use and opens System.
  const lit = (s, x, y) => (new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[y * 480 + x] >> 11) >= 24;
  const mark = s => (lit(s, 427, 77) ? 'cross' : '') + (lit(s, 426, 81) ? 'tick' : '');
  const s = board();
  check('Purged tag: a cross on a new board', /"Purged"/.test(labels(s)) && mark(s) === 'cross' && !/too wide|runs into/.test(labels(s)),
        mark(s) + ' ' + labels(s));
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.run(1000);
  check('Purged tag: a cross while Purge runs', mark(s) === 'cross', mark(s));
  purgeDone(s);
  s.run(1000);
  check('Purged tag: a tick after Purge', mark(s) === 'tick', mark(s));
  s.tap(415, 80, 600);
  check('Purged tag: a tap on it opens Mode', s.screen() === 'Mode', s.screen());
  s.tap(22, 22, 600);
  s.stop();
  s.start(MODE.SAMPLE);
  s.run(1000);
  check('Purged tag: a cross in Sample change', mark(s) === 'cross', mark(s));
  s.stop();
  check('IP tile: the address and prefix in use', /"IP address"/.test(labels(s)) && /"192\.168\.1\.101\/24"/.test(labels(s)), labels(s));
  s.tap(415, 128, 600);
  check('IP tile: a tap opens System', s.screen() === 'System', s.screen());
}

{ // Home's pipes: each 5 px, two 1 px dark walls and a 3 px core filled with the
  // gas in it as the cryostat is: empty (the card) at and below 1 mb, grey
  // (air, gas not known) or blue (helium) up to full at 1000 mb, red with
  // no reading. A pipe along y has its walls in rows y-2 and y+2 and
  // its core y-1 to y+1; one down x the same in columns. The helium line
  // is at row 86, the sample line 128, the pump line 178; the run down to
  // the junction column 257, the pump line up to the pump valve column
  // 216. Nothing moves in a pipe, whichever valve is open.
  const px = (s, x, y) => new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[y * 480 + x];
  const rgb = c => [((c >> 11) & 31) << 3, ((c >> 5) & 63) << 2, (c & 31) << 3];
  const dark = c => { const [r, g] = rgb(c); return r < 100 && g < 100; };
  const row = (s, y, x0, x1) => { let t = ''; for (let x = x0; x <= x1; x++) t += dark(px(s, x, y)) ? '#' : '.'; return t; };
  const col = (s, x, y0, y1) => { let t = ''; for (let y = y0; y <= y1; y++) t += dark(px(s, x, y)) ? '#' : '.'; return t; };
  const solid = t => /^#+$/.test(t), clear = t => !/#/.test(t);
  const mb = (s, g) => s.reading(g) / 1000;
  // A core's colour at a px, or at the nearest px along its pipe that is
  // not dark (columns 257 and 216 run down, the rest along): empty (the
  // card), red,
  // blue (blue over red by more than half of red's way to full) or grey
  // (any other tint).
  const core = (s, x, y) => {
    const down = x === 257 || x === 216;
    for (let k = 0; k <= 6; k++) {
      const c = down ? px(s, x, y + k) : px(s, x + k, y);
      if (!dark(c)) return c;
    }
    return px(s, x, y);
  };
  const empty = (s, x, y) => { const [r, g, b] = rgb(core(s, x, y)); return r >= 248 && g >= 252 && b >= 248; };
  const redAt = (s, x, y) => { const [r, g] = rgb(core(s, x, y)); return r >= 176 && g < 112; };
  const blueAt = (s, x, y) => { const [r, , b] = rgb(core(s, x, y)); return !empty(s, x, y) && 2 * (b - r) > 255 - r; };
  const greyAt = (s, x, y) => !empty(s, x, y) && !redAt(s, x, y) && !blueAt(s, x, y);
  const greenAt = (s, x, y) => (core(s, x, y) >> 5) & 63;
  const sidePts = [[200, 86], [257, 107], [242, 128], [272, 128]], pumpPts = [[100, 178], [216, 160]];
  const all = (s, pts, f) => pts.every(([x, y]) => f(s, x, y));
  const sideWalls = s => [row(s, 84, 160, 239), row(s, 88, 160, 239), col(s, 255, 96, 118), col(s, 259, 96, 118),
                          row(s, 126, 238, 248), row(s, 130, 266, 278)].every(solid);
  const pumpWalls = s => [row(s, 176, 64, 127), row(s, 180, 64, 127), col(s, 214, 150, 170), col(s, 218, 150, 170)].every(solid);
  const sideTone = s => greenAt(s, 200, 86), pumpTone = s => greenAt(s, 100, 178);
  const sideEven = s => sidePts.every(([x, y]) => core(s, x, y) === core(s, 200, 86));
  const show = s => [mb(s, 0), mb(s, 1), s.faults()].concat([...sidePts, ...pumpPts].map(([x, y]) => rgb(core(s, x, y)).join('/'))).join(' ');
  const s = board();
  check('Home: the pump line reads in exponent form below 1 mb', /"1\.00E-3 mb"/.test(labels(s)), labels(s));
  check('Home: the pump is named Pump', /\| "Pump" \|/.test(labels(s)) && !/Vacuum|Primary/.test(labels(s)), labels(s));
  const idle = [row(s, 86, 56, 119), row(s, 178, 64, 127)], leg = s => row(s, 86, 160, 239), legIdle = leg(s);
  s.run(1000);
  check('Lines: still in Idle, every pipe walled', idle[0] === row(s, 86, 56, 119) && idle[1] === row(s, 178, 64, 127) &&
        clear(idle[0]) && clear(idle[1]) && leg(s) === legIdle && clear(legIdle) && sideWalls(s) && pumpWalls(s) &&
        solid(row(s, 84, 60, 115)) && solid(row(s, 88, 60, 115)), idle.join(' ') + ' ' + legIdle);
  // The bottle to the helium valve: full blue with the supply switch closed, empty with it open.
  check('Lines: bottle to helium valve full blue with the supply switch closed', blueAt(s, 80, 86) && blueAt(s, 100, 86), show(s));
  s.set(RIG.SUPPLY_OK, 0).run(1000);
  check('Lines: bottle to helium valve empty with the supply switch open', empty(s, 80, 86) && empty(s, 100, 86) &&
        solid(row(s, 84, 60, 115)), rgb(px(s, 80, 86)).join('/'));
  s.set(RIG.SUPPLY_OK, 1).run(1000);
  check('Lines: full again with the supply back', blueAt(s, 80, 86) && row(s, 86, 56, 119) === idle[0], row(s, 86, 56, 119));
  // The pump line with its valve shut: grey and still at 1 mb or more (the
  // pump off), empty under that.
  s.set(RIG.PUMP, 0).set(RIG.P2, 5).run(1000);
  const pl = row(s, 178, 64, 127);
  s.run(400);
  check('Lines: the pump line grey and still at 1 mb or more with its valve shut', s.reading(1) >= 1000 && all(s, pumpPts, greyAt) &&
        row(s, 178, 64, 127) === pl && clear(pl), s.reading(1) + ' ' + show(s));
  s.set(RIG.PUMP, 1);
  s.until(() => s.reading(1) < 900, 60000);
  s.run(1000);
  check('Lines: the pump line empty again under 1 mb', row(s, 178, 64, 127) === idle[1] && all(s, pumpPts, empty), show(s));
  s.run(10000);
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => / pump/.test(s.step()) && s.get(RIG.XV1) > 0.99, 60000);
  const p0 = row(s, 178, 64, 127), l0 = leg(s), h0 = row(s, 86, 56, 119);
  s.run(1000);
  check('Lines: the pump valve open: no marks on the pump line nor the run from the helium valve',
        clear(p0) && clear(row(s, 178, 64, 127)) && clear(row(s, 177, 64, 127)) && clear(row(s, 179, 64, 127)) &&
        clear(l0) && clear(leg(s)) && pumpWalls(s), p0 + ' ' + l0);
  check('Lines: the bottle\'s pipe as in Idle with the helium valve shut', h0 === idle[0] && row(s, 86, 56, 119) === idle[0], h0);
  // Below 1 mb the sample side's cores are empty, its pipes walled.
  s.until(() => s.reading(0) < 900, 600000);
  s.run(1000);
  check('Lines: the pump valve open below 1 mb: the sample side empty and walled, no marks',
        / pump/.test(s.step()) && s.reading(0) < 1000 && clear(leg(s)) && sideWalls(s) && all(s, sidePts, empty) &&
        clear(row(s, 178, 64, 127)), s.step() + ' ' + show(s));
  s.until(() => / fill/.test(s.step()) && s.get(RIG.HE_CMD) > 0, 600000);
  const f0 = row(s, 86, 56, 119);
  s.run(1000);
  check('Lines: the helium valve open: no marks on the helium line', clear(f0) && clear(row(s, 86, 56, 119)) &&
        clear(row(s, 85, 60, 115)) && clear(row(s, 87, 60, 115)), f0);
  check('Lines: the pump line still with its valve shut', row(s, 178, 64, 127) === idle[1], row(s, 178, 64, 127));
  s.stop();
  s.run(3000);
  // Helium let in and the space at 1 mb or more: the sample side holds it,
  // blue and still, with both valves shut.
  const held = leg(s);
  check('Lines: the sample side blue with helium held', all(s, sidePts, blueAt) && sideEven(s), show(s));
  s.run(400);
  check('Lines: still after STOP, the run from the helium valve blue with helium held', row(s, 86, 56, 119) === idle[0] &&
        row(s, 178, 64, 127) === idle[1] && s.reading(0) >= 1000 && clear(held) && leg(s) === held && sideWalls(s),
        s.reading(0) + ' ' + row(s, 86, 56, 119) + ' ' + held);
  // Sample change: the helium line as drawn, nothing moving.
  const sc = board();
  sc.start(MODE.SAMPLE);
  sc.until(() => sc.step() === 'Sample change flow', 30000, 100);
  sc.run(5000);
  const sc0 = row(sc, 86, 56, 119);
  sc.run(1600);
  check('Lines: Sample change: no marks on the helium line', clear(sc0) && row(sc, 86, 56, 119) === sc0, sc0);
  // Each pipe by its own gauge: air at 1000 mb in Idle, no helium let in,
  // and the pump line pumped.
  const a = board();
  const tone1000 = sideTone(a);
  check('Lines: Idle with air at 1000 mb: the sample side grey, full and even; the pump line empty at 0.001 mb',
        all(a, sidePts, greyAt) && sideEven(a) && all(a, pumpPts, empty), show(a));
  a.set(RIG.PUMP, 0).set(RIG.P1, 5.5).set(RIG.P2, 6.2).run(1500);
  check('Lines: both valves shut with 5.5 mb of air in the space: the sample side grey, the pump line grey at 6.2 mb',
        a.reading(0) >= 5000 && a.reading(0) < 6000 && all(a, sidePts, greyAt) && all(a, pumpPts, greyAt), show(a));
  const tone55 = sideTone(a);
  a.set(RIG.P1, 1.03).run(1500);
  const tone1 = sideTone(a);
  check('Lines: the sample side lighter as the pressure drops (1000, 5.5, 1 mb)',
        a.reading(0) >= 1000 && a.reading(0) < 1060 && tone1000 < tone55 && tone55 < tone1, [tone1000, tone55, tone1].join(' '));
  a.set(RIG.P1, 0.97).run(1500);
  check('Lines: the sample side empty just under 1 mb, the pump line grey by its own gauge',
        a.reading(0) < 1000 && a.reading(0) > 940 && all(a, sidePts, empty) && sideWalls(a) && all(a, pumpPts, greyAt), show(a));
  a.set(RIG.P1, 5.5).set(RIG.PUMP, 1);
  a.until(() => a.reading(1) < 900, 60000);
  a.run(1000);
  check('Lines: the pump line empty under 1 mb, the sample side grey at 5.5 mb', all(a, sidePts, greyAt) && all(a, pumpPts, empty) &&
        pumpWalls(a), show(a));
  // No reading: that gauge's pipes red; the other gauge's stay as it reads.
  a.set(RIG.PUMP, 0).set(RIG.P2, 6.2).set(RIG.PT1_FAIL, 1).run(3000);
  check('Lines: no sample space reading (F-2): the sample side red, the pump line grey',
        a.faults() === 'F-2' && a.reading(0) < 0 && all(a, sidePts, redAt) && sideWalls(a) && all(a, pumpPts, greyAt), show(a));
  a.set(RIG.PT1_FAIL, 0).set(RIG.PT2_FAIL, 1).run(3000);
  check('Lines: the sample space reading back: its side grey, not red; no pump line reading: the pump line red',
        a.reading(0) >= 5000 && a.reading(1) < 0 && all(a, sidePts, greyAt) && all(a, pumpPts, redAt), show(a));
  // At start-up nothing is known of the gas: the pipes go by the readings.
  const u10 = load().boot(undefined, { rig: { [RIG.P1]: 10 } }).run(3000);
  const u05 = load().boot(undefined, { rig: { [RIG.P1]: 0.5 } }).run(3000);
  check('Lines: at start-up the sample side grey at 10 mb, empty at 0.5 mb', all(u10, sidePts, greyAt) && all(u05, sidePts, empty),
        show(u10) + '\n' + show(u05));
  // Manual: pumped out, filled with helium, pumped out again.
  const w = board();
  w.manualPump(true);
  w.until(() => w.reading(0) < 900 && w.reading(1) < 900, 600000, 500);
  w.run(1000);
  check('Lines: Manual, the pump valve open under 1 mb: the cores empty, no marks',
        w.mode() === MODE.MANUAL && w.reading(0) < 1000 && all(w, sidePts, empty) && all(w, pumpPts, empty) &&
        clear(leg(w)) && clear(row(w, 178, 64, 127)), show(w));
  w.manualPump(false);
  w.until(() => w.get(RIG.XV1) < 0.01, 30000);
  w.run(1500);
  check('Lines: Manual, both valves shut under 1 mb: the cores empty and the pipes walled',
        w.reading(0) < 1000 && all(w, sidePts, empty) && all(w, pumpPts, empty) && sideWalls(w) && pumpWalls(w), show(w));
  // The helium valve opened with no supply (PSL-1 open): no marks, no
  // helium taken in.
  w.set(RIG.SUPPLY_OK, 0).run(500);
  w.manualHelium(1);
  w.run(600);
  check('Lines: Manual, the helium valve open with no supply: no marks, helium not taken in',
        clear(row(w, 86, 56, 119)) && !w.x.sim_helium_in(), row(w, 86, 56, 119));
  w.manualHelium(0);
  w.set(RIG.SUPPLY_OK, 1).run(500);
  w.manualHelium(1);
  w.run(400);
  check('Lines: Manual, the helium valve open: no marks on the helium line, the sample side empty under 1 mb',
        w.reading(0) < 1000 && clear(row(w, 86, 56, 119)) && all(w, sidePts, empty) && !!w.x.sim_helium_in(), show(w));
  w.manualHelium(200);
  w.until(() => w.reading(0) > 3000, 600000);
  w.manualHelium(0);
  w.run(1500);
  check('Lines: Manual, helium held at 1 mb or more with both valves shut: the sample side blue, the pump line empty',
        w.get(RIG.HE_CMD) === 0 && w.reading(0) >= 1000 && all(w, sidePts, blueAt) && clear(leg(w)) && all(w, pumpPts, empty), show(w));
  // The helium held and its gauge's reading lost: the sample side red
  // until the reading is back.
  w.set(RIG.PT1_FAIL, 1).run(3000);
  check('Lines: helium held and no sample space reading (F-2): the sample side red', w.faults() === 'F-2' && all(w, sidePts, redAt), show(w));
  w.set(RIG.PT1_FAIL, 0).run(1500);
  w.cmd('ALARM RESET');
  w.run(1000);
  check('Lines: the reading back: the sample side blue again, not red', w.faults() === '' && w.reading(0) >= 1000 && all(w, sidePts, blueAt), show(w));
  // The helium pumped out: the pump line blue with it from the pump valve
  // to the pump while its gauge reads 1 mb or more; the helium gone once
  // the space has been under 1 mb with the valve open.
  w.set(RIG.P1, 100).run(1500);
  w.manualPump(true);
  w.until(() => w.reading(1) >= 1000 && w.get(RIG.XV1) > 0.99, 60000, 100);
  w.run(300);
  check('Lines: helium pumped out: the pump line blue', all(w, pumpPts, blueAt) && all(w, sidePts, blueAt), show(w));
  w.until(() => w.reading(0) < 1000, 600000, 50);
  w.run(100);
  const still = !!w.x.sim_helium_in();
  w.run(1000);
  check('Lines: the helium gone 300 ms after the space is under 1 mb with the pump valve open', still && !w.x.sim_helium_in(),
        still + ' ' + show(w));
  w.manualPump(false);
  w.until(() => w.get(RIG.XV1) < 0.01, 30000);
  w.set(RIG.P1, 20).run(1500);
  check('Lines: gas let in after it, not helium: the sample side grey', all(w, sidePts, greyAt), show(w));
  // Shut down and turned on again: the gas held and its pipes filled,
  // though it is not known to be helium.
  w.manualEnd();
  w.run(1000);
  const down = w.x.sim_shut_down();
  w.run(1000);
  w.turnOn();
  w.run(6000);
  check('Lines: after Shut down and Turn on, the gas held: the sample side grey',
        down === 1 && !w.off() && w.screen() === 'Home' && w.reading(0) >= 1000 && all(w, sidePts, greyAt), w.screen() + ' ' + show(w));
  // The valves' boards not answering: the pump valve outlined red, the
  // bottle's pipe red; the helium valve's opening "----" in red.
  const d = board();
  d.set(RIG.DIO_DEAD, 1).run(3000);
  check('Lines: DIGI I/O not answering: the pump valve outlined red, the bottle\'s pipe red',
        redAt(d, 234, 121) && redAt(d, 80, 86), rgb(px(d, 234, 121)).join('/') + ' ' + rgb(px(d, 80, 86)).join('/'));
  const o = board();
  o.set(RIG.AIO_DEAD, 1).run(3000);
  check('Lines: outputs not answering: the helium valve\'s opening "----"', /"----" \| text \d+x\d+, box 70x17 at 101,56/.test(labels(o)), labels(o));
}

{ // The sample space bar's target mark (x 327 to 338, 2 px, blue): the
  // running step's target, Pump to while pumping and all through High
  // temp, Fill to while Purge fills, the setpoint all through Low temp;
  // none in Idle, Manual and Sample change. The helium bottle an outline,
  // not filled, whatever the supply switch.
  const fb = s => new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272);
  const markY = s => {
    for (let y = 76; y <= 157; y++) {
      const c = fb(s)[y * 480 + 327];
      if ((c & 31) >= ((c >> 11) & 31) + 6 && ((c >> 5) & 63) < 50) return y;
    }
    return -1;
  };
  const want = mbar => {
    const l = Math.round(Math.log10(mbar) * 1000);
    const y = 68 - Math.trunc((l * 11 + (l < 0 ? -500 : 500)) / 1000);
    return 48 + Math.min(107, Math.max(30, y)) - 1;
  };
  const s = board();
  check('Bar mark: none in Idle', markY(s) === -1, markY(s));
  check('Helium bottle: not filled with the supply switch closed', (fb(s)[86 * 480 + 43] & 31) >= 30 && ((fb(s)[86 * 480 + 43] >> 11) & 31) >= 30,
        fb(s)[86 * 480 + 43].toString(16));
  s.set(RIG.SUPPLY_OK, 0).run(1000);
  check('Helium bottle: empty with the supply switch open', (fb(s)[86 * 480 + 43] & 31) >= 30 && ((fb(s)[86 * 480 + 43] >> 11) & 31) >= 30,
        fb(s)[86 * 480 + 43].toString(16));
  s.set(RIG.SUPPLY_OK, 1).run(1000);
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => / pump/.test(s.step()), 60000);
  s.run(1000);
  check('Bar mark: Pump to while Purge pumps', markY(s) === want(s.setting(CFG.PUMP_TO) / 1000), s.step() + ' ' + markY(s) + ' ' + want(0.02));
  s.until(() => / fill/.test(s.step()), 600000);
  s.run(1000);
  check('Bar mark: Fill to while Purge fills', markY(s) === want(s.setting(CFG.PU_FILL_TO) / 1000), s.step() + ' ' + markY(s));
  s.until(() => s.mode() === MODE.LOW, 600000);
  s.run(1000);
  check('Bar mark: the setpoint in Low temp', markY(s) === want(s.setting(CFG.LT_SP) / 1000), s.step() + ' ' + markY(s));
  s.stop();
  s.run(1000);
  check('Bar mark: none after STOP', markY(s) === -1, markY(s));
  s.start(MODE.HIGH);
  s.run(3000);
  check('Bar mark: none in High temp (no target)', s.mode() === MODE.HIGH && markY(s) === -1, s.step() + ' ' + markY(s));
  s.stop();
  s.run(1000);
  s.start(MODE.SAMPLE);
  s.run(2000);
  check('Bar mark: none in Sample change', s.mode() === MODE.SAMPLE && markY(s) === -1, s.step() + ' ' + markY(s));
}

{ // Mode colours: the header's mode panel (420,6) in the running mode's
  // colour, grey in Idle, red with a fault; the Mode page's Sample change
  // tile bar (12,86) in its colour.
  const px = (s, x, y) => {
    const c = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[y * 480 + x];
    return [(c >> 11) << 3, ((c >> 5) & 63) << 2, (c & 31) << 3].join(',');
  };
  const rgb = h => [(h >> 16) & 0xF8, (h >> 8) & 0xFC, h & 0xF8].join(',');
  const s = purgedBoard();
  s.run(1000);
  check('Header: Low temp blue', px(s, 420, 6) === rgb(0x1F5F99), px(s, 420, 6));
  s.stop();
  s.run(1000);
  check('Header: Idle grey', px(s, 420, 6) === rgb(0x384652), px(s, 420, 6));
  s.tap(415, 72, 800);
  check('Mode page: Sample change tile bar teal', s.screen() === 'Mode' && px(s, 12, 86) === rgb(0x22726B), px(s, 12, 86));
  s.tap(...HOME, 600);
  for (const [m, name, hex] of [[MODE.HIGH, 'High temp orange-brown', 0xA04A1E], [MODE.PURGE, 'Purge purple', 0x6B4C9A],
                                [MODE.SAMPLE, 'Sample change teal', 0x22726B]]) {
    s.stop();
    s.run(1000);
    s.start(m);
    s.run(1000);
    check('Header: ' + name, s.mode() === m && px(s, 420, 6) === rgb(hex), s.why() + ' ' + px(s, 420, 6));
  }
  // Sample change: SAMPLE with a capital delta after it, the delta drawn
  // (white ink right of the word, x 444 to 468).
  const lb = labels(s), ink = [];
  for (let y = 10; y < 30; y++) for (let x = 444; x < 469; x++) if (px(s, x, y) === '248,252,248') ink.push(x);
  check('Header: Sample change reads SAMPLE \u0394, the delta drawn', /\| "SAMPLE \u0394" \|/.test(lb) && ink.length > 20,
        ink.length + '\n' + lb.split('\n').filter(l => /SAMPLE/.test(l)).join('\n'));
  s.set(RIG.PT1_FAIL, 1).run(3000);
  check('Header: red with a fault', s.faults() === 'F-2' && px(s, 420, 6) === rgb(0xD63031), s.faults() + ' ' + px(s, 420, 6));
}

{ // Dark mode: the Menu's ninth tile; saved with the system settings, kept
  // over a power cycle and a factory reset.
  const DARK_BG = (0x12 >> 3) << 11 | (0x17 >> 2) << 5 | (0x1C >> 3);
  const bg = s => new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[44 * 480 + 5];
  const s = board();
  s.tap(...MENU, 600);
  check('Menu: the Dark mode tile', /"Dark mode"/.test(labels(s)), '');
  shot(s, 'menu');
  s.tap(396, 184, 800);
  check('Dark mode: Menu stays up, the tile reads Light mode', s.screen() === 'Menu' && /"Light mode"/.test(labels(s)) &&
    !s.popup(), s.screen() + ' ' + s.popupText());
  check('Dark mode: the page background', bg(s) === DARK_BG, bg(s).toString(16));
  shot(s, 'menu-dark');
  s.tap(...HOME, 600);
  shot(s, 'home-dark');
  const t = load().boot(s.flash()).run(2000);
  check('Dark mode kept over a power cycle', bg(t) === DARK_BG, bg(t).toString(16));
  const fr = t.factory();
  t.run(1000);
  const u = load().boot(t.flash()).run(2000);
  check('Factory reset keeps dark mode', fr && bg(t) === DARK_BG && bg(u) === DARK_BG, t.why() + ' ' + bg(u).toString(16));
  for (let i = 0; i < 10; i++) {
    if (t.screen() !== 'Menu') t.tap(...MENU, 600);
    t.tap(396, 184, 400);
  }
  check('Ten changes in a row: Menu up, no halt', t.screen() === 'Menu' && t.halted() === null && bg(t) === DARK_BG,
    t.screen() + ' ' + t.halted() + ' ' + bg(t).toString(16));
  t.tap(396, 184, 600);
  check('Light mode again', t.screen() === 'Menu' && bg(t) !== DARK_BG && /"Dark mode"/.test(labels(t)), bg(t).toString(16));
}

{ // A gauge plug pulled during a pump-down gives one low reading on its way
  // to 0 V: that reading ends no step. Purge's last pump-down at 2 mb goes
  // on, Purged stays clear and F-2 ends Purge.
  const s = board();
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => s.step() === 'Purge final pump' && s.get(RIG.P1) < 2, 900000, 50);
  const p1 = s.get(RIG.P1);
  s.set(RIG.P1, 0.005).run(150);
  s.set(RIG.PT1_FAIL, 1).set(RIG.P1, p1).run(3000);
  check('Pump-down: one low reading ends no step, Purged stays clear', !s.purged() && s.mode() === MODE.IDLE &&
        s.faults() === 'F-2' && !/Purge complete/.test(evText(s)), s.purged() + ' ' + s.faults() + '\n' + tail(evText(s)));
}

{ // The fault detail opened from the strip follows the controller over any
  // screen: Reset when turns to Possible now once the cause has gone, a
  // refused Reset stops saying so then, and the detail closes once the
  // fault is reset from elsewhere (the text port).
  const s = board();
  s.set(RIG.PT1_FAIL, 1).run(2500);
  s.tap(100, 240, 600);   // the fault on the strip, on Home
  check('Fault detail over Home', s.screen() === 'Home' && s.popup() && /Not po/.test(labels(s)), labels(s));
  s.set(RIG.PT1_FAIL, 0).run(1500);
  check('Fault detail over Home: Possible now once the gauge is back', /back in range\. Poss/.test(labels(s)), labels(s));
  s.cmd('ALARM RESET');
  s.run(1000);
  check('Fault detail over Home: closed once reset from the text port', s.faults() === '' && !s.popup(), s.faults() + ' ' + s.popup());
  s.set(RIG.PT1_FAIL, 1).run(2500);
  s.tap(100, 240, 600);
  const b = s.clickables().find(c => c[1] > 216 && c[0] > 127 && c[0] < 236);
  if (b) s.tap(b[0], b[1], 600);   // Reset fault: refused, the gauge still out
  check('Fault detail: a refused Reset says so', /Not reset: the cause/.test(labels(s)), labels(s));
  s.set(RIG.PT1_FAIL, 0).run(1500);
  check('Fault detail: then Possible now once the gauge is back', /back in range\. Poss/.test(labels(s)) && !/Not reset/.test(labels(s)), labels(s));
}

{ // A Low temp opening of 0.1 s up is seen: Home draws the helium valve
  // open (its left triangle, screen 128,86, dark) for each one.
  const s = board();
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => s.step() === 'Low temp hold', 900000, 500);
  s.set(RIG.P1, 4.9).set(RIG.SINK, 0.002);   // gas cooling: refills of 0.1 to 0.2 s at half the setpoint
  const dark = () => ((new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[86 * 480 + 128] >> 11) & 31) < 10;
  let was = false, after = -1, seen = false, n = 0, shown = 0;
  for (let t = 0; t < 120000 && n < 10; t += 10) {
    s.x.sim_run(10); if (t % 1000 === 0) s.drain();
    const on = s.get(RIG.HE_CMD) > 0;
    if (on && !was) { seen = false; after = -1; }
    if ((on || after >= 0) && dark()) seen = true;
    if (!on && was) after = 0;
    if (after >= 0 && (after += 10) > 700) { n++; shown += seen; after = -1; }
    was = on;
  }
  check('Home shows every Low temp opening', n === 10 && shown === n, shown + ' of ' + n);
}

{ // The pump valve shut by STOP, a fault or Shut down is proven as in a
  // mode: a valve stuck open is F-4 within the valve switch wait, though
  // the controller is in Idle (or Off).
  const stuckAt = (end) => {
    const s = purgedBoard();
    s.stop();
    s.run(1000);
    s.start(MODE.HIGH);
    highArmed(s, 600000);
    s.set(RIG.STUCK, 1);   // XV-1 stays open
    end(s);
    return s;
  };
  let s = stuckAt(u => u.stop());
  s.run(4000);
  check('Pump valve stuck open at STOP: no alarm inside the valve switch wait', s.faults() === '' &&
        /"Idle\. Pump valve shutting"/.test(labels(s)), s.faults() + '\n' + labels(s));
  s.run(2000);
  check('Pump valve stuck open at STOP: F-4 after the valve switch wait', s.faults() === 'F-4' &&
        /F-4 Pump valve did not shut within 5 s: only the open reed closed/.test(evText(s)) && /"Open"/.test(labels(s)),
        s.faults() + '\n' + tail(evText(s)));
  s.reset();
  s.run(1000);
  check('Pump valve stuck open: once reset, not again; Idle says why starts are refused', s.faults() === '' &&
        /"Pump valve not shown shut\. Starts refused"/.test(labels(s)) && s.start(MODE.PURGE) === 224,
        s.faults() + '\n' + labels(s));
  s = stuckAt(u => u.set(RIG.PT2_FAIL, 1));
  s.run(8000);
  check('Pump valve stuck open when F-2 ends the mode: F-4 too', s.faults() === 'F-2 F-4', s.faults() + '\n' + tail(evText(s)));
  s = stuckAt(u => { u.stop(); u.run(200); u.x.sim_shut_down(); });
  s.run(6000);
  check('Pump valve stuck open at Shut down: F-4 while Off', s.off() && s.faults() === 'F-4', s.off() + ' ' + s.faults());
  const d = board();
  d.x.sim_reeds_off(1);
  d.run(500);
  d.manualPump(true);
  d.run(6000);
  d.set(RIG.STUCK, 1);
  d.manualEnd();
  d.run(10000);
  check('Pump valve stuck open, valve switches disabled: no F-4', d.faults() === '' && d.mode() === MODE.IDLE,
        d.faults() + '\n' + tail(evText(d)));
}

{ // STOP with the pump valve open: Idle says it is shutting, not that
  // starts are refused, and a start right away is taken (its first step
  // proves the valve), with the valve switches in use or disabled.
  for (const off of [false, true]) {
    const s = purgedBoard();
    if (off) { s.stop(); s.run(1000); s.x.sim_reeds_off(1); s.run(500); }
    s.stop();
    s.run(1000);
    s.start(MODE.HIGH);
    highArmed(s, 600000);
    s.stop();
    s.run(300);
    const said = labels(s);
    const r = s.start(MODE.LOW);
    s.run(8000);
    const w = off ? 'disabled' : 'in use';
    check(`STOP from High temp, switches ${w}: Idle. Pump valve shutting`, /"Idle\. Pump valve shutting"/.test(said) &&
          !/Starts refused/.test(said), said);
    check(`STOP from High temp, switches ${w}: Low temp taken at once, no fault`, r === 0 && s.mode() === MODE.LOW &&
          s.faults() === '', r + ' ' + s.why() + ' ' + s.faults() + '\n' + tail(evText(s)));
  }
}

{ // PSL-1 open under the 2 s of F-3 as Purge ends: Low temp still starts
  // (the supply is F-3's while a mode runs), and with the supply back runs
  // on without a fault.
  const s = board();
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => s.step() === 'Purge final pump', 900000, 100);
  s.until(() => s.reading(0) <= 21, 900000, 10);   // Pump to is 0.020 mb
  s.set(RIG.SUPPLY_OK, 0);
  s.until(() => s.mode() !== MODE.PURGE, 10000, 10);
  s.run(500);
  s.set(RIG.SUPPLY_OK, 1);
  s.run(5000);
  check('PSL-1 off for a moment as Purge ends: Low temp starts, no fault', s.mode() === MODE.LOW && s.purged() &&
        s.faults() === '', s.step() + ' ' + s.faults() + '\n' + tail(evText(s)));
  s.set(RIG.SUPPLY_OK, 0);
  s.run(3000);
  check('PSL-1 staying off in Low temp: F-3', s.faults() === 'F-3', s.faults());
}

{ // Valves control shows each Low temp opening of 0.1 s up, as Home does.
  const s = purgedBoard();
  s.set(RIG.P1, 4.9).set(RIG.SINK, 0.002);   // gas cooling: refills of short pulses
  open(s, 'Valves control');
  const he = () => (/Valves control \| "([^"]*)" \| [^\n]* at 344,54/.exec(labels(s)) || [])[1];   // the helium valve's state
  let was = false, after = -1, seen = false, n = 0, shown = 0;
  for (let t = 0; t < 300000 && n < 20; t += 20) {
    s.x.sim_run(20);
    const on = s.get(RIG.HE_CMD) > 0;
    if (on && !was) { seen = false; after = -1; }
    if ((on || after >= 0) && he() && he() !== 'Shut') seen = true;
    if (!on && was) after = 0;
    if (after >= 0 && (after += 20) > 700) { n++; shown += seen; after = -1; }
    was = on;
  }
  check('Valves control shows every Low temp opening', s.screen() === 'Valves control' && n === 20 && shown === n, shown + ' of ' + n);
}

{ // Diagnostics: every channel's volts by board (analog as read or written,
  // digital 24 V or 0 V), then up time, network and RS-485; no Click names.
  const s = board();
  open(s, 'Diagnostics');
  // A channel's volts: the label after its letter, tag and In or Out.
  const ch = (name, tag) => { const m = labels(s).match(new RegExp('"' + name + '"[^"]*"' + tag + '"[^"]*(?:"[\uF019\uF093]"[^"]*)?"([^"]*)"')); return m ? m[1] : '?'; };
  // In: the arrow into a tray (LV_SYMBOL_DOWNLOAD, U+F019); out: out of one (LV_SYMBOL_UPLOAD, U+F093).
  const dir = (name, tag) => { const m = labels(s).match(new RegExp('"' + name + '"[^"]*"' + tag + '"[^"]*"([\uF019\uF093])"'));
    return m ? (m[1] === '\uF019' ? 'In' : 'Out') : '-'; };
  const all = () => ['A FV-1', 'B PT-1', 'C Spare', 'D PT-3', '1 XV-1', '2 ZSC-1', '3 ZSO-1', '4 PSL-1']
    .map(x => x + ' ' + ch(...x.split(' '))).join(', ');
  let t = labels(s);
  const V = /^\d+\.\d{2} V$/;
  check('Diagnostics: the analog channels in volts, A as written, C spare', V.test(ch('D', 'PT-3')) && V.test(ch('B', 'PT-1')) &&
    ch('A', 'FV-1') === '0.00 V' && ch('C', 'Spare') === '----' && /"Analog I\/O"/.test(t), all());
  check('Diagnostics: the digital channels 24 V or 0 V (pilot off, valve shut, supply on)', ch('1', 'XV-1') === '0 V' &&
    ch('2', 'ZSC-1') === '24 V' && ch('3', 'ZSO-1') === '0 V' && ch('4', 'PSL-1') === '24 V' && /"Digital I\/O"/.test(t), all());
  const dirs = ['A FV-1', 'B PT-1', 'C Spare', 'D PT-3', '1 XV-1', '2 ZSC-1', '3 ZSO-1', '4 PSL-1'].map(x => dir(...x.split(' '))).join(' ');
  check('Diagnostics: each channel marked in or out by its symbol (C spare neither)', dirs === 'Out In - In Out In In In', dirs);
  check('Diagnostics: up time, network, RS-485 not used; no Click names', /"Up time"/.test(t) && /"Network"/.test(t) &&
    /"RS-485"[^"]*"Not used"/.test(t) && !/AD-SWIO|DIGI I|RS485 8|Click/.test(t), t);
  check('Diagnostics: fitting', !s.cstr(s.x.sim_textfit()).trim(), s.cstr(s.x.sim_textfit()));
  shot(s, 'diagnostics');
  // The pump valve opened by hand: the pilot 24 V, then the open reed.
  s.manualPump(true);
  s.run(2000);
  check('Diagnostics: the pump valve open, pilot and open reed 24 V, shut reed 0 V', ch('1', 'XV-1') === '24 V' &&
    ch('2', 'ZSC-1') === '0 V' && ch('3', 'ZSO-1') === '24 V', all());
  s.manualEnd(); s.run(2000);
  // The helium valve at 25 %: A 2.50 V.
  s.manualHelium(250); s.run(1000);
  check('Diagnostics: the helium valve at 25 %, A 2.50 V', ch('A', 'FV-1') === '2.50 V', all());
  s.manualEnd(); s.run(1000);
  s.set(RIG.SUPPLY_OK, 0).run(1000);
  check('Diagnostics: the supply switch open, 4 0 V', ch('4', 'PSL-1') === '0 V', all());
  s.set(RIG.SUPPLY_OK, 1).set(RIG.AIO_DEAD, 1).run(3000);
  check('Diagnostics: the analog I/O board not answering, B and D ---- and F-1', ch('D', 'PT-3') === '----' &&
    ch('B', 'PT-1') === '----' && s.faults() === 'F-1', all() + ' ' + s.faults());
  shot(s, 'diagnostics-aio-dead');
}

{ // Low temp settle 1.5 s from the keypad, 0.5 s refused (1 s at the
  // least): the pulses come about 1.5 s apart (factory 5 s).
  const s = purgedBoard();
  open(s, 'Mode settings');
  s.tap(220, 72, 600);   // Low temp tab
  s.tap(291, 184, 600);  // Settle
  check('Low temp Settle keypad in 0.1 s', /Low temp longest settle|Settle/.test(s.popupText()), s.popupText());
  type(s, '0.5');
  check('Low temp Settle 0.5 s refused', /Out of range/.test(s.popupText()) && s.setting(CFG.LT_SETTLE) === 50,
        s.popupText() + ' ' + s.setting(CFG.LT_SETTLE));
  s.tap(309, 131, 600);   // Cancel
  s.tap(291, 184, 600);
  type(s, '1.5');
  check('Low temp Settle 1.5 s in use', s.setting(CFG.LT_SETTLE) === 15, String(s.setting(CFG.LT_SETTLE)) + ' ' + s.popupText());
  s.set(RIG.P1, 4.9).set(RIG.SINK, 0.002);   // under the band: a refill, its last part in pulses
  const gaps = [];
  let was = s.get(RIG.HE_CMD) > 0, off = -1;
  for (let t = 0; t < 300000 && gaps.length < 8; t += 20) {
    s.x.sim_run(20);
    const on = s.get(RIG.HE_CMD) > 0;
    if (!on && was) off = t;
    if (on && !was && off >= 0) gaps.push(t - off);
    was = on;
  }
  const short = gaps.filter(g => g >= 1400 && g <= 2300).length;
  check('Low temp settle 1.5 s: pulses about 1.5 s apart', gaps.length >= 3 && short >= 3, gaps.join(' '));
}

{ // Run time: a log in the serial flash at 0x7E8000, saved every 10 min and
  // as OFF is reached after Shut down; HOURS? and System give it in 0.1 h.
  const crc32 = b => { let c = ~0; for (const x of b) { c ^= x; for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (0xEDB88320 & -(c & 1)); } return ~c >>> 0; };
  const seeded = min => {   // a blank flash with one entry: seq 1, min minutes
    const f = new Uint8Array(8 * 1024 * 1024).fill(0xff), e = Buffer.alloc(16);
    e.writeUInt32LE(1, 0); e.writeUInt32LE(min, 4); e.writeUInt32LE(0x534E5552, 8); e.writeUInt32LE(crc32(e.subarray(0, 12)), 12);
    f.set(e, 0x7E8000); return f;
  };
  const hours = s => s.cmd('HOURS?').trim();
  const card = (t, v) => (t.match(new RegExp('"' + v.replace(/\./g, '\\.') + '" \\| text (\\d+)x\\d+, box (\\d+)x')) || []);
  const fresh = load().boot(null).run(2000);
  const zero = hours(fresh);
  fresh.run(10 * 60000 + 1000);
  const ten = hours(fresh);
  const kept = load().boot(fresh.flash()).run(2000);
  check('Run time: 0.0 h on a new board, saved after 10 min and kept over a power-up',
    zero === 'HOURS 0.0 h' && ten === 'HOURS 0.1 h' && hours(kept) === 'HOURS 0.1 h', [zero, ten, hours(kept)].join());
  const s = load().boot(seeded(336 * 60)).run(2000);
  open(s, 'System');
  const sys = labels(s), rt = card(sys, '336.0'), fw = card(sys, firmwareVersion);
  check('Run time: 336.0 h on System, the firmware version beside it, both fitting',
    hours(s) === 'HOURS 336.0 h' && /"Run time, h"/.test(sys) && rt[1] && +rt[1] <= +rt[2] && fw[1] && +fw[1] <= +fw[2],
    [hours(s), rt.join(' '), fw.join(' ')].join(' / '));
  shot(s, 'system-run-time');
  check('Run time: Factory reset keeps it', s.factory() && hours(s) === 'HOURS 336.0 h', s.why() + ' ' + hours(s));
  s.run(7 * 60000);   // 7 min: no timed save yet
  const cut = load().boot(s.flash(), { reset: 2 }).run(2000);
  s.x.sim_shut_down(); s.run(5000);
  const off = s.cmd('MODE?').trim();
  const after = load().boot(s.flash(), { reset: 2 }).run(2000);
  check('Run time: a restart loses the minutes since the last save; Shut down saves them, kept over a restart',
    hours(cut) === 'HOURS 336.0 h' && off === 'MODE OFF' && hours(after) === 'HOURS 336.1 h', [hours(cut), off, hours(after)].join());
  const big = load().boot(seeded(71582788 * 60)).run(2000);
  open(big, 'System');
  const most = card(labels(big), '71582788');
  check('Run time: the largest count fits the System card, in whole hours there', hours(big) === 'HOURS 71582788.0 h' &&
    most[1] && +most[1] <= +most[2],
    hours(big) + ' ' + most.join(' '));
}

{ // W-1: a PCR 280 over its measuring range (above 1500 mb, 8.68 V) for
  // 1 s: a warning on the strip of every screen and in the events, nothing
  // latched, the mode carrying on; gone 1 s after the reading is back. A
  // fault takes the strip over it. The RPT 200 AR (PT-4) above 1200 mb, the
  // top of its range, its reading held there, a reply far over range too.
  const W = 'W-1 PT-3 over range: above 1500 mb';
  const s = board();
  s.set(RIG.P1, 1400).run(3000);
  check('W-1: none at 1400 mb', !/W-1/.test(labels(s)) && !/W-1/.test(evText(s)), tail(evText(s)));
  s.set(RIG.P1, 1600).run(600);
  const early = labels(s);
  s.run(900);
  check('W-1: PT-3 above 1500 mb for 1 s, on the strip, no fault', !/W-1/.test(early) && labels(s).includes('"' + W + '"') &&
    s.faults() === '' && /W-1 PT-3 over range: 1\d{3} mbar, measures to 1500 mbar/.test(evText(s)), labels(s) + '\n' + tail(evText(s)));
  check('W-1: not in ALARM?', s.cmd('ALARM?') === 'ALARM NONE\r\n', s.out);
  open(s, 'Gauges');
  check('W-1: on the strip of another page', labels(s).includes('"' + W + '"'), labels(s));
  s.tap(...HOME, 600);
  check('W-1: Sample change starts and runs with it', s.start(MODE.SAMPLE) === 0, s.why());
  s.run(8000);
  check('W-1: the mode carries on, the warning over its step line', s.mode() === MODE.SAMPLE && s.faults() === '' &&
    s.get(RIG.HE_CMD) > 0 && labels(s).includes('"' + W + '"') && !/"Sample change flow/.test(labels(s)), labels(s));
  s.set(RIG.P1, 1000).run(600);
  const still = labels(s).includes('"' + W + '"');
  s.run(900);
  check('W-1: gone 1 s after the reading is back in range, logged', still && !/W-1 PT-3/.test(labels(s)) &&
    /OK W-1 cleared: PT-3 back in range/.test(evText(s)) && /"Sample change flow/.test(labels(s)), labels(s) + '\n' + tail(evText(s)));
  s.stop(); s.run(3000);
  s.set(RIG.PUMP, 0).set(RIG.P2, 2000).run(1500);
  check('W-1: the pump line gauge PT-1 too', labels(s).includes('"W-1 PT-1 over range: above 1500 mb"') && s.faults() === '', labels(s));
  s.set(RIG.PT1_FAIL, 3).run(1500);
  check('W-1: both gauges over (the rig\'s 9 V), named together, no F-2', labels(s).includes('"W-1 PT-3 and PT-1 over range"') &&
    s.faults() === '' && s.reading(0) > 3000000, labels(s) + ' ' + s.reading(0));
  s.set(RIG.PT1_FAIL, 2).run(1500);
  check('W-1: a fault over it on the strip (the 10 V signal, F-2)', s.faults() === 'F-2' && /"F-2 Pressure signal lost"/.test(labels(s)) &&
    !/"W-1/.test(labels(s)), labels(s));
  s.set(RIG.PT1_FAIL, 0).set(RIG.P2, 5).set(RIG.PUMP, 1).run(3000);
  s.reset(); s.run(1000);
  // The RPT 200 AR as the sample space gauge PT-4.
  const W4 = 'W-1 PT-4 over range: above 1200 mb';
  const pt4 = () => (r.cmd('PRESSURE?').trim().split(' ')[1] || '');
  const r = board();
  open(r, 'Gauges');
  r.tap(415, 86, 600);
  if (r.popupText() === 'Sample space gauge') r.tap(181, 167, 600);
  r.run(2000);
  r.set(RIG.P1, 1100).run(2000);
  check('W-1: none for the RPT 200 AR at 1100 mb', r.cmd('GAUGE?') === 'GAUGE RPT 200 AR\r\n' && !/W-1/.test(labels(r)) &&
    !/W-1/.test(evText(r)) && Math.abs(parseFloat(pt4()) - 1100) < 15, r.out + labels(r));
  r.set(RIG.P1, 1800).run(2000);
  check('W-1: the RPT 200 AR above 1200 mb reads 1200, on the strip, no fault', labels(r).includes('"' + W4 + '"') &&
    labels(r).includes('"1200 mb"') && pt4() === '1.20E+03' && r.faults() === '' &&
    /W-1 PT-4 over range: above 1200 mbar, the top of the RPT 200's range/.test(evText(r)), pt4() + '\n' + labels(r) + '\n' + tail(evText(r)));
  r.set(RIG.P1, 1000).run(2500);
  check('W-1: the RPT 200 AR back in range, cleared', !/W-1 PT-4/.test(labels(r)) && /OK W-1 cleared: PT-4 back in range/.test(evText(r)) &&
    Math.abs(parseFloat(pt4()) - 1000) < 15, pt4() + '\n' + tail(evText(r)));
  r.set(RIG.RPT_FAIL, 5).run(2500);
  check('W-1: an RPT 200 reply far over range (999999) reads 1200, no F-2', labels(r).includes('"' + W4 + '"') &&
    labels(r).includes('"1200 mb"') && labels(r).includes('"999999"') && pt4() === '1.20E+03' && r.faults() === '' &&
    !/too wide|runs into/.test(r.cstr(r.x.sim_textfit())), pt4() + ' ' + r.faults() + '\n' + labels(r));
  shot(r, 'w1-rpt200');
  r.set(RIG.RPT_FAIL, 0).run(2500);
  check('W-1: the RPT 200 AR good replies again, cleared', !/W-1/.test(labels(r)) && r.faults() === '', labels(r));
}

{ // The RPT 200 AR on RS-485 as the sample space gauge PT-4: picked on the
  // Gauges page's Model card (Idle only), saved at once with the system
  // settings, the RS485 8 Click on; asked every 250 ms through the
  // simulated Click (rpt200.c unchanged over it). A good reply reads the
  // space; the Click's echo is passed over; no reply, a bad checksum, a
  // refusal and a garbled reply each give F-2 with the reason, reset once
  // replies are good again. The start-up waits for its first reply.
  // The list's rows: PCR 280 direct, PCR 280 via OmniControl, RPT 200 AR.
  const MODEL = [415, 86], ITEM = { omni: [181, 127], rpt: [181, 167] };
  const pick = (s, k) => { s.tap(...MODEL, 600); if (s.popupText() === 'Sample space gauge') s.tap(...ITEM[k], 600); };
  const line = (s, q) => s.cmd(q).trim();
  const pt1 = s => (line(s, 'PRESSURE?').split(' ')[1] || '');
  const s = board();
  check('RPT 200: the PCR 280 at first, the RS485 8 Click off', line(s, 'GAUGE?') === 'GAUGE PCR 280 via OmniControl' && s.get(RIG.RS_ON) === 0,
    line(s, 'GAUGE?') + ' ' + s.get(RIG.RS_ON));
  s.start(MODE.PURGE);
  open(s, 'Gauges');
  s.tap(...MODEL, 600);
  check('RPT 200: the model not changed while a mode runs', /^Go to Idle first/.test(s.popupText()) &&
    line(s, 'GAUGE?') === 'GAUGE PCR 280 via OmniControl', s.popupText());
  answer(s); s.tap(240, 136, 600);
  s.stop(); s.run(8000);
  pick(s, 'rpt');
  s.run(2000);
  const g = labels(s);
  check('RPT 200: picked in Idle, the Click on, saved at once', line(s, 'GAUGE?') === 'GAUGE RPT 200 AR' && s.get(RIG.RS_ON) === 1 &&
    /IO Sample space gauge PT-4: RPT 200 AR \(screen\)/.test(evText(s)) && /CFG System settings saved/.test(evText(s)),
    line(s, 'GAUGE?') + '\n' + tail(evText(s)));
  const p = parseFloat(pt1(s)), room = s.get(RIG.P1);
  check('RPT 200: a good reply reads the sample space', Math.abs(p - room) / room < 0.01 && s.faults() === '', p + ' ' + room);
  check('RPT 200: Gauges shows the model and the reply\'s data, fitting', /"RPT 200"/.test(g) && /"\d{6}"/.test(g) &&
    !/too wide|runs into/.test(s.cstr(s.x.sim_textfit())), g);
  shot(s, 'gauges-rpt200');
  const a0 = s.get(RIG.RPT_ASKED);
  s.run(10000);
  const asked = s.get(RIG.RPT_ASKED) - a0;
  check('RPT 200: asked every 250 ms', asked >= 38 && asked <= 41, String(asked));
  s.set(RIG.RPT_ECHO, 1).run(5000);
  check('RPT 200: the Click\'s echo passed over', s.faults() === '' && Math.abs(parseFloat(pt1(s)) - s.get(RIG.P1)) / s.get(RIG.P1) < 0.01,
    s.faults() + ' ' + pt1(s));
  s.set(RIG.RPT_ECHO, 0);
  s.set(RIG.PT1_FAIL, 1).run(3000);
  check('RPT 200: channel D unplugged is no fault', s.faults() === '', s.faults());
  s.set(RIG.PT1_FAIL, 0);
  for (const [f, why] of [[1, 'no reply'], [2, 'bad checksum'], [3, 'refused \\(NO_DEF\\)'], [4, 'garbled reply']]) {
    s.set(RIG.RPT_FAIL, f);
    const t = s.until(() => s.faults() !== '', 4000, 50);
    const al = line(s, 'ALARM?');
    check('RPT 200 ' + why.replace(/\\/g, '') + ': F-2 about 1.75 s after the last good reply, with the reason',
      s.faults() === 'F-2' && t >= 1400 && t <= 2100 && new RegExp('^ALARM F-2,0,PT-4 signal lost: RPT 200 ' + why + '$').test(al),
      t + ' ' + al);
    check('RPT 200 ' + why.replace(/\\/g, '') + ': not reset while it lasts', /^ERR 210/.test(line(s, 'ALARM RESET')) && s.faults() === 'F-2',
      s.out);
    if (f === 3) {   // the fault detail from the strip, its cause fitting
      s.tap(100, 240, 600);
      const fd = labels(s), fit = s.cstr(s.x.sim_textfit());
      check('RPT 200: the fault detail names the reason, fitting', /PT-4 signal lost: RPT 200 refused \(NO_DEF\)"/.test(fd) && !/too wide|runs into/.test(fit),
        fit || fd);
      shot(s, 'fault-rpt200');
      s.tap(298, 240, 600);
    }
    s.set(RIG.RPT_FAIL, 0).run(1000);
    check('RPT 200 ' + why.replace(/\\/g, '') + ': reset once replies are good', line(s, 'ALARM RESET') === '' && s.faults() === '', s.out);
  }
  s.tap(...HOME, 600);
  open(s, 'Diagnostics');
  const d = labels(s);
  check('RPT 200: Diagnostics shows RS-485 OK, channel D off, fitting', /"RS-485"[^"]*"OK"/.test(d) && /"D"[^"]*"PT-3"[^"]*"\uF019"[^"]*"Off"/.test(d) &&
    !/too wide|runs into/.test(s.cstr(s.x.sim_textfit())), d);
  s.set(RIG.RPT_FAIL, 1).run(2000);
  check('RPT 200: Diagnostics, no reply in red words', /"RS-485"[^"]*"No reply"/.test(labels(s)), labels(s));
  s.set(RIG.RPT_FAIL, 0).run(1500);
  s.cmd('ALARM RESET');
  s.tap(...HOME, 600);
  s.set(RIG.LEAK, 0).set(RIG.P1, 1e-6).run(2000);
  check('RPT 200: under range reads the floor, 1E-4 mbar', pt1(s) === '1.00E-04' && s.faults() === '', pt1(s) + ' ' + s.faults());
  s.set(RIG.P1, 1000).set(RIG.LEAK, 2e-4).run(1000);
  const r = load().boot(s.flash()).run(3000);
  check('RPT 200: kept over a power cycle, read at once', line(r, 'GAUGE?') === 'GAUGE RPT 200 AR' && r.get(RIG.RS_ON) === 1 &&
    r.faults() === '' && parseFloat(pt1(r)) > 900 && /Sample space gauge PT-4: RPT 200 AR \(settings loaded\)/.test(evText(r)),
    line(r, 'GAUGE?') + ' ' + r.faults() + '\n' + tail(evText(r)));
  check('RPT 200: Factory reset keeps it', r.factory() && line(r, 'GAUGE?') === 'GAUGE RPT 200 AR', r.why());
  // The start-up waits for its first good reply: one 3 s late is no fault.
  const late = load().boot(r.flash(), { rig: { [RIG.RPT_FAIL]: 1 } }).run(3000);
  late.set(RIG.RPT_FAIL, 0).run(3000);
  check('RPT 200 slow to answer at power-up: the wait holds for it, no F-2', late.faults() === '' && parseFloat(pt1(late)) > 900 &&
    /IO Both I\/O boards and the RPT 200 answering, 3\.\d s after start-up/.test(evText(late)), late.faults() + ' ' + pt1(late) + '\n' + tail(evText(late)));
  const never = load().boot(r.flash(), { rig: { [RIG.RPT_FAIL]: 1 } }).run(8000);
  const nf = never.faults();
  const t = never.until(() => never.faults() !== '', 6000, 100);
  check('RPT 200 never answering: F-2 only once the 10 s wait is over, with the reason', nf === '' && never.faults() === 'F-2' && t >= 0 &&
    /IO RPT 200 \(RS-485, mikroBUS 2\) no reply at start-up/.test(evText(never)), nf + ' ' + never.faults() + '\n' + tail(evText(never)));
  // Back to the PCR 280: the Click off, channel D read again.
  open(r, 'Gauges');
  pick(r, 'omni');
  r.run(2000);
  check('RPT 200: back to the PCR 280, the Click off', line(r, 'GAUGE?') === 'GAUGE PCR 280 via OmniControl' && r.get(RIG.RS_ON) === 0 && r.faults() === '' &&
    parseFloat(pt1(r)) > 900, line(r, 'GAUGE?') + ' ' + r.get(RIG.RS_ON) + ' ' + r.faults());
}

{ // A PCR 280 plugged straight into the rear DIN socket as PT-2, on the
  // AD-SWIO's channel C: first in the Gauges page's list (Idle only),
  // saved at once. The AD-SWIO then converts C in place of D; a gauge on
  // the other input is no reading (F-2), reset once the choice matches.
  const MODEL = [415, 86], ITEM = [[181, 87], [181, 127], [181, 167]];   // direct, OmniControl, RPT 200 AR
  const pick = (s, i) => { s.tap(...MODEL, 600); if (s.popupText() === 'Sample space gauge') s.tap(...ITEM[i], 600); };
  const line = (s, q) => s.cmd(q).trim();
  const pt1 = s => (line(s, 'PRESSURE?').split(' ')[1] || '');
  const ch = (s, name, tag) => { const m = labels(s).match(new RegExp('"' + name + '"[^"]*"' + tag + '"[^"]*(?:"[\uF019\uF093]"[^"]*)?"([^"]*)"')); return m ? m[1] : '?'; };
  // A list row's colour at y (x 300): the picked one dark, 0x3E4C59.
  const sel = (s, y) => { const c = new Uint16Array(s.x.memory.buffer, s.x.sim_fb(), 480 * 272)[y * 480 + 300];
    return [(c >> 11) << 3, ((c >> 5) & 63) << 2, (c & 31) << 3].join(','); };
  const s = board();
  open(s, 'Gauges');
  s.tap(...MODEL, 600);
  const list = labels(s);
  check('PCR 280 direct: first in the list, OmniControl picked', /"PCR 280 direct"[^"]*"PCR 280 via OmniControl"[^"]*"RPT 200 AR on RS-485"/.test(list) &&
    sel(s, 140) === '56,76,88' &&
    !/too wide|runs into/.test(s.cstr(s.x.sim_textfit())), list);
  shot(s, 'gauges-pick');
  s.tap(...ITEM[0], 600);
  s.run(2000);
  const g = labels(s);
  check('PCR 280 direct: picked in Idle, channel C read, saved at once', line(s, 'GAUGE?') === 'GAUGE PCR 280 direct' &&
    s.get(RIG.P1_D) === 1 && s.get(RIG.RS_ON) === 0 && s.faults() === '' && parseFloat(pt1(s)) > 900 &&
    /IO Sample space gauge PT-2: PCR 280 direct \(screen\)/.test(evText(s)) && /CFG System settings saved/.test(evText(s)),
    line(s, 'GAUGE?') + ' ' + s.get(RIG.P1_D) + ' ' + s.faults() + '\n' + tail(evText(s)));
  check('PCR 280 direct: Gauges says Direct, PCR 280 and its volts, fitting', /"Direct"[^"]*"PCR 280"[^"]*"8\.\d{3} V"/.test(g) &&
    !/too wide|runs into/.test(s.cstr(s.x.sim_textfit())), g);
  shot(s, 'gauges-direct');
  s.tap(...HOME, 600);
  open(s, 'Diagnostics');
  check('PCR 280 direct: Diagnostics C is PT-2 In with its volts, D off, fitting', /^\d\.\d{2} V$/.test(ch(s, 'C', 'PT-2')) &&
    ch(s, 'D', 'PT-3') === 'Off' && /"C"[^"]*"PT-2"[^"]*"\uF019"/.test(labels(s)) && !/too wide|runs into/.test(s.cstr(s.x.sim_textfit())),
    'C ' + ch(s, 'C', 'PT-2') + ', D ' + ch(s, 'D', 'PT-3'));
  shot(s, 'diagnostics-direct');
  // The gauge left on J1 with C picked: 0 V on C, F-2.
  s.set(RIG.PT1_PLUG, 1);
  const t = s.until(() => s.faults() !== '', 3000, 50);
  check('PCR 280 direct: nothing on C is F-2 after 1 s', s.faults() === 'F-2' && t >= 900 && t <= 1300 &&
    /^ALARM F-2,0,PT-2 signal lost: 0\.00 V$/.test(line(s, 'ALARM?')), t + ' ' + line(s, 'ALARM?'));
  s.tap(...HOME, 600);
  open(s, 'Gauges');
  pick(s, 1);
  s.run(1500);
  check('PCR 280 via OmniControl picked: channel D read again, F-2 reset', line(s, 'GAUGE?') === 'GAUGE PCR 280 via OmniControl' &&
    s.get(RIG.P1_D) === 0 && line(s, 'ALARM RESET') === '' && s.faults() === '' && parseFloat(pt1(s)) > 900 && /"OmniControl"[^"]*"PCR 280"/.test(labels(s)),
    line(s, 'GAUGE?') + ' ' + s.get(RIG.P1_D) + ' ' + s.faults());
  // The gauge on the rear socket only: D reads 0 V until C is picked.
  s.set(RIG.PT1_PLUG, 2);
  s.until(() => s.faults() !== '', 3000, 50);
  check('PCR 280 on the rear socket, OmniControl picked: F-2', s.faults() === 'F-2', s.faults());
  pick(s, 0);
  s.run(1500);
  check('PCR 280 on the rear socket, Direct picked: read, F-2 reset', line(s, 'ALARM RESET') === '' && s.faults() === '' && parseFloat(pt1(s)) > 900,
    s.faults() + ' ' + pt1(s));
  const r = load().boot(s.flash(), { rig: { [RIG.PT1_PLUG]: 2 } }).run(3000);
  check('PCR 280 direct: kept over a power cycle, read at once, no F-2', line(r, 'GAUGE?') === 'GAUGE PCR 280 direct' && r.get(RIG.P1_D) === 1 &&
    r.faults() === '' && parseFloat(pt1(r)) > 900 && /Sample space gauge PT-2: PCR 280 direct \(settings loaded\)/.test(evText(r)),
    line(r, 'GAUGE?') + ' ' + r.faults() + '\n' + tail(evText(r)));
  check('PCR 280 direct: Factory reset keeps it', r.factory() && line(r, 'GAUGE?') === 'GAUGE PCR 280 direct', r.why());
  // A pump-down read on C: Purge runs as on D.
  if (r.start(MODE.PURGE)) throw new Error('Purge refused: ' + r.why());
  r.until(() => r.get(RIG.P1) < 0.05, 300000, 500);
  check('PCR 280 direct: a Purge pump-down read on C, no fault', r.faults() === '' && parseFloat(pt1(r)) < 0.1, r.faults() + ' ' + pt1(r));
}

console.log(failed ? failed + ' failed' : 'all passed');
process.exit(failed ? 1 : 0);
