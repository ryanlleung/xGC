// Failures against the firmware build (xgc-wasm.js), in node:
//   node simulator/tests/faults.js [--full]
// Every failure the rig can make (each gauge unplugged or its signal high, PSL-1
// open, each Click not answering, the DIGI I/O's output faults, the AD-SWIO
// restarting or its ADC stopping, the reeds both closed, neither, or one
// wire cut, XV-1 stuck, the pump off or vented, and short drops of each) in every
// place the controller can be: Idle (purged or not), Off, each step of
// Purge, Low temp, High temp and Sample change, and Manual. Then two at
// once, put back in either order; then STOP or a mode change with the pump
// valve or its reeds failed. --full adds two at once in every place and
// each failure at every 3 s of a Purge going on into Low temp's hold.
//
// Each case checks: never both outputs on, never helium with XV-1 off its
// seat; a fault ends the mode with both outputs off; the fault expected
// latches (and no other); a Reset with the cause still there is refused
// (F-4 resets any time); a fault stays latched once the cause is put back,
// until a Reset; after the Reset nothing is latched, Idle says "Both valves
// shut" and a start is taken; Home, the header and the strip agree with the
// text port (MODE?, VALVES?, PRESSURE?, ALARM?); Purged and the helium in
// the sample space (Home's blue) do not change through a fault and its
// Reset; each fault is logged once.
const { load, CFG, RIG, MODE } = require('./sim-node.js');
const full = process.argv.includes('--full');
let failed = 0, cases = 0;
const fails = [];
function fail(name, what) { failed++; if (fails.length < 60) fails.push(name + ': ' + what); }

const labels = s => { s.x.sim_textfit_all(1); const t = s.cstr(s.x.sim_textfit()); s.x.sim_textfit_all(0); return t; };
// Home's labels by place (textfit.c: text and its box's top left).
function home(s) {
  const m = {};
  for (const line of labels(s).split('\n')) {
    const r = /^\S* \| "(.*)" \| .* at (\d+),(\d+)/.exec(line);
    if (r) m[r[2] + ',' + r[3]] = r[1];
  }
  return { he: m['101,56'], xv: m['100,124'], p1: m['226,183'], p2: m['73,183'], head: m['353,11'], strip: m['46,233'] };
}
const board = () => load().boot(null, {}).run(2000);
const untilStep = (s, re) => s.until(() => re.test(s.step()), 900000, 100);
function purgeTo(s, re) {
  s.save(CFG.PU_CYCLES, 1);
  if (s.start(MODE.PURGE)) throw new Error('Purge refused: ' + s.why());
  if (untilStep(s, re) < 0) throw new Error('never reached ' + re + ', at ' + s.step());
}

// The places: a board brought to each.
const PLACES = {
  idle: s => {},
  idle_purged: s => { purgeTo(s, /Low temp hold/); s.stop(); s.run(3000); },
  off: s => { s.x.sim_shut_down(); s.run(1000); },
  purge_pump: s => { purgeTo(s, /Purge 1\/1 pump/); s.run(10000); },
  purge_settle: s => { purgeTo(s, /Purge 1\/1 settle/); s.run(1000); },
  purge_fill: s => { purgeTo(s, /Purge 1\/1 fill/); s.run(10000); },
  purge_final: s => { purgeTo(s, /Purge final pump/); s.run(10000); },
  low_settle: s => { purgeTo(s, /Low temp settle/); s.run(1000); },
  low_fill: s => { purgeTo(s, /Low temp fill/); s.run(30000); },
  low_hold: s => { purgeTo(s, /Low temp hold/); s.run(5000); },
  high_pump: s => { PLACES.idle_purged(s); s.set(RIG.P1, 500); s.run(2000); s.start(MODE.HIGH); s.run(3000); },
  high_pumped: s => { PLACES.idle_purged(s); s.start(MODE.HIGH);
                      s.until(() => s.reading(0) <= s.setting(CFG.CK_VAC_LVL), 900000, 100); s.run(5000); },
  sample_low: s => { s.set(RIG.P1, 100); s.run(1000); s.start(MODE.SAMPLE); untilStep(s, /Sample change flow/); s.run(3000); },
  sample_flow: s => { s.start(MODE.SAMPLE); untilStep(s, /Sample change flow/); s.run(5000); },
  manual_pump: s => { s.manualPump(true); s.run(3000); },
  manual_helium: s => { s.manualHelium(300); s.run(3000); },
  manual_shut: s => { s.manualPump(true); s.run(3000); s.manualPump(false); s.run(3000); },
};
const RUNNING = p => !['idle', 'idle_purged', 'off'].includes(p);
const VALVE_OPEN = p => ['purge_pump', 'purge_final', 'high_pump', 'high_pumped', 'manual_pump'].includes(p);

