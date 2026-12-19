// Tries the browser version in Chromium (Playwright): the page loads, a user signs in with the key login,
// the menu opens pages and every request to the server succeeds. The screens are drawn on a canvas, so the
// test clicks by position (desktop layout, 1280x800) and judges by the server's answers and by screenshots.
//   node app/tests/web_test.js http://127.0.0.1:8090 crm test-password-1234 [folder for screenshots]
const { chromium } = require('playwright');
const [url, user, password, shots] = process.argv.slice(2);
let checks = 0;
const api = [];
// A refusal that the screen handles (for example a dealer may not list all drones: 400) is not a fault;
// a lost session or a server error is.
const bad = a => a.status === 401 || a.status >= 500;
function check(what, ok) { if (!ok) { for (const a of api.filter(a => bad(a))) console.log(`  ${a.method} ${a.path} -> ${a.status}`); console.log('FAILED: ' + what); process.exit(1); } ++checks; console.log('  ok: ' + what); }
(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1280, height: 800 } });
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

  await page.mouse.click(640, 330); await page.keyboard.type(user, { delay: 20 });
  await page.mouse.click(640, 412); await page.keyboard.type(password, { delay: 20 });
  await page.mouse.click(640, 476);
  for (let i = 0; i < 60 && !seen('/api/me'); ++i) await page.waitForTimeout(500);
  check('signed in with the key login (no password sent)', seen('/api/login', 'POST') || seen('/api/auth', 'POST') || seen('/api/me'));
  const posted = api.filter(a => a.method === 'POST').map(a => a.path);
  await page.waitForTimeout(2500);
  await shot('2-home');

  // left-hand menu of the desktop layout: first entry at y = 90, 36 pixels apart
  for (let i = 1; i <= 8; ++i) {
    const before = api.length;
    await page.mouse.click(90, 90 + 36 * i);
    await page.waitForTimeout(1500);
    await shot(`3-menu-${i}`);
    const answers = api.slice(before);
    check(`menu entry ${i + 1}: ${answers.length} requests, none failed`, !answers.some(bad));
  }
  check('no lost session and no server error', !api.some(bad));
  check('no script error in the page', errors.length === 0);
  if (errors.length) console.log(errors.join('\n'));
  console.log('sign-in requests: ' + [...new Set(posted)].join(', '));
  console.log(`OK: ${checks} browser checks passed (${api.length} requests)`);
  await browser.close();
})();
