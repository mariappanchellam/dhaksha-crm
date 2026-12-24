// Browser version without WebGL (graphics acceleration off): it must start, sign in and open every menu screen.
// node web_no_webgl_test.js   (demo server on 127.0.0.1:8090, see demo_data.py)
const { chromium } = require('playwright');
(async () => {
  const b = await chromium.launch({ args: ['--disable-3d-apis'] }); const p = await b.newPage({ viewport: { width: 1280, height: 800 } });
  const logs = []; p.on('console', m => { if (m.type() === 'error') logs.push(m.text().slice(0, 300)); }); p.on('pageerror', e => logs.push('pageerror: ' + String(e).slice(0, 300)));
  const api = []; p.on('response', r => { if (r.url().includes('/api/')) api.push(r.status() + ' ' + new URL(r.url()).pathname); });
  const state = async () => p.evaluate(() => getComputedStyle(document.querySelector('#loader')).display);
  await p.goto('http://127.0.0.1:8090/'); await p.waitForSelector('#screen', { state: 'visible', timeout: 90000 }); await p.waitForTimeout(3000);
  await p.mouse.click(640, 330); await p.keyboard.type('admin'); await p.mouse.click(640, 412); await p.keyboard.type('test-password-1234'); await p.mouse.click(640, 476);
  await p.waitForTimeout(6000); 
  let n = 0; for (const y of [167, 215, 263, 311, 359, 407, 455, 503, 551, 599, 647, 119]) { await p.mouse.click(90, y); await p.waitForTimeout(2500); if (await state() !== 'none') { console.log('STOPPED at', y); break; } n++; }
  await p.mouse.click(90, 263); await p.waitForTimeout(2500); 
  console.log('screens opened without a stop:', n, '| api calls:', api.length, '| failed:', api.filter(a => !a.startsWith('2')).join(', ')); console.log(logs.join('\n')); await b.close(); if (n !== 12 || logs.length) { console.log('FAILED'); process.exit(1); } console.log('OK: the browser version works without WebGL');
})();