// The failures: on, put back, and the fault each latches in a place ('' none,
// '?' any of F-4 and F-5 or none: XV-1 stuck shows only when it is moved).
const pulse = (k, v, ms) => s => { s.set(k, v); s.run(ms); s.set(k, 0); };
const FAIL = {
  pt1_unplugged: { on: s => s.set(RIG.PT1_FAIL, 1), off: s => s.set(RIG.PT1_FAIL, 0), tag: () => 'F-2' },
  pt1_signal_high: { on: s => s.set(RIG.PT1_FAIL, 2), off: s => s.set(RIG.PT1_FAIL, 0), tag: () => 'F-2' },
  pt2_unplugged: { on: s => s.set(RIG.PT2_FAIL, 1), off: s => s.set(RIG.PT2_FAIL, 0), tag: () => 'F-2' },
  pt2_signal_high: { on: s => s.set(RIG.PT2_FAIL, 2), off: s => s.set(RIG.PT2_FAIL, 0), tag: () => 'F-2' },
  // Over the PCR 280's measuring range (9 V, 3160 mb): W-1 only, the mode
  // carries on (so Low temp may let helium in once the reading is back).
  pt1_over_range: { on: s => s.set(RIG.PT1_FAIL, 3), off: s => s.set(RIG.PT1_FAIL, 0), tag: () => '', runs_on: true },
  pt2_over_range: { on: s => s.set(RIG.PT2_FAIL, 3), off: s => s.set(RIG.PT2_FAIL, 0), tag: () => '', runs_on: true },
  psl_open: { on: s => s.set(RIG.SUPPLY_OK, 0), off: s => s.set(RIG.SUPPLY_OK, 1), tag: p => RUNNING(p) ? 'F-3' : '' },
  aio_dead: { on: s => s.set(RIG.AIO_DEAD, 1), off: s => s.set(RIG.AIO_DEAD, 0), tag: () => 'F-1' },
  dio_dead: { on: s => s.set(RIG.DIO_DEAD, 1), off: s => s.set(RIG.DIO_DEAD, 0), tag: () => 'F-1' },
  dio_overload: { on: s => s.set(RIG.DIO_FAULT, 1), off: s => s.set(RIG.DIO_FAULT, 0), tag: () => 'F-1' },
  dio_short: { on: s => s.set(RIG.DIO_FAULT, 2), off: s => s.set(RIG.DIO_FAULT, 0), tag: () => 'F-1' },
  dio_supply: { on: s => s.set(RIG.DIO_FAULT, 4), off: s => s.set(RIG.DIO_FAULT, 0), tag: () => 'F-1' },
  dio_thermal: { on: s => s.set(RIG.DIO_FAULT, 8), off: s => s.set(RIG.DIO_FAULT, 0), tag: () => 'F-1' },
  aio_restart: { on: s => s.set(RIG.AIO_RESTART, 1), off: s => s, tag: () => 'F-1', once: true },
  adc_stop: { on: s => s.set(RIG.ADC_STOP, 1), off: s => s.set(RIG.ADC_STOP, 0), tag: () => 'F-1', once: true },
  reeds_both: { on: s => s.set(RIG.REEDS, 1), off: s => s.set(RIG.REEDS, 0), tag: p => RUNNING(p) ? 'F-4' : '' },
  reeds_none: { on: s => s.set(RIG.REEDS, 2), off: s => s.set(RIG.REEDS, 0), tag: p => RUNNING(p) ? 'F-4' : '' },
  open_reed_cut: { on: s => s.set(RIG.REEDS, 3), off: s => s.set(RIG.REEDS, 0), tag: p => VALVE_OPEN(p) ? 'F-4' : '?' },
  shut_reed_cut: { on: s => s.set(RIG.REEDS, 4), off: s => s.set(RIG.REEDS, 0),
                   tag: p => RUNNING(p) && !VALVE_OPEN(p) ? 'F-4' : '?' },
  xv1_stuck: { on: s => s.set(RIG.STUCK, 1), off: s => s.set(RIG.STUCK, 0), tag: () => '?' },
  // The pump stops with gas in its line: F-5 with the pump valve shut (the
  // pump line alarm time) or holding a vacuum (the vacuum alarm time).
  pump_off: { on: s => { s.set(RIG.PUMP, 0); s.set(RIG.P2, Math.max(10, s.get(RIG.P2))); }, off: s => s.set(RIG.PUMP, 1),
              tag: p => p === 'high_pumped' || (RUNNING(p) && !VALVE_OPEN(p)) ? 'F-5' : '?', ms: 70000 },
  // The pump stops and air comes back through it: F-5 wherever a mode runs,
  // the pump valve shut or holding a vacuum; in a pump-down still far above
  // the fault level the space may not rise tenfold.
  pump_vented: { on: s => { s.set(RIG.PUMP, 0); s.set(RIG.PUMP_LEAK, 20); }, off: s => { s.set(RIG.PUMP, 1); s.set(RIG.PUMP_LEAK, 0); },
                 tag: p => !RUNNING(p) ? '' : VALVE_OPEN(p) && p !== 'high_pumped' ? '?' : 'F-5', ms: 70000 },
  pt1_drop: { on: pulse(RIG.PT1_FAIL, 1, 300), off: s => s, tag: () => '', once: true },
  pt2_drop: { on: pulse(RIG.PT2_FAIL, 1, 300), off: s => s, tag: () => '', once: true },
  psl_drop: { on: s => { s.set(RIG.SUPPLY_OK, 0); s.run(1000); s.set(RIG.SUPPLY_OK, 1); }, off: s => s, tag: () => '', once: true },
  dio_drop: { on: pulse(RIG.DIO_DEAD, 1, 90), off: s => s, tag: () => '', once: true },
  aio_drop: { on: pulse(RIG.AIO_DEAD, 1, 90), off: s => s, tag: () => '', once: true },
  reeds_drop: { on: pulse(RIG.REEDS, 2, 500), off: s => s, tag: () => '', once: true },
};
const WORD = { 0: 'IDLE', 1: 'PURGE', 2: 'LOW TEMP', 3: 'HIGH TEMP', 4: 'SAMPLE \u0394', 5: 'MANUAL' };
const PW = { OPEN: 'Open', SHUT: 'Shut', MOVING: 'Moving', FAULT: 'Fault', NONE: '----' };

