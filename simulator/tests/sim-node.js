// Loads the simulator's WebAssembly in node: the same calls the page makes.
const fs = require('fs'), path = require('path');
// file: a .wasm built by wasm/build.sh (out/xgc.wasm); else xgc-wasm.js.
function wasmBytes(file) {
  if (file) return fs.readFileSync(file);
  const js = fs.readFileSync(path.join(__dirname, '..', 'xgc-wasm.js'), 'utf8');
  return Buffer.from(js.match(/XGC_WASM = "([^"]*)"/)[1], 'base64');
}
// The rig's knobs (sim_main.c sim_get/sim_set, sim_io.h).
const RIG = {
  P1: 0, P2: 1, XV1: 2, HE_FLOW: 3, PUMP: 4, SUPPLY_OK: 5, SUPPLY: 6, LEAK: 7, SINK: 8,
  PT1_FAIL: 9, PT2_FAIL: 10, AIO_DEAD: 11, DIO_DEAD: 12, STUCK: 13, REEDS: 14, DIO_FAULT: 15,
  PILOT: 16, HE_CMD: 17, AIO_RESTART: 18, PT1_MV: 19, PT2_MV: 20, VENT: 21, ADC_STOP: 22, PT1_LAG: 23,
  P1_READ: 24, AIO_ALERT: 25, PUMP_LEAK: 26, AIO_LATE: 27, DIO_LATE: 28, RPT_FAIL: 29, RPT_ECHO: 30, RS_ON: 31,
  RPT_ASKED: 32, PT1_PLUG: 33, P1_D: 34,
};
// seq_mode_t (firmware/app/seq.h).
const MODE = { IDLE: 0, PURGE: 1, LOW: 2, HIGH: 3, SAMPLE: 4, MANUAL: 5 };
// cfg_key_t (firmware/app/cfg.h), for save() and setting().
const CFG = {
  PUMP_TO: 0, PU_CYCLES: 1, PU_FILL_TO: 2, PU_FILL_OPEN: 3, PU_SETTLE: 4,
  LT_SP: 5, LT_BAND: 6, LT_BAND_MIN: 7, LT_FILL_OPEN: 8, LT_PULSE: 9, LT_SETTLE: 10,
  SC_OPEN: 11, CK_READY: 12, CK_FAULT: 13, CK_SETTLE: 14, CK_WAIT: 15, CK_VAC: 16, CK_STALL: 17, CK_VAC_LVL: 18, CK_STALL_LVL: 19,
};
const CFG_N = 20;
function pngOf(fb, w, h) {
  const zlib = require('zlib');
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0, o = 0; y < h; y++) {
    raw[o++] = 0;
    for (let i = 0; i < w; i++) {
      const c = fb[y * w + i];
      raw[o++] = ((c >> 11) & 31) * 255 / 31; raw[o++] = ((c >> 5) & 63) * 255 / 63; raw[o++] = (c & 31) * 255 / 31;
    }
  }
  const crcT = []; for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1; crcT[n] = c >>> 0; }
  const crc = b => { let c = 0xFFFFFFFF; for (const v of b) c = crcT[(c ^ v) & 255] ^ (c >>> 8); return (c ^ 0xFFFFFFFF) >>> 0; };
  const chunk = (type, data) => {
    const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
    const td = Buffer.concat([Buffer.from(type), data]), c = Buffer.alloc(4); c.writeUInt32BE(crc(td));
    return Buffer.concat([len, td, c]);
  };
  const ihdr = Buffer.alloc(13); ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}
