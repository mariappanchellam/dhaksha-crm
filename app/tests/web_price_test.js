// Loads a price list from an Excel file in the browser version (Chromium, desktop layout): sign in as an
// inventory manager, Masters, Price lists, Load Excel, choose the file, Load, Approve, then the dashboard
// must list the materials. Chromium's own file picker cannot be driven by a test, so the file is handed to it.
//   node app/tests/web_price_test.js http://127.0.0.1:8090 inv test-password-1234 app/tests/sample_price_list.xlsx [folder for a video]
const { chromium } = require('playwright');
const fs = require('fs'), path = require('path');
const [url, user, password, file, video] = process.argv.slice(2);
let checks = 0;
function check(what, ok) { if (!ok) { console.log('FAILED: ' + what); process.exit(1); } ++checks; console.log('  ok: ' + what); }
(async () => {
  const browser = await chromium.launch();
  const context = await browser.newContext({ viewport: { width: 1280, height: 800 }, ...(video ? { recordVideo: { dir: video, size: { width: 1280, height: 800 } } } : {}) });
  const page = await context.newPage();
  await page.addInitScript(([b64, name]) => {
    window.showOpenFilePicker = async () => {
      const f = new File([Uint8Array.from(atob(b64), ch => ch.charCodeAt(0))], name);
      return [{ kind: 'file', name: f.name, getFile: async () => f }];
    };
  }, [fs.readFileSync(file).toString('base64'), path.basename(file)]);
  const answers = [];
  page.on('response', async r => {
    if (!r.url().includes('/api/price')) return;
    let body = {}; try { body = await r.json(); } catch (e) {}
    answers.push({ what: r.request().method() + ' ' + new URL(r.url()).pathname, status: r.status(), body });
  });
  const last = what => answers.filter(a => a.what === what).pop();
  await page.goto(url);
  await page.waitForSelector('#screen', { state: 'visible', timeout: 90000 });
  await page.waitForTimeout(2000);
  await page.mouse.click(640, 330); await page.keyboard.type(user, { delay: 50 });
  await page.mouse.click(640, 412); await page.keyboard.type(password, { delay: 50 });
  await page.mouse.click(640, 476);
  await page.waitForTimeout(5000);
  await page.mouse.click(90, 503);  await page.waitForTimeout(1500);    // Masters (the ninth menu entry for the super admin and the inventory manager)
  await page.mouse.click(875, 151); await page.waitForTimeout(1500);    // Price lists
  await page.mouse.click(1025, 96); await page.waitForTimeout(3500);    // Load Excel -> the file is chosen
  const look = last('POST /api/price-lists/import');
  check(`the file is read: ${look && look.body.toLoad} materials, ${look && look.body.skipped} rows left out`, look && look.status === 200 && look.body.toLoad > 0 && look.body.loaded === false);
  await page.mouse.click(860, 578); await page.waitForTimeout(4000);    // Load
  const done = last('POST /api/price-lists/import');
  check('loaded as a draft price list', done && done.status === 201 && done.body.priceList.status === 'DRAFT');
  await page.mouse.click(852, 497); await page.waitForTimeout(3000);    // Approve
  const approved = answers.find(a => /\/approve$/.test(a.what));
  check('approved', approved && approved.status === 200 && approved.body.priceList.status === 'APPROVED');
  await page.mouse.click(90, 119); await page.waitForTimeout(3500);     // Dashboard
  const prices = last('GET /api/prices');
  check(`the dashboard gets the ${prices && prices.body.prices.length} materials of the file`, prices && prices.body.prices.length === look.body.toLoad);
  await page.mouse.move(760, 500); await page.mouse.wheel(0, 900); await page.waitForTimeout(1500);   // down to the picture tiles
  if (video) await page.waitForTimeout(1500);
  console.log(`OK: ${checks} browser checks passed`);
  await context.close(); await browser.close();
})();