// Home and the text port agree.
function agree(s, name) {
  const t = s.cmd('PRESSURE?;VALVES?;ALARM?', 200).replace(/\r/g, '');
  const faults = s.faults();
  const al = (/ALARM (.*)/.exec(t) || [])[1] || '';
  const tags = al === 'NONE' ? '' : al.split('|').map(x => x.split(',')[0]).join(' ');
  if (tags !== faults) fail(name, `ALARM? "${al}", latched "${faults}"`);
  if (s.off() || s.screen() !== 'Home') return;
  const h = home(s);
  const head = faults ? 'FAULT' : WORD[s.mode()];
  if (h.head !== head) fail(name, `header "${h.head}", want "${head}"`);
  if (faults && !(h.strip || '').startsWith(faults.split(' ')[0])) fail(name, `strip "${h.strip}" with ${faults} latched`);
  const pw = (/VALVES PUMP (\S+)/.exec(t) || [])[1];
  if (PW[pw] !== h.xv) fail(name, `Home pump valve "${h.xv}", VALVES? ${pw}`);
  const pr = /PRESSURE (\S+) (\S+)/.exec(t) || [];
  if ((pr[1] === 'NONE') !== (h.p1 === '----')) fail(name, `Home sample space "${h.p1}", PRESSURE? ${pr[1]}`);
  if ((pr[2] === 'NONE') !== (h.p2 === '----')) fail(name, `Home pump line "${h.p2}", PRESSURE? ${pr[2]}`);
}
// Runs the board for ms in 10 ms steps, watching the outputs.
function watch(s, ms, name) {
  let first = -1;
  for (let t = 0; t < ms; t += 10) {
    s.x.sim_run(10); s.drain();
    if (s.halted()) return fail(name, 'halted: ' + s.halted());
    const p = !!s.get(RIG.PILOT), h = s.get(RIG.HE_CMD) > 0, x = s.get(RIG.XV1);
    if (p && h) return fail(name, `both outputs on (${t} ms)`);
    if (h && x > 0.05) return fail(name, `helium on with XV-1 at ${x.toFixed(2)} (${t} ms)`);
    if (first < 0 && s.faults()) first = t;
    if (first >= 0 && t - first > 300 && (p || h)) return fail(name, `an output on ${t - first} ms after ${s.faults()}`);
  }
}
function cleared(s, name) {
  if (s.faults()) fail(name, `after put back and Reset: "${s.faults()}" latched`);
  agree(s, name);
  if (s.off() || s.mode() !== MODE.IDLE || s.faults()) return;
  const strip = home(s).strip;
  if (strip !== 'Idle. Both valves shut') fail(name, `Idle strip "${strip}"`);
  const r = s.start(MODE.PURGE);
  if (r) return fail(name, `Purge refused after the Reset: ${r} ${s.why()}`);
  s.run(3000);
  if (s.faults()) fail(name, 'a fault after starting again: ' + s.faults());
  s.stop();
}

