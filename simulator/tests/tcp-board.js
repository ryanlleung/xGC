// The simulated board on a TCP port, in real time, for a driver to talk to:
//   node simulator/tests/tcp-board.js [port] [speed] [--remote-off] [--off]
// Port 5025 by default, as the board; speed runs the simulation faster than
// the clock (2 = twice as fast). Network control is On, as after an operator
// turned it On on the screen; --remote-off leaves it Off for read-only
// tests (set commands answer ERR 211). --off leaves it OFF, as at
// power-up, until TURN ON (starts answer ERR 213). One client at a time; a
// new one replaces the old, as on the board.
const net = require('net');
const { load } = require('./sim-node.js');
const argv = process.argv.slice(2).filter(a => !a.startsWith('--'));
const port = Number(argv[0] || 5025), speed = Number(argv[1] || 1);
const remoteOff = process.argv.includes('--remote-off');
const off = process.argv.includes('--off');

const s = load().boot(undefined, { remote: !remoteOff, off }).run(3000);
const ready = s.cmd('MODE?;PRESSURE?;ALARM?');
if (ready !== `MODE ${off ? 'OFF' : 'IDLE'};PRESSURE 1.00E+03 1.00E-03 mbar;ALARM NONE\r\n`)
  throw new Error('Simulated board not ready: ' + ready);
s.out = '';

let client = null, rx = '';
setInterval(() => {
  s.run(10 * speed);
  if (s.out && client) client.write(s.out);
  s.out = '';
}, 10);

const server = net.createServer(c => {
  if (client) client.destroy();
  client = c; rx = '';
  c.on('data', d => {
    rx += d.toString('latin1');
    let i;
    while ((i = rx.search(/[\r\n]/)) >= 0) {
      const line = rx.slice(0, i);
      rx = rx.slice(i + 1);
      if (line) s.send(line);
    }
  });
  c.on('close', () => { if (client === c) client = null; });
  c.on('error', () => {});
}).listen(port, '127.0.0.1', () => console.log('simulated xGC on port ' + server.address().port + ', ' + ready.trim()));
