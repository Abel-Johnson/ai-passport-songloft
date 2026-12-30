// Standalone browser test. Requires Node and Playwright with Chromium installed.
const {chromium} = require('playwright');
const assert = require('node:assert/strict');
const path = require('node:path');

(async () => {
  const browser = await chromium.launch({executablePath:process.env.CHROME_BIN || undefined});
  try {
    const page = await browser.newPage({viewport:{width:375,height:812},isMobile:true});
    const errors = [];
    page.on('pageerror', error => errors.push(error.message));
    let rows = [{ssid:'家里的 Wi-Fi',rssi:-42,open:false},
                {ssid:'<Guest & Friends>',rssi:-75,open:true}];
    let fail = false, sent = null;
    await page.route('**/*', async route => {
      const req = route.request();
      const url = new URL(req.url());
      assert.equal(url.host,'setup.test');
      if (url.pathname === '/') return route.fulfill({
        path:path.join(__dirname,'../main/setup.html'),contentType:'text/html; charset=utf-8'
      });
      if (url.pathname === '/networks')
        return fail ? route.fulfill({status:500,body:'Failed'}) : route.fulfill({json:rows});
      if (url.pathname === '/setup') {
        assert.equal(req.method(),'POST');
        sent = req.postDataJSON();
        return route.fulfill({body:'OK'});
      }
      return route.abort();
    });
    const wait = () => page.waitForSelector('#save:enabled');
    const load = async () => { await page.goto('http://setup.test/'); await wait();
      assert.equal(await page.inputValue('[name=host]'),'');
      assert.equal(await page.locator('[name=host]').evaluate(e => e.validity.valueMissing), true);
      await page.fill('[name=host]','192.168.1.20:58091');
    };
    const rescan = async () => { await page.click('#refresh'); await wait(); };
    await load();
    assert.equal(await page.title(),'Songloft 播放器');
    assert.equal(await page.locator('h1').innerText(),'Songloft 播放器');
    assert.equal(await page.locator('#networks option').count(),4);
    assert.equal(await page.isVisible('#custom'),false);
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth),true);
    await page.selectOption('#networks','ap-0');
    if (process.env.PREVIEW) await page.screenshot({path:process.env.PREVIEW,fullPage:true});
    await page.fill('#wifi','test-only-pass');
    await page.fill('[name=token]','example');
    rows.reverse();
    await rescan();
    assert.equal(await page.inputValue('#networks'),'ap-1');
    assert.equal(await page.inputValue('#wifi'),'test-only-pass');
    fail = true;
    await rescan();
    assert.match(await page.textContent('#hint'),/扫描失败/);
    assert.equal(await page.inputValue('#networks'),'ap-1');
    await page.click('#save');
    await page.getByText(/已提交/).waitFor();
    assert.equal(sent.ssid,'家里的 Wi-Fi');
    assert.equal(sent.wifi,'test-only-pass');
    assert.equal(sent.host,'192.168.1.20:58091');
    assert.equal(sent.token,'example');
    fail = false;
    await load();
    await page.selectOption('#networks','ap-0');
    assert.equal(await page.isDisabled('#wifi'),true);
    await page.fill('[name=token]','example');
    await page.click('#save');
    await page.getByText(/已提交/).waitFor();
    assert.equal(sent.ssid,'<Guest & Friends>');
    assert.equal(sent.wifi,'');
    rows = [];
    await load();
    assert.match(await page.textContent('#hint'),/未发现网络/);
    await page.selectOption('#networks','manual');
    await page.fill('#custom',' My Network ');
    await page.click('#setup summary');
    await page.fill('[name=user]','example');
    await page.fill('[name=password]','test-only');
    await page.click('#save');
    await page.getByText(/已提交/).waitFor();
    assert.equal(sent.ssid,' My Network ');
    assert.equal(sent.user,'example');
    assert.deepEqual(errors,[]);
    console.log('Mobile setup: scan, refresh, failures, open and hidden networks, submit PASS');
  } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode=1; });
