// The page in Chromium (Playwright): fits common screens without
// scrolling, loads OFF, turns on by a double tap, takes taps, turns Network
// control On from the screen, starts Purge from the Mode page, answers text
// port commands at full speed, keeps settings over a reload, and New board
// erases them at a second click.
//   node simulator/tests/page.js [shot.png]
const { chromium } = require('playwright');
const path = require('path');
(async () => {
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1400, height: 1000 } });
  const errs = [];
  p.on('pageerror', e => errs.push(String(e)));
  p.on('console', m => { if (m.type() === 'error') errs.push(m.text()); });
  await p.goto('file://' + path.join(__dirname, '..', 'index.html'));
  await p.waitForTimeout(2500);
  const box = await p.locator('#screen').boundingBox(), k = box.width / 480;
  const tap = async (x, y) => { await p.mouse.click(box.x + x * k, box.y + y * k); await p.waitForTimeout(500); };
  const send = async c => { await p.evaluate(l => textPort.send(l), c.toUpperCase()); await p.waitForTimeout(500); };
  const consoleText = () => p.evaluate(() => textPort.text());

  // Every start is OFF: a double tap turns it on, then the logo and Home.
  await p.mouse.click(box.x + 240 * k, box.y + 136 * k); await p.waitForTimeout(200);
  await tap(240, 136);
  await p.waitForTimeout(3000);
  await send('mode?');
  const ok0 = (await consoleText()).includes('MODE IDLE');

  // Network control Off on a new board: a set command is refused.
  await send('mode purge');
  const ok1 = (await consoleText()).includes('ERR 211 Read only over the network');
  // Menu > System > Network control On, then Home.
  await tap(415, 184); await tap(87, 184); await tap(357, 128); await tap(20, 20);
  // Mode > the Purge tile, then run fast until the purge has pumped and filled.
  await tap(415, 72); await tap(240, 128);
  await p.selectOption('#speed', '600');
  let filled = false;
  for (let i = 0; i < 60 && !filled; i++) {
    await send('step?;purged?');
    filled = /STEP (PURGE \d\/\d FILL|PURGE FINAL)|PURGED 1/.test(await consoleText());
  }
  await p.selectOption('#speed', '1');
  await send('mode?;purged?');
  const text = await consoleText();
  const ok2 = filled && /MODE (PURGE|LOW TEMP);PURGED [01]/.test(text);
  // Save a setting (the test hook, as Save on a settings page), reload, read it back.
  await p.evaluate(() => x.sim_save(6, 800));   // CFG_LT_BAND 80 %
  await p.waitForTimeout(1500);
  await p.reload(); await p.waitForTimeout(2000);
  const ok3 = (await p.evaluate(() => x.sim_setting(6))) === 800;
  // New board: the first click only asks; the second erases.
  await p.click('#fresh'); await p.waitForTimeout(300);
  const asked = (await p.textContent('#fresh')) === 'Click again to erase' && (await p.evaluate(() => x.sim_setting(6))) === 800;
  await p.click('#fresh'); await p.waitForTimeout(1500);
  const ok5 = asked && (await p.evaluate(() => x.sim_setting(6))) !== 800 && (await p.textContent('#fresh')) === 'New board';
  if (process.argv[2]) await p.screenshot({ path: process.argv[2], fullPage: true });
  // Every control in view with no scrolling, the screen at least 400 px wide.
  const fits = [];
  for (const [w, h] of [[1280, 720], [1366, 768], [1440, 900], [1920, 1080]]) {
    await p.setViewportSize({ width: w, height: h }); await p.waitForTimeout(200);
    const r = await p.evaluate(() => {
      const m = document.querySelector('main'), last = [...document.querySelectorAll('.row, #run')]
        .reduce((a, e) => Math.max(a, e.getBoundingClientRect().bottom), 0);
      return { scroll: m.scrollHeight > m.clientHeight + 1 || document.documentElement.scrollHeight > innerHeight + 1,
               bottom: last, screen: document.getElementById('screen').getBoundingClientRect().width };
    });
    if (r.scroll || r.bottom > h || r.screen < 400) fits.push(w + 'x' + h + ': ' + JSON.stringify(r));
  }
  const ok4 = fits.length === 0;
  await b.close();
  console.log((ok0 ? 'ok   ' : 'FAIL ') + 'OFF at start, a double tap turns it on');
  console.log((ok1 ? 'ok   ' : 'FAIL ') + 'set command refused with Network control Off');
  console.log((ok2 ? 'ok   ' : 'FAIL ') + 'Purge started from the screen and STEP? followed it');
  console.log((ok3 ? 'ok   ' : 'FAIL ') + 'settings kept over a reload');
  console.log((ok5 ? 'ok   ' : 'FAIL ') + 'New board erases at the second click');
  console.log((ok4 ? 'ok   ' : 'FAIL ') + 'every control in view at 1280x720 to 1920x1080' + (ok4 ? '' : ': ' + fits.join('; ')));
  console.log((errs.length ? 'FAIL ' : 'ok   ') + 'no page errors' + (errs.length ? ': ' + errs.join('; ') : ''));
  process.exit(ok0 && ok1 && ok2 && ok3 && ok4 && ok5 && !errs.length ? 0 : 1);
})();