function load(file) {
  let inst, halted = null;
  const mem = () => new Uint8Array(inst.exports.memory.buffer);
  const cstr = p => { const m = mem(); let e = p; while (m[e]) e++; return Buffer.from(m.subarray(p, e)).toString(); };
  const imports = {
    env: { js_halt: p => { halted = cstr(p); } },
    wasi_snapshot_preview1: { random_get: (p, n) => { const m = mem(); for (let i = 0; i < n; i++) m[p + i] = (Math.random() * 256) | 0; return 0; } },
  };
  inst = new WebAssembly.Instance(new WebAssembly.Module(wasmBytes(file)), imports);
  const x = inst.exports;
  x._initialize();
  const sim = {
    x, cstr, halted: () => halted,
    version: () => cstr(x.sim_version()),
    out: '',
    // opts.remote: false leaves Network control Off (the factory default);
    // otherwise it is turned On, so the text port takes set commands.
    // opts.reset: 0 power-on (default), 1 watchdog, 2 software (Restart).
    // Every start is OFF: turned on at once (the double tap) unless opts.off.
    // opts.rig: knob values set before power-on ({ [RIG.P1]: 5 }).
    boot(flash, opts = {}) {
      // application_init() runs once per instance, as on the board: use a new load() per boot.
      if (sim.booted) throw new Error('boot() twice on one instance: use a new load()');
      sim.booted = true;
      x.sim_bench_init();
      for (const [k, v] of Object.entries(opts.rig || {})) x.sim_set(+k, v);
      const f = new Uint8Array(x.memory.buffer, x.sim_flash(), x.sim_flash_size());
      if (flash) f.set(flash); else f.fill(0xff);
      const d = new Date(2026, 10, 18, 9, 0, 0);
      x.sim_boot(opts.reset || 0, d.getTime() / 1000 - d.getTimezoneOffset() * 60);
      if (opts.remote !== false) x.sim_remote(1);
      if (!opts.off) x.sim_turn_on();
      return sim;
    },
    run(ms) { for (let t = 0; t < ms; t += 100) { x.sim_run(Math.min(100, ms - t)); sim.drain(); } return sim; },
    // Runs until f() is true or ms pass; the time taken, or -1.
    until(f, ms, step = 100) { for (let t = 0; t <= ms; t += step) { if (f()) return t; sim.run(step); } return -1; },
    drain() { const n = x.sim_tx_len(); if (n) { sim.out += Buffer.from(new Uint8Array(x.memory.buffer, x.sim_tx(), n)).toString(); x.sim_tx_clear(); } },
    send(line) {
      // sim_rx_buf holds 256 bytes: longer lines go in parts, as the page sends them.
      const b = Buffer.from(line + '\r');
      for (let i = 0; i < b.length; i += 256) {
        const part = b.subarray(i, i + 256);
        new Uint8Array(x.memory.buffer, x.sim_rx_buf(), part.length).set(part);
        x.sim_rx(part.length);
      }
    },
    cmd(line, ms = 300) { sim.out = ''; sim.send(line); sim.run(ms); return sim.out; },
    tap(px, py, ms = 400) { x.sim_touch(px, py, 1); sim.run(120); x.sim_touch(px, py, 0); sim.run(ms); return sim; },
    // The screen as a PNG (RGB565 to 8-bit RGB), with node's zlib only.
    png(file) {
      const fb = new Uint16Array(x.memory.buffer, x.sim_fb(), 480 * 272);
      fs.writeFileSync(file, pngOf(fb, 480, 272));
    },
    get: id => x.sim_get(id), set: (id, v) => { x.sim_set(id, v); return sim; },
    // Test hooks (sim_main.c): what the screens will do.
    why: () => cstr(x.sim_why()),
    start: m => x.sim_start(m),          // 0, or the refusal code
    change: m => x.sim_change(m),        // the Mode page's change: 0, or the refusal code
    stop: () => x.sim_stop(),
    mode: () => x.sim_mode(),
    off: () => !!x.sim_off(),
    turnOn: () => !!x.sim_turn_on(),
    step: () => cstr(x.sim_step()),
    faults: () => cstr(x.sim_faults()),  // "F-4 F-1", oldest first
    reset: () => cstr(x.sim_reset()),    // the tags still latched
    purged: () => !!x.sim_purged(),
    manualPump: open => !!x.sim_manual_pump(open ? 1 : 0),
    manualHelium: pm => !!x.sim_manual_helium(pm),
    manualEnd: () => x.sim_manual_end(),
    save(key = -1, value = 0) { const ok = x.sim_save(key, value); sim.run(500); return !!ok; },
    setting: key => x.sim_setting(key),
    factory: () => !!x.sim_factory(),
    event: i => cstr(x.sim_event(i)),    // "TAG text", 0 newest
    events() { const a = []; for (let i = x.sim_event_count() - 1; i >= 0; i--) a.push(sim.event(i)); return a; },
    reading: g => x.sim_reading(g),      // 0.001 mbar, INT32_MIN for none
    popup: () => !!x.sim_popup(),
    screen: () => cstr(x.sim_screen()),
    popupText: () => cstr(x.sim_popup_text()),
    clickables: () => cstr(x.sim_clickables()).split(';').filter(Boolean).map(c => c.split(',').map(Number)),
    flash: () => new Uint8Array(x.memory.buffer, x.sim_flash(), x.sim_flash_size()).slice(),
  };
  return sim;
}
module.exports = { load, CFG, CFG_N, RIG, MODE };
