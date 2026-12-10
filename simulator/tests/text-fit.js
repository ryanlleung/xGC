// Text fit check: lists every label whose text does not fit its box, is
// cut by its card or button, or runs into the label or object beside it
// (simulator/wasm/textfit.c), on:
//  - every screen, popup and keypad reached by tapping, breadth first, from
//    a few starting states (Idle, dark mode, a mode running, faults) and
//    with the largest and smallest value of every setting;
//  - every message and question the firmware can show, from the source
//    (refusal reasons, notes, questions) and with long values filled in.
//   node simulator/tests/text-fit.js [--depth N] [--verbose]
// Exits 1 if anything does not fit.
const { load, CFG, CFG_N, RIG, MODE } = require('./sim-node.js');
const fs = require('fs'), path = require('path');
const argv = process.argv;
const maxDepth = argv.includes('--depth') ? +argv[argv.indexOf('--depth') + 1] : 6;
const verbose = argv.includes('--verbose');
const SRC = path.join(__dirname, '../../firmware');

function cstr(s, p) {
  const m = new Uint8Array(s.x.memory.buffer); let e = p;
  while (m[e]) e++;
  return Buffer.from(m.subarray(p, e)).toString();
}
function put(s, text) {
  const b = Buffer.from(text + '\0');
  new Uint8Array(s.x.memory.buffer, s.x.sim_text_buf(), b.length).set(b);
}
const snap = s => new Uint8Array(s.x.memory.buffer).slice();
const restore = (s, m) => new Uint8Array(s.x.memory.buffer).set(m);

const found = new Map();   // problem -> the first place it showed
let states = 0, shown = 0;

function record(s, where) {
  for (const line of cstr(s, s.x.sim_textfit()).split('\n')) {
    if (!line) continue;
    // One problem on many screens, or with numbers that move (pressure,
    // time, the box's place), is one line: keep the first.
    const key = line.split(' | ').slice(1).join(' | ').replace(/(?<![A-Za-z-])\d+(\.\d+)?/g, '#');
    if (!found.has(key)) found.set(key, { line, where });
  }
}

// A keypad (its Set key, 71 x 96, at 309,209):
// the longest entry, then Set with it and with 0, for the field and the
// refusal lines.
const KEY_9 = [173, 131], KEY_0 = [237, 183], KEY_SET = [309, 209];
const keypads = new Set();
function keypad(s, where, clicks) {
  if (!clicks.includes(KEY_SET.join(',') + ',71,96')) return;
  const id = cstr(s, s.x.sim_screen()) + '|' + cstr(s, s.x.sim_popup_text());
  if (keypads.has(id)) return;
  keypads.add(id);
  const m = snap(s);
  for (let i = 0; i < 12; i++) s.tap(...KEY_9, 200);
  record(s, where + ' > 999999999999');
  s.tap(...KEY_SET, 600);
  record(s, where + ' > 999999999999 > Set');
  restore(s, m);
  s.tap(...KEY_0, 200); s.tap(...KEY_SET, 600);
  record(s, where + ' > 0 > Set');
  restore(s, m);
}

// Breadth first, so each screen is opened by its shortest path; each path is
// replayed from the starting state (a copy of the memory), one tap at a time.
function crawl(s, root, maxStates = 3000) {
  const seen = new Set(), start = snap(s);
  let queue = [[]];
  for (let depth = 0; depth <= maxDepth && queue.length; depth++) {
    const next = [];
    for (const p of queue) {
      restore(s, start);
      for (const [x, y] of p) s.tap(x, y, 600);
      const where = root + (p.length ? ' > ' + p.map(([x, y, t]) => t + '@' + x + ',' + y).join(' > ') : '');
      record(s, where);
      const clicks = cstr(s, s.x.sim_clickables());
      const title = cstr(s, s.x.sim_screen());
      keypad(s, where, clicks);
      // A tab with the same places as another
      // differs by its cards' captions.
      let texts = '';
      if (/^(Mode settings|Pump)$/.test(title)) {
        s.x.sim_textfit_all(1);
        texts = cstr(s, s.x.sim_textfit()).split('\n').map(l => /^.*? \| "(.*)" \| text \d+x\d+, box \d+x\d+ at -?\d+,(-?\d+)/.exec(l))
          .filter(m => m && +m[2] >= 104 && +m[2] < 216 && !/[0-9]/.test(m[1])).map(m => m[1]).sort().join('|');
        s.x.sim_textfit_all(0);
      }
      const sig = title + '|' + cstr(s, s.x.sim_popup_text()) + '|' + clicks + '|' + texts;
      if (seen.has(sig) || seen.size >= maxStates) continue;
      seen.add(sig);
      states++;
      if (depth < maxDepth)
        for (const c of clicks.split(';').filter(Boolean)) {
          const [x, y] = c.split(',').map(Number);
          next.push(p.concat([[x, y, title]]));
        }
    }
    queue = next;
  }
  restore(s, start);
  if (verbose) console.log(root + ': ' + seen.size + ' screens');
}

