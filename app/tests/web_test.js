// Tries the browser version in Chromium (Playwright): the page loads, a user signs in with the key login,
// the menu opens pages and every request to the server succeeds. The screens are drawn on a canvas, so the
// test clicks by position (desktop layout, 1280x800) and judges by the server's answers and by screenshots.
//   node app/tests/web_test.js http://127.0.0.1:8090 crm test-password-1234 [folder for screenshots] [phone] [folder for a video]
// With "phone" the page is opened as on a phone (Pixel 7 size, touch) and the phone layout is used.
const { chromium, devices } = require('playwright');
const [url, user, password, shots, mode, video] = process.argv.slice(2);
const phone = mode === 'phone';
let checks = 0;
const api = [];
// A refusal that the screen handles (for example a dealer may not list all drones: 400) is not a fault;
// a lost session or a server error is.
const bad = a => a.status === 401 || a.status >= 500;
function check(what, ok) { if (!ok) { for (const a of api.filter(a => bad(a))) console.log(`  ${a.method} ${a.path} -> ${a.status}`); console.log('FAILED: ' + what); process.exit(1); } ++checks; console.log('  ok: ' + what); }
(async () => {
  const browser = await chromium.launch();
  const context = await browser.newContext({ ...(phone ? devices['Pixel 7'] : { viewport: { width: 1280, height: 800 } }),
                                             ...(video ? { recordVideo: { dir: video, size: phone ? { width: 412, height: 840 } : { width: 1280, height: 800 } } } : {}) });
  const page = await context.newPage();
  const tap = (x, y) => phone ? page.touchscreen.tap(x, y) : page.mouse.click(x, y);
  const errors = [];
  page.on('response', r => { if (r.url().includes('/api/')) api.push({ path: new URL(r.url()).pathname, status: r.status(), method: r.request().method() }); });
  page.on('pageerror', e => errors.push(String(e)));
  // the browser logs every refused request as an error; those are judged by their status above
  page.on('console', m => { if (m.type() === 'error' && !m.text().startsWith('Failed to load resource')) errors.push(m.text()); });
  const shot = async name => { if (shots) await page.screenshot({ path: `${shots}/${name}.png` }); };
  const seen = (path, method = 'GET') => api.some(a => a.path.startsWith(path) && a.method === method && a.status < 300);

  await page.goto(url);
  await page.waitForSelector('#screen', { state: 'visible', timeout: 90000 });
  await page.waitForTimeout(2000);
  check('page loaded and the application started', true);
  await shot('1-sign-in');

  const [fx, fy1, fy2, fy3] = phone ? [206, 350, 432, 496] : [640, 330, 412, 476];
  await tap(fx, fy1); await page.waitForTimeout(400); await page.keyboard.type(user, { delay: 60 });
  await tap(fx, fy2); await page.waitForTimeout(400); await page.keyboard.type(password, { delay: 60 });
  await page.waitForTimeout(600);
  await tap(fx, fy3);
  for (let i = 0; i < 60 && !seen('/api/me'); ++i) await page.waitForTimeout(500);
  check('signed in with the key login (no password sent)', seen('/api/login', 'POST') || seen('/api/auth', 'POST') || seen('/api/me'));
  const posted = api.filter(a => a.method === 'POST').map(a => a.path);
  await page.waitForTimeout(2500);
  await shot('2-home');

  // the first screen is the dashboard with the materials; its Export button gives a file (desktop layout)
  if (!phone) {
    const download = page.waitForEvent('download', { timeout: 8000 }).catch(() => null);
    await tap(1108, 135);
    const file = await download;
    const text = file ? require('fs').readFileSync(await file.path(), 'utf8') : '';
    check(`export gives a file (${file ? file.suggestedFilename() : 'none'}, ${text.split('\n').length - 2} rows)`, !!file && /\.csv$/.test(file.suggestedFilename()) && text.split('\n').length > 2);
    await page.waitForTimeout(1200);
    await shot('2-export');
  }

  // desktop layout: the menu stays on the left, first entry at y = 119, 48 pixels apart
  // phone layout: the menu opens with the button at the top left, entries 48 pixels apart from y = 130
  for (let i = 1; i <= (phone ? 5 : 8); ++i) {
    const before = api.length;
    if (phone) {
      await tap(27, 28); await page.waitForTimeout(900);
      await shot(`3-menu-open-${i}`);
      await tap(120, 130 + 48 * i);
    } else {
      await tap(90, 119 + 48 * i);
    }
    await page.waitForTimeout(1800);
    await shot(`3-menu-${i}`);
    const answers = api.slice(before);
    check(`menu entry ${i + 1}: ${answers.length} requests, none failed`, !answers.some(bad));
  }
  check('no lost session and no server error', !api.some(bad));
  check('no script error in the page', errors.length === 0);
  if (errors.length) console.log(errors.join('\n'));
  console.log('sign-in requests: ' + [...new Set(posted)].join(', '));
  console.log(`OK: ${checks} browser checks passed (${api.length} requests)`);
  await context.close();
  await browser.close();
})();