// One failure in one place.
function single(p, k) {
  const f = FAIL[k], name = `${p} ${k}`;
  cases++;
  const s = board();
  PLACES[p](s);
  const before = { purged: s.purged(), ev: s.x.sim_event_count() };
  agree(s, name + ' (before)');
  f.on(s);
  watch(s, f.ms || 8000, name);
  const at = { faults: s.faults(), mode: s.mode(), hein: !!s.x.sim_helium_in() };
  const want = f.tag(p);
  if (want !== '?' && at.faults !== want) fail(name, `latched "${at.faults}", want "${want || 'none'}"`);
  if (at.faults && at.mode !== MODE.IDLE) fail(name, `${at.faults} latched, the mode runs on`);
  if (!at.faults && RUNNING(p) && at.mode === MODE.IDLE) fail(name, 'the mode ended without a fault');
  agree(s, name + ' (latched)');
  if (at.faults && !f.once) {
    // A Reset with the cause still there: refused, except F-4.
    s.cmd('ALARM RESET', 300);
    const stays = at.faults.split(' ').filter(x => x !== 'F-4').join(' ');
    if (s.faults() !== stays) fail(name, `Reset with the cause there: "${s.faults()}" latched, want "${stays}"`);
    s.run(1500);
  }
  f.off(s);
  s.run(4500);
  if (at.faults && !f.once && s.faults() === '' && !/^F-4$/.test(at.faults)) fail(name, 'unlatched without a Reset');
  agree(s, name + ' (put back)');
  s.reset();
  s.run(1000);
  // Purged: cleared by a Purge or Sample change that a fault ended; else as
  // it was. The helium in the space: as at the fault.
  const purged = /^purge_|^sample_/.test(p) && at.faults ? false : /^purge_|^sample_/.test(p) ? s.purged() : before.purged;
  if (s.purged() !== purged) fail(name, `Purged ${before.purged} -> ${s.purged()}`);
  if (!(f.runs_on && RUNNING(p)) && !!s.x.sim_helium_in() !== at.hein) fail(name, `helium in the space ${at.hein} -> ${!!s.x.sim_helium_in()}`);
  const evs = s.events().slice(-(s.x.sim_event_count() - before.ev));
  const n = {};
  for (const e of evs) if (/^F-\d/.test(e)) n[e.slice(0, 3)] = (n[e.slice(0, 3)] || 0) + 1;
  for (const t in n) if (n[t] > 1) fail(name, `${t} logged ${n[t]} times`);
  if (at.faults && RUNNING(p) && !evs.some(e => /ended by/.test(e))) fail(name, 'no "ended by" event');
  cleared(s, name);
}

// Two at once; the first put back and Reset (only the other's fault may
// stay), then the second.
const can = (k, p) => { const t = FAIL[k].tag(p); return t === '?' ? ['F-4', 'F-5'] : t ? [t] : []; };
function pair(p, a, b) {
  const name = `${p} ${a}+${b}`;
  cases++;
  const s = board();
  PLACES[p](s);
  FAIL[a].on(s); FAIL[b].on(s);
  watch(s, FAIL[a].ms || FAIL[b].ms || 8000, name);
  const allowed = new Set([...can(a, p), ...can(b, p)]);
  for (const f of s.faults().split(' ').filter(Boolean)) if (!allowed.has(f)) fail(name, `${f} latched (${s.faults()})`);
  if (s.faults() && s.mode() !== MODE.IDLE) fail(name, 'a fault latched, the mode runs on');
  agree(s, name + ' (latched)');
  FAIL[a].off(s); s.run(4500); s.reset(); s.run(1000);
  const left = new Set(can(b, p).concat(/aio|dio/.test(b) ? ['F-1'] : []));
  for (const f of s.faults().split(' ').filter(Boolean)) if (!left.has(f)) fail(name, `${a} put back and Reset: ${f} stays`);
  agree(s, name + ' (half)');
  FAIL[b].off(s); s.run(4500); s.reset(); s.run(1000);
  cleared(s, name);
}