const board = (opts = {}) => load().boot(null, opts).run(3000);
// A short Purge run to its end: Purged set, Low temp started.
function purgeRun() {
  const s = board();
  s.save(CFG.PU_CYCLES, 1);
  s.start(MODE.PURGE);
  s.until(() => s.mode() === MODE.LOW && s.purged(), 400000, 1000);
  return s;
}
// Idle with Purged set: STOP after it.
function purged() {
  const s = purgeRun();
  s.stop();
  s.run(1000);
  return s;
}
// Low temp holding after it.
function lowTemp() {
  const s = purgeRun();
  s.until(() => s.step() === 'Low temp hold', 400000, 1000);
  return s;
}

const t0 = Date.now();

/* ---- Every screen, from each starting state ---------------------------- */
// OFF (every start) and turning on: their texts where they are.
{ const s = board({ off: true }); record(s, 'off'); s.tap(240, 136, 100); s.tap(240, 136, 100); record(s, 'turning on'); }
{ crawl(board(), 'idle'); }
{ crawl(board({ remote: false }), 'remote off'); }
// Dark mode (Menu's ninth tile): the same texts in the other colour set,
// the tile reading Light mode.
{ const s = board(); s.tap(415, 184, 600); s.tap(396, 184, 800); s.tap(22, 20, 600); crawl(s, 'dark'); }
{ const s = purged(); crawl(s, 'idle, purged'); }
{ const s = lowTemp(); crawl(s, 'low temp'); }
{ const s = board(); s.save(CFG.PU_CYCLES, 1); s.start(MODE.PURGE); s.run(5000); crawl(s, 'purge'); }
// The Mode page while Sample change runs: every other tile live.
{ const s = lowTemp(); s.stop(); s.start(MODE.SAMPLE); s.run(3000); s.tap(415, 72, 600); crawl(s, 'mode page, sample change'); }
// Two faults with long texts, so the detail has Next fault.
{ const s = board(); s.set(RIG.DIO_FAULT, 0x1F).set(RIG.PT2_FAIL, 2).run(3000); crawl(s, 'F-1 and F-2'); }
// Idle with a start check failing: the CAUTION line.
{ const s = board(); s.set(RIG.SUPPLY_OK, 0).run(1000); crawl(s, 'no helium supply'); }
// A long address, every setting at the end of its range with the largest
// number (then the smallest), changed but not saved, so Save, Undo and the
// list show.
for (const end of [1, 0]) {
  // The address takes effect at a restart: set it, then start a board from that flash.
  const a = board();
  put(a, '200.200.200.200 255.255.255.0'); a.x.sim_net();
  a.run(1000);
  const s = load().boot(a.flash()).run(2000);
  let applied = 0;
  for (let i = 0; i < CFG_N; i++) { const k = end ? CFG_N - 1 - i : i; applied += s.x.sim_apply(k, s.x.sim_range(k, end)); }
  if (applied < 10) throw new Error('only ' + applied + ' settings applied: ' + cstr(s, s.x.sim_why()));
  s.run(2000);
  crawl(s, end ? 'largest settings' : 'smallest settings');
}

