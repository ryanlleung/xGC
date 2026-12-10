// Label jitter check: every screen reached in up to 3 taps from Home, with
// the pressure held at an edge of the reading's format (9.995 mbar reads
// 9.99 or 10.0), and in Low temp refilling, sampled every 0.1 s for
// 6 s. Lists:
//  - a label whose text stays the same but whose box moves;
//  - a time of day (hh:mm:ss) that goes back.
// Labels only: the Events rows and the Trend are drawn, not labels.
//   node simulator/tests/label-jitter.js [file.wasm]
// Exits 1 if anything moves.
const { load, CFG, RIG, MODE } = require('./sim-node.js');
const wasm = process.argv[2];
const cstr = (s, p) => { const m = new Uint8Array(s.x.memory.buffer); let e = p; while (m[e]) e++; return Buffer.from(m.subarray(p, e)).toString(); };
const snap = s => new Uint8Array(s.x.memory.buffer).slice();
const restore = (s, m) => new Uint8Array(s.x.memory.buffer).set(m);
function labels(s) {
  const out = [];
  for (const line of cstr(s, s.x.sim_textfit()).split('\n')) {
    const m = /^.*? \| "(.*)" \| text \d+x\d+, box (\d+)x(\d+) at (-?\d+),(-?\d+)/.exec(line);
    if (m) out.push({ t: m[1], box: m[4] + ',' + m[5] + ' ' + m[2] + 'x' + m[3] });
  }
  return out;
}
let rnd = 1;   // the same noise every run
const noise = () => ((rnd = (rnd * 1103515245 + 12345) % 2147483648) / 2147483648 - 0.5);
const found = new Map();
let drive = null, samples = 0;
function sample(s, where) {
  const hist = [];
  for (let i = 0; i < 60; i++) {
    if (drive !== null) s.set(RIG.P1, drive * (1 + noise() * 0.002));
    s.run(100); hist.push(labels(s)); samples++;
  }
  // Same text, same number of labels with it, other boxes.
  const seen = new Map();
  for (const ls of hist) {
    const g = new Map();
    for (const l of ls) { if (!g.has(l.t)) g.set(l.t, []); g.get(l.t).push(l.box); }
    for (const [t, b] of g) {
      const k = t + '|' + b.length, v = b.sort().join(' ; ');
      if (!seen.has(k)) seen.set(k, new Set());
      seen.get(k).add(v);
    }
  }
  for (const [k, set] of seen) if (set.size > 1) {
    const t = k.split('|')[0];
    if (!found.has('m|' + t)) found.set('m|' + t, where + ' | "' + t + '" moves: ' + [...set].join('  /  '));
  }
  // A time of day going back, at one box.
  const byBox = new Map();
  for (const ls of hist) for (const l of ls) { if (!byBox.has(l.box)) byBox.set(l.box, []); byBox.get(l.box).push(l.t); }
  for (const [box, ts] of byBox) {
    const tm = ts.map(t => /(\d\d):(\d\d):(\d\d)/.exec(t)).map(m => m ? +m[1] * 3600 + +m[2] * 60 + +m[3] : null);
    for (let i = 1; i < tm.length; i++) if (tm[i] !== null && tm[i - 1] !== null && tm[i] < tm[i - 1] && !found.has('b|' + box))
      found.set('b|' + box, where + ' | time went back at ' + box + ': ' + ts[i - 1] + ' then ' + ts[i]);
  }
}
function crawl(s, root, maxDepth = 3) {
  const seen = new Set(), start = snap(s);
  let queue = [[]];
  for (let depth = 0; depth <= maxDepth && queue.length; depth++) {
    const next = [];
    for (const p of queue) {
      restore(s, start);
      for (const [x, y] of p) s.tap(x, y, 600);
      const title = cstr(s, s.x.sim_screen()), pop = cstr(s, s.x.sim_popup_text()), clicks = cstr(s, s.x.sim_clickables());
      const sig = title + '|' + pop + '|' + clicks;
      if (seen.has(sig) || pop) continue;   // popups hold still
      seen.add(sig);
      sample(s, root + ' > ' + title + (p.length ? ' (' + p.map(q => q[2] + '@' + q[0] + ',' + q[1]).join(' ') + ')' : ''));
      if (depth < maxDepth)
        for (const c of clicks.split(';').filter(Boolean)) { const [x, y] = c.split(',').map(Number); next.push(p.concat([[x, y, title]])); }
    }
    queue = next;
  }
  restore(s, start);
  return seen.size;
}
const t0 = Date.now();
let screens = 0;
// Idle with the sample space held at the format's edges: 9.99E-4/1.00E-3,
// 9.99E-2/1.00E-1, 9.99E-1/1.00, 9.99/10.0, 99.9/100, 999/1000.
for (const v of [0.0009995, 0.09995, 0.9995, 9.995, 99.95, 999.5]) {
  const s = load(wasm).boot().run(2000); s.x.sim_textfit_all(1);
  drive = v; for (let i = 0; i < 50; i++) { s.set(RIG.P1, v); s.run(100); }
  screens += crawl(s, 'Idle near ' + v + ' mbar');
}
// Low temp refilling.
{
  const s = load(wasm).boot().run(2000); s.x.sim_textfit_all(1);
  drive = null;
  s.save(CFG.PU_CYCLES, 1); s.start(MODE.PURGE);
  s.until(() => s.mode() === MODE.LOW && s.purged(), 400000, 1000);   // Purge goes on into Low temp
  s.until(() => s.step() === 'Low temp hold', 400000, 1000);
  s.set(RIG.SINK, 0.02).run(10000);
  screens += crawl(s, 'Low temp refilling');
}
for (const v of found.values()) console.log(v);
console.log(found.size + ' problems on ' + screens + ' screens, ' + samples + ' samples, ' + Math.round((Date.now() - t0) / 1000) + ' s');
process.exit(found.size ? 1 : 0);