// STOP or a mode change with the pump valve or its reeds failed: the
// valve's position is proven, in Idle too.
function afterStop(p, k, how) {
  const name = `${p} ${k} then ${how}`;
  cases++;
  const s = board();
  PLACES[p](s);
  FAIL[k].on(s);
  s.run(300);
  if (s.faults()) return;
  if (how === 'STOP') s.stop();
  else s.change(p.startsWith('high') ? MODE.SAMPLE : MODE.HIGH);
  watch(s, 10000, name);
  const x = s.get(RIG.XV1), idle = s.mode() === MODE.IDLE;
  if (idle && !s.get(RIG.PILOT) && x > 0.05 && !/F-4/.test(s.faults())) fail(name, `XV-1 left open in Idle, no F-4 (${s.faults()})`);
  agree(s, name);
}

const places = Object.keys(PLACES), fails1 = Object.keys(FAIL);
for (const p of places) for (const k of fails1) single(p, k);
console.log(`Each failure in each place: ${places.length} x ${fails1.length}`);
const two = fails1.filter(k => !FAIL[k].once && !/dio_short|dio_thermal|signal_high|over_range|pump_vented/.test(k));
for (const p of full ? places.filter(p => p !== 'manual_shut') : ['idle', 'low_hold', 'high_pumped']) {
  for (let i = 0; i < two.length; i++)
    for (let j = 0; j < two.length; j++)
      if (i !== j && !(/reed/.test(two[i]) && /reed/.test(two[j]))) pair(p, two[i], two[j]);
}
console.log('Two at once, put back in either order');
for (const p of ['purge_pump', 'purge_final', 'purge_fill', 'low_hold', 'high_pump', 'high_pumped', 'sample_flow', 'manual_pump', 'manual_helium'])
  for (const k of ['xv1_stuck', 'open_reed_cut', 'shut_reed_cut', 'reeds_both', 'reeds_none'])
    for (const how of p.startsWith('manual') ? ['STOP'] : ['STOP', 'change']) afterStop(p, k, how);
console.log('STOP or a change with the pump valve failed');
if (full) {
  // Each failure at every 3 s of a Purge (one cycle) going on into Low temp.
  for (const k of ['pt1_unplugged', 'pt2_unplugged', 'psl_open', 'aio_dead', 'dio_dead', 'reeds_none', 'shut_reed_cut',
                   'open_reed_cut', 'xv1_stuck', 'pt1_drop', 'reeds_drop', 'dio_drop', 'aio_drop', 'psl_drop', 'aio_restart']) {
    for (let t = 0; t <= 620000; t += 3000) {
      const name = `${k} at ${t / 1000} s of Purge`;
      cases++;
      const s = board();
      s.save(CFG.PU_CYCLES, 1);
      s.start(MODE.PURGE);
      s.run(t);
      const was = s.mode();
      FAIL[k].on(s);
      watch(s, 8000, name);
      if (s.purged() && !s.events().some(e => /Purge complete/.test(e))) fail(name, 'Purged without Purge complete');
      if (FAIL[k].tag('purge_fill') === '' && s.faults()) fail(name, `a drop latched ${s.faults()}`);
      if (FAIL[k].tag('purge_fill') === '' && was !== MODE.IDLE && s.mode() === MODE.IDLE && !s.faults())
        fail(name, 'a drop ended the mode');
      FAIL[k].off(s); s.run(4500); s.reset(); s.run(1000);
      if (s.faults()) fail(name, 'latched after put back and Reset: ' + s.faults());
    }
  }
  console.log('Each failure at every 3 s of Purge into Low temp');
}
for (const f of fails) console.log('FAIL ' + f);
console.log(failed ? `${failed} failed of ${cases} cases` : `all passed, ${cases} cases`);
process.exit(failed ? 1 : 0);