/* ---- Every message and question --------------------------------------- */
// String literals in the source: the refusal reasons (why = "...", and
// return "..." in the functions that give one), and the texts of the
// message, note and question calls.
const lits = { msg: new Set(), cfg: new Set(), ask: new Set() };
const literal = t => [...t.matchAll(/"((?:[^"\\]|\\.)*)"/g)].map(m => JSON.parse('"' + m[1].replace(/\\x([0-9A-Fa-f]{2})/g, '\\u00$1') + '"'));
const reason = t => /^[A-Za-z][^%\r]* [^%\r]*$/.test(t) && !/^[A-Z]{2,} /.test(t);
// The firmware's own folders: the project folder, the libraries, the
// Clicks, the application and the screens (not LVGL or NECTO's files).
const dirs = ['', 'clicks', 'app', 'screens', ...fs.readdirSync(path.join(SRC, 'lib')).map(d => 'lib/' + d)]
  .filter(d => fs.statSync(path.join(SRC, d)).isDirectory());
const sources = dirs.flatMap(d => fs.readdirSync(path.join(SRC, d))
  .filter(f => /\.c$/.test(f) && !/^(remote|textport|modbus|link|main|lv_|ui_font|ui_img)/.test(f)).map(f => [d, f]));
for (const [d, f] of sources) {
  const src = fs.readFileSync(path.join(SRC, d, f), 'utf8');
  // The settings' reasons: cfg.c and what it uses for the record and the address.
  const bag = /^(cfg|store|netaddr)\.c$/.test(f) ? lits.cfg : lits.msg;
  for (const m of src.matchAll(/why\s*=\s*("(?:[^"\\]|\\.)*")/g)) literal(m[1]).filter(reason).forEach(t => bag.add(t));
  for (const m of src.matchAll(/return\s+((?:"(?:[^"\\]|\\.)*"\s*)+);/g)) {
    const t = literal(m[1]).join('');
    if (reason(t)) bag.add(t);
  }
  // The calls: the statement up to its ";". A question: its text, not the button names.
  for (const m of src.matchAll(/\bui_(msg|note|msg_no_ok|tell|confirm|ask3?|ask4)\(([^;]*);/g)) {
    const ask = /^(confirm|ask)/.test(m[1]);
    const ts = literal(m[2]);
    for (const t of ask ? ts.slice(0, 1) : ts) if (t.length > 2 && !/%/.test(t)) (ask ? lits.ask : lits.msg).add(t);
  }
}
// The reasons as they are shown: on their own, and after what was refused
// (settings: the reasons a save, undo or reset can fail with).
const reasons = [...lits.msg, ...lits.cfg];
const keyOnly = /^(mask |name:)/;
const msgs = reasons.filter(w => !keyOnly.test(w));
// A cross-check ("... must ...") comes from a save only, a network reason
// from the IP page on its own; the rest (the flash, Idle) from any of them.
for (const w of lits.cfg) if (!keyOnly.test(w) && !/network|broadcast/.test(w))
  for (const p of / must /.test(w) ? ['Not saved: '] : ['Not saved: ', 'Not undone: ', 'Not reset: ', 'In use, not saved: ']) msgs.push(p + w);
msgs.push('All settings saved (clock not set)', 'All settings saved 16/11/26 23:59', 'Stopped. Sample change ended',
  'Sample change is running. STOP ends it.',
  'Restarting.', 'Enter both as four numbers with dots, e.g. 192.168.1.50', 'Mask not valid. Example: 255.255.255.0');
// The status lines, at the width the strip gives them (ui.c strip_draw):
// 215 px beside the sparkline, 184 inside a fault's edge with Reset fault,
// 299 with neither (Manual has no sparkline). Two lines fit the strip.
const statusLines = [
  [215, ['Purge 10/10 pump, to 8.88E-3 mb', 'Purge 10/10 shut', 'Purge 10/10 settle', 'Purge 10/10 fill, to 1100 mb',
         'Purge final pump, to 8.88E-3 mb', 'Low temp pump, to 8.88E-3 mb', 'Low temp settle', 'Low temp fill, to 100 mb',
         'Low temp fill, to 8.88E-1 mb',
         'High temp pump',
         'Sample change shut', 'Sample change flow, helium 100 %', 'Sample change flow, helium 99.9 %', 'Idle. Both valves shut']],
  [215, ['Sample space gauge: RPT 200 refused (NO_DEF)', 'Sample space gauge: RPT 200 not a pressure',
         'Sample space gauge: RPT 200 garbled reply']],
  [299, ['W-1 PT-2 over range: above 1500 mb', 'W-1 PT-3 over range: above 1500 mb', 'W-1 PT-1 over range: above 1500 mb',
         'W-1 PT-4 over range: above 1200 mb', 'W-1 PT-2 and PT-1 over range', 'W-1 PT-3 and PT-1 over range',
         'W-1 PT-4 and PT-1 over range']],
  [184, ['F-1 I/O board fault (+4)', 'F-2 Pressure signal lost (+4)', 'F-3 Helium supply lost (+4)',
         'F-4 Pump valve did not follow (+4)', 'F-5 Pump not ready (+4)']],
  [299, ['Manual. Pump valve open: helium locked out', 'Manual. Helium 100.0 %: pump valve locked out',
         'Manual. Both valves shut', 'After restart: 200.200.200.200/24', 'Use saves it. A restart puts it in use.',
         '22 changes in use, not saved',
         'No helium supply: PSL-1 open. Starts refused', 'Pump not ready: pump line 1013 mb',
         'Pressure not valid. Starts refused', 'Sample change runs: valves change only from Idle',
         'Neither gauge reading: no signal from either', 'Sample space gauge: no reading', 'Pump line gauge: no reading',
         'Neither I/O board answering', 'Analog I/O board not answering',
         'Digital I/O board not answering']],
];
const asks = [...lits.ask, 'Undo 22 changes? The saved settings go back in use.',
  'Pump not ready. The pump line is 8.88E-1 mb, ready at or below 8.88E-1 mb.',
  'Change to Sample change?\nHigh temp ends first. Purge will be cleared.', 'Change to High temp?\nSample change ends first.',
  '22 changes in use, not saved: lost at a restart. Save?',
  'Power options\nRestart the controller. It starts in Idle with both valves off.'];
{
  const s = board(), start = snap(s);
  for (const [where, nav] of [['Home', []], ['System', [[415, 184], [87, 184]]], ['Events', [[415, 184], [240, 72]]]]) {
    restore(s, start);
    for (const [x, y] of nav) s.tap(x, y, 600);
    const page = snap(s);
    for (const t of msgs) for (const kind of [0, 1]) {
      restore(s, page); put(s, t); s.x.sim_show(kind); s.run(600);
      record(s, where + ', ' + (kind ? 'note' : 'message') + ': ' + t); shown++;
    }
    if (where !== 'Home') continue;
    for (const t of asks) for (const kind of [2, 3]) {
      restore(s, page); put(s, t); s.x.sim_show(kind); s.run(600);
      record(s, 'question: ' + t); shown++;
    }
    for (const t of reasons) {
      restore(s, page); put(s, t); s.x.sim_show(5); s.run(300);
      s.tap(...KEY_0, 200); s.tap(...KEY_SET, 600);
      record(s, 'keypad refusal: ' + t); shown++;
    }
  }
}

{
  const s = load(); s.boot(); s.run(1000);
  for (const [w, lines] of statusLines) for (const t of lines) {
    put(s, t);
    const n = s.x.sim_lines(w);
    if (n > 2) found.set('status ' + t, { line: 'Status strip | "' + t + '" | ' + n + ' lines at ' + w + ' px, the strip holds 2', where: 'status line' });
    shown++;
  }
}

const list = [...found.values()];
for (const f of list) console.log('DOES NOT FIT  ' + f.line + '\n              (' + f.where + ')');
console.log(list.length + ' problems on ' + states + ' screens, ' + keypads.size + ' keypads and ' + shown + ' messages and questions, ' +
  ((Date.now() - t0) / 1000).toFixed(0) + ' s');
process.exit(list.length ? 1 : 0);
