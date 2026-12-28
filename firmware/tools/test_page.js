// The setup page in a real browser against a made-up Brick: every ending, slow and lost answers, narrow
// screens, strange names, the whole city list, contrast and tap sizes.
// Usage: node tools/test_page.js [folder for pictures]      (needs playwright)
// The page served is the packed one in main/setup_page_data.h, the very bytes the Brick sends.
const fs = require('fs');
const path = require('path');
const http = require('http');
const zlib = require('zlib');
const { chromium } = require('playwright');

const root = path.join(__dirname, '..');
const shots = process.argv[2];
const header = fs.readFileSync(path.join(root, 'main/setup_page_data.h'), 'utf8');
const PAGE = Buffer.from(header.split('{')[1].split('}')[0].split(',').map(s => s.trim()).filter(Boolean).map(Number));

/* the city list, as portal_cities_json writes it */
const CITIES = [...fs.readFileSync(path.join(root, 'main/core/cities.h'), 'utf8')
  .matchAll(/\{ (\d+), -?\d+, -?\d+, (\d+), (\d+), \d+, "([^"]*)" \}/g)]
  .map(([, n, land, ground, name]) => +land === 9 && +ground === 2 ? [+n, name] : [+n, name, +land, +ground]);
const numberOf = name => CITIES.find(c => c[1] === name)[0];

const NETS = [
  { name: 'Al Diwan', bars: 4, open: false, unusable: false }, { name: 'Home 2.4', bars: 4, open: false, unusable: false },
  { name: 'Bayt Cafe', bars: 3, open: true, unusable: false }, { name: 'STC-WiFi-88C1', bars: 2, open: false, unusable: false },
  { name: 'Office', bars: 2, open: false, unusable: true }];

let brick;
const reset = more => {
  brick = { nets: NETS, mine: numberOf('Kuwait City'), script: ['trying', 'checking', 'done'], fail: 'none', saved: 'yes',
    savedAfter: 1, polls: 0, sent: [], scans: 0, stage: 'page', connect: null, lostStatus: false, delay: 0, ...more };
};
const server = http.createServer((req, res) => {
  const url = new URL(req.url, 'http://x');
  const json = o => setTimeout(() => {
    res.writeHead(200, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify(o));
  }, brick.delay);
  if (url.pathname === '/') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Content-Encoding': 'gzip', 'Cache-Control': 'no-store' });
    return res.end(PAGE);
  }
  if (url.pathname === '/networks') return json(brick.nets ? { ready: true, list: brick.nets } : { ready: false, list: [] });
  if (url.pathname === '/cities') {
    const reply = () => json({ mine: brick.mine, zone: brick.zone ?? brick.mine, list: CITIES });
    return setTimeout(reply, brick.citiesDelay || 0);
  }
  if (url.pathname === '/scan') { brick.scans++; return json({ ok: true }); }
  if (url.pathname === '/connect') {
    let body = '';
    req.on('data', d => { body += d; });
    return req.on('end', () => {
      brick.sent.push({ type: req.headers['content-type'], form: Object.fromEntries(new URLSearchParams(body)) });
      brick.by = brick.by || brick.sent[brick.sent.length - 1].form.id;
      if (brick.connect === 'lost') { brick.polls = 0; brick.sending = true; return req.socket.destroy(); }
      if (brick.connect) return json({ ok: false, error: brick.connect });
      brick.polls = 0;
      brick.sending = true;
      json({ ok: true });
    });
  }
  if (url.pathname === '/status') {
    if (!brick.sending) return json({ stage: brick.stage, fail: 'none', saved: '' });
    if (brick.lostStatus && brick.polls >= brick.lostStatus) return req.socket.destroy();
    /* each step of the script is told twice, so that a slow page sees it */
    const at = Math.min(Math.floor(brick.polls++ / 2), brick.script.length - 1), stage = brick.script[at];
    const done = stage === 'done', late = brick.polls - 2 * (brick.script.length - 1) > brick.savedAfter;
    brick.stage = stage;
    return json({ stage, fail: done || stage === 'failed' ? brick.fail : 'none', saved: done && late ? brick.saved : '', by: brick.by });
  }
  res.writeHead(302, { Location: '/' });
  res.end();
});

let failed = 0, checks = 0;
const check = (ok, what) => { checks++; if (!ok) { failed++; console.log('FAILED: ' + what); } };

(async () => {
  await new Promise(r => server.listen(0, '127.0.0.1', r));
  const base = `http://127.0.0.1:${server.address().port}/`;
  const browser = await chromium.launch();
  const errors = [], outside = [];
  const open = async (opts = {}) => {
    const ctx = await browser.newContext({ viewport: { width: 390, height: 760 }, deviceScaleFactor: 2,
      timezoneId: 'Asia/Kuwait', ...opts });
    const page = await ctx.newPage();
    if (opts.clock !== false) await page.clock.setFixedTime(new Date(opts.at || '2026-12-24T10:30:00+03:00'));
    page.on('pageerror', e => errors.push(String(e)));
    page.on('dialog', d => { errors.push('a dialog: ' + d.message()); d.dismiss(); });
    page.on('request', r => { if (!r.url().startsWith(base) && !r.url().startsWith('data:')) outside.push(r.url()); });
    await page.goto(base);
    return page;
  };
  const title = page => page.textContent('h1');
  const waitTitle = (page, want, ms = 30000) =>
    page.waitForFunction(w => document.querySelector('h1')?.textContent === w, want, { timeout: ms })
      .then(() => true, async () => { console.log(`  waited for "${want}", screen says "${await title(page)}"`); return false; });
  const picture = async (page, name) => { if (shots) await page.screenshot({ path: path.join(shots, name + '.png') }); };
  const wide = page => page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
  /* every control tall enough for a finger */
  const small = page => page.evaluate(() => [...document.querySelectorAll('button,input')]
    .filter(e => e.offsetParent !== null || getComputedStyle(e).position === 'absolute')
    .filter(e => !e.hidden && e.getBoundingClientRect().height > 0)
    .filter(e => e.getBoundingClientRect().height < 44 || e.getBoundingClientRect().width < 44)
    .map(e => e.outerHTML.slice(0, 80)));
  /* the lowest contrast of any text against the flat colour behind it */
  const contrast = page => page.evaluate(() => {
    const lum = c => c.slice(0, 3).map(v => v / 255).map(v => v <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4)
      .reduce((s, v, i) => s + v * [.2126, .7152, .0722][i], 0);
    const rgba = s => { const m = s.match(/[\d.]+/g).map(Number); return [m[0], m[1], m[2], m.length > 3 ? m[3] : 1]; };
    const behind = e => { for (; e; e = e.parentElement) { const c = rgba(getComputedStyle(e).backgroundColor); if (c[3] > .5) return c; } return [11, 11, 13, 1]; };
    let worst = 99, where = '';
    for (const e of document.querySelectorAll('h1,p,i,small,button,input')) {
      if (e.closest('.city') || e.closest('.hide') || e.classList.contains('hide') || !e.getBoundingClientRect().height) continue;
      const text = e.matches('input') ? e.value || e.placeholder : [...e.childNodes].filter(n => n.nodeType === 3).map(n => n.textContent).join('').trim();
      if (!text) continue;
      const a = lum(rgba(getComputedStyle(e).color)), b = lum(behind(e)), ratio = (Math.max(a, b) + .05) / (Math.min(a, b) + .05);
      if (ratio < worst) worst = ratio, where = text.slice(0, 40);
    }
    return { worst, where };
  });
  let lowest = 99, lowestAt = '';
  const look = async (page, name) => {
    await picture(page, name);
    check(await wide(page) <= 0, `${name}: scrolls sideways by ${await wide(page)}`);
    const tiny = await small(page);
    check(!tiny.length, `${name}: under 44 px: ${tiny.join(' | ')}`);
    const c = await contrast(page);
    if (c.worst < lowest) lowest = c.worst, lowestAt = `${name}: ${c.where}`;
    check(c.worst >= 4.5, `${name}: ${c.worst.toFixed(2)} to 1 on "${c.where}"`);
  };
  const bars = page => page.evaluate(() => [...document.querySelectorAll('#steps i')].map(e => e.className || '-').join(' '));
  const net = (page, name) => page.locator('.net', { hasText: name }).first();
  const join = async (page, password = 'example-password', name = 'Home 2.4') => {
    await net(page, name).click();
    await page.fill('#wifi-pw', password);
    await page.click('#go');
  };

  /* it works, at both widths */
  for (const width of [390, 320]) {
    reset({ script: ['trying', 'checking', 'done'], savedAfter: 2 });
    const page = await open({ viewport: { width, height: width === 320 ? 568 : 760 } });
    await net(page, 'Home 2.4').waitFor();
    await page.waitForTimeout(200);
    check(await title(page) === 'Choose your Wi-Fi', 'first screen: ' + await title(page));
    check((await page.textContent('#city')).includes('Kuwait City'), 'the city from the zone');
    check(await net(page, 'Office').isDisabled(), 'a company network can be chosen');
    await look(page, `pick-${width}`);
    await net(page, 'Home 2.4').click();
    check(await page.isDisabled('#go'), 'Connect with no password');
    await page.fill('#wifi-pw', 'short');
    check(await page.isDisabled('#go'), 'Connect with 5 characters');
    await page.fill('#wifi-pw', 'example-password');
    check(await page.isEnabled('#go'), 'Connect stays off');
    await look(page, `password-${width}`);
    await page.click('[aria-label="Show password"]');
    check(await page.getAttribute('#wifi-pw', 'type') === 'text', 'the password is not shown');
    await page.click('#go');
    check(await waitTitle(page, 'Connecting'), 'no connecting screen');
    const seen = [];
    for (let i = 0; i < 60 && await title(page) === 'Connecting'; i++) {
      const b = await bars(page), stage = brick.stage;
      if (!seen.length || seen[seen.length - 1].b !== b) seen.push({ b, stage });
      /* a bar is full only once the Brick has said so */
      const full = b.split(' ').filter(c => c === 'ok').length;
      check(full <= { page: 0, trying: 0, checking: 1, done: brick.polls > 2 * 2 + brick.savedAfter ? 3 : 2 }[stage],
        `${full} bars full while the Brick says ${stage}`);
      if (b === 'ok on -') await look(page, `connecting-${width}`);
      await page.waitForTimeout(150);
    }
    check(seen.map(s => s.b).join(', ') === 'on - -, ok on -, ok ok on, ok ok ok', 'the bars went ' + seen.map(s => s.b).join(', '));
    check(await waitTitle(page, 'Your Brick is connected'), 'no end');
    await look(page, `done-${width}`);
    const form = brick.sent[0].form;
    check(brick.sent.length === 1 && brick.sent[0].type === 'application/x-www-form-urlencoded', 'how it was sent');
    check(form.ssid === 'Home 2.4' && form.pass === 'example-password' && form.tz === 'Asia/Kuwait' && form.off === '180'
      && +form.city === numberOf('Kuwait City'), 'what was sent: ' + JSON.stringify(Object.keys(form)));
    check(await page.isDisabled('#city'), 'the city can still be changed at the end');
    await page.context().close();
  }

  /* each way it fails */
  reset({ script: ['trying', 'failed'], fail: 'password' });
  let page = await open();
  await join(page);
  check(await waitTitle(page, 'Wrong password'), 'wrong password');
  check(await page.inputValue('#wifi-pw') === 'example-password', 'what was typed is gone');
  check((await page.textContent('#oops')).startsWith('Check it'), 'no reason under the field');
  await look(page, 'wrong-password');
  reset({});
  await page.fill('#wifi-pw', 'another-password');
  await page.click('#go');
  check(await waitTitle(page, 'Your Brick is connected'), 'the second try');
  await page.context().close();
  for (const [fail, want] of [['nointernet', 'No internet'], ['notfound', 'Network not found'], ['other', 'Couldn’t connect']]) {
    reset({ script: ['trying', 'failed'], fail });
    page = await open();
    await join(page);
    check(await waitTitle(page, want), fail);
    await look(page, fail);
    reset({ script: ['trying', 'failed'], fail });
    await page.getByRole('button', { name: 'Try again' }).click();
    check(await waitTitle(page, want) && brick.sent.length === 1 && brick.sent[0].form.pass === 'example-password', fail + ': try again');
    await page.getByRole('button', { name: 'Choose another network' }).click();
    check(await title(page) === 'Choose your Wi-Fi', fail + ': another network');
    await page.context().close();
  }

  reset({ fail: 'nointernet' });      /* on, but the time server never answered */
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Connected, without a clock'), 'no clock');
  check(!(await page.textContent('#view')).includes('Time1'), 'a time where there is no clock');
  await look(page, 'no-clock');
  await page.context().close();

  reset({ saved: 'no' });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected'), 'not saved: no end');
  check((await page.textContent('#view')).includes('couldn’t save'), 'a failed save is not told');
  await look(page, 'not-saved');
  brick.saved = 'yes';      /* the Brick's next try at saving took */
  check(await page.waitForFunction(() => !document.querySelector('#view').textContent.includes('couldn’t save'), null,
    { timeout: 15000 }).then(() => true, () => false), 'a later save is not told');
  await page.context().close();

  /* the cities answer only after Connect: the city named is the one the Brick will use */
  reset({ mine: numberOf('Tokyo'), zone: numberOf('Kuwait City'), citiesDelay: 1500 });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected'), 'late cities: no end');
  const told = await page.textContent('#view');
  check(brick.sent[0].form.city === '0' && told.includes('Kuwait City') && !told.includes('Tokyo'),
    'a late city list: ' + brick.sent[0].form.city + ' sent, told ' + told);
  await page.context().close();

  /* the request that never arrived, an answer that did not, setup closed, the phone lost */
  reset({ script: ['waiting'] });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Enter the password'), 'a lost request: no form');
  check((await page.textContent('#oops')).includes('reach') && await page.inputValue('#wifi-pw') === 'example-password', 'a lost request');
  await look(page, 'lost-request');
  await page.context().close();

  reset({ connect: 'lost' });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected'), 'a lost answer to Connect');
  await page.context().close();

  reset({ connect: 'A Wi-Fi password has at least 8 characters.' });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Enter the password'), 'refused: no form');
  check((await page.textContent('#oops')).includes('at least 8'), 'why it was refused');
  await page.context().close();

  reset({ script: ['off'] });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Setup is closed'), 'setup closed');
  await look(page, 'closed');
  await page.context().close();

  reset({ script: ['trying'], lostStatus: 2 });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Your phone lost the Brick'), 'the phone lost');
  await look(page, 'phone-lost');
  await page.context().close();

  reset({ saved: '', savedAfter: 99, lostStatus: 6 });     /* it said done, then its network closed */
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected'), 'done, then gone');
  check((await page.textContent('#view')).includes('didn’t say whether'), 'a save never heard of passes for done');
  await look(page, 'save-unheard');
  await page.context().close();

  /* slow answers, slower than the page's patience for one */
  reset({ delay: 1500 });
  page = await open();
  await net(page, 'Home 2.4').waitFor();
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected', 60000), 'slow answers');
  await page.context().close();

  /* opened again in the middle of a try */
  reset({ sending: true, stage: 'checking', script: ['checking', 'checking', 'done'] });
  page = await open();
  check(await waitTitle(page, 'Your Brick is connected'), 'opened again');
  /* a try this page did not send: nothing is named */
  check(!(await page.textContent('#view')).includes('Wi-Fi') && !(await page.isVisible('#city')), 'another try is given a name');
  await look(page, 'done-not-ours');
  await page.context().close();
  reset({ sending: true, stage: 'trying', script: ['trying', 'failed'], fail: 'password' });
  page = await open();
  check(await waitTitle(page, 'Couldn’t connect'), 'another try, failed');
  check(await page.getByRole('button', { name: 'Try again' }).count() === 0, 'another try can be sent again');
  await page.context().close();
  /* another phone's try goes in while this one's is being told: not this one's success */
  reset({ by: '1' });
  page = await open();
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected'), 'overtaken');
  check(!(await page.textContent('#view')).includes('Home 2.4'), 'another try passes for this one');
  await page.context().close();
  /* "Not listed" shows what the Brick will use: the time zone's city */
  reset({});
  page = await open();
  await net(page, 'Home 2.4').waitFor();
  await page.click('#city');
  await page.getByRole('button', { name: 'Not listed' }).click();
  check((await page.textContent('#city')).includes('Kuwait City'), 'not listed: ' + await page.textContent('#city'));
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected') && brick.sent[0].form.city === '0'
    && (await page.textContent('#view')).includes('Kuwait City'), 'not listed, at the end');
  await page.context().close();

  /* an open network goes at once; another network is typed */
  reset({});
  page = await open();
  await net(page, 'Bayt Cafe').click();
  check(await waitTitle(page, 'Your Brick is connected'), 'an open network');
  check(brick.sent[0].form.ssid === 'Bayt Cafe' && brick.sent[0].form.pass === '', 'an open network sent');
  await page.context().close();
  reset({});
  page = await open();
  await net(page, 'Other network').click();
  check(await page.isDisabled('#go'), 'Connect with no name');
  await page.fill('#net-name', 'Hidden net');
  check(await page.isEnabled('#go'), 'another network with no password');
  await page.fill('#wifi-pw', '1234');
  check(await page.isDisabled('#go'), 'another network with 4 characters');
  await page.fill('#wifi-pw', '12345678');
  await look(page, 'other-network');
  await page.press('#wifi-pw', 'Enter');
  check(await waitTitle(page, 'Your Brick is connected'), 'another network');
  check(brick.sent[0].form.ssid === 'Hidden net', 'its name');
  await page.context().close();

  /* names are text: long, emoji, markup; forty of them */
  const odd = ['A very long network name 32 byte', '☕ Café 🧱 Wi-Fi', '<img src=x onerror=alert(1)>', '"}]</script><b>x',
    '$& $1 {name}', '   spaces   '];
  reset({ nets: [...odd, ...Array.from({ length: 40 - odd.length }, (_, i) => 'Network ' + i)]
    .map((name, i) => ({ name, bars: 1 + i % 4, open: i % 3 === 0, unusable: false })) });
  page = await open({ viewport: { width: 320, height: 568 } });
  await net(page, 'Network 33').waitFor();
  const names = await page.$$eval('.net i', a => a.map(e => e.textContent));
  check(names.length === 41 && odd.every((n, i) => names[i] === n), 'the names as sent');
  check(await page.$$eval('#view img, #view b', a => a.length) === 0, 'a name became markup');
  await look(page, 'forty-320');
  await net(page, '$& $1').click();
  await page.fill('#wifi-pw', 'example-password').catch(() => {});
  await page.click('#go').catch(() => {});
  check(await waitTitle(page, 'Your Brick is connected'), 'a name with signs');
  check((await page.textContent('#view')).includes('$& $1 {name}'), 'the name at the end');
  await page.context().close();

  /* the whole city list */
  reset({});
  page = await open();
  await net(page, 'Home 2.4').waitFor();
  await page.click('#city');
  check(await title(page) === 'Choose your city', 'the city screen');
  check(await page.$$eval('.group .net', a => a.length) === CITIES.length + 1, 'not every city: ' + CITIES.length);
  await look(page, 'cities');
  await page.fill('#find', 'tok');
  check(await page.$$eval('.group .net', a => a.map(e => e.textContent)).then(a => a.includes('Tokyo') && a.length < 5), 'search');
  await net(page, 'Tokyo').click();
  check(await title(page) === 'Choose your Wi-Fi' && (await page.textContent('#city')).includes('Tokyo'), 'the city chosen');
  await page.waitForTimeout(200);
  await look(page, 'tokyo');
  await join(page);
  check(await waitTitle(page, 'Your Brick is connected') && +brick.sent[0].form.city === numberOf('Tokyo'), 'the chosen city is sent');
  await page.context().close();

  /* nothing found, and a zone that is no place */
  reset({ mine: 0 });
  page = await open();
  await net(page, 'Home 2.4').waitFor();
  check((await page.textContent('#city')).includes('Choose your city'), 'no city from the zone');
  await page.context().close();
  reset({ nets: [] });
  page = await open();
  await page.locator('.group').waitFor();
  check((await page.textContent('#view')).includes('No networks found.') && await page.locator('.net').count() === 1, 'an empty list');
  await page.getByRole('button', { name: 'Search again' }).click();
  await page.waitForTimeout(300);
  check(brick.scans === 1, 'looking again');
  await page.context().close();

  /* every picture, day and night, and the city's name on it */
  let cityLowest = 99;
  for (const [tag, at] of [['day', '2026-12-24T12:00:00+03:00'], ['dawn', '2026-12-24T06:20:00+03:00'],
    ['sunset', '2026-12-24T16:45:00+03:00'], ['night', '2026-12-24T21:00:00+03:00']]) {
    for (const city of ['Kuwait City', 'Dubai', 'Riyadh', 'Cairo', 'London', 'Paris', 'New York', 'Beijing', 'Tokyo', 'Abidjan']) {
      reset({ mine: numberOf(city) });
      page = await open({ at, reducedMotion: 'reduce' });
      await page.waitForFunction(c => document.querySelector('#city').textContent.includes(c), city);
      await page.waitForTimeout(150);
      if (shots && (city === 'Kuwait City' || tag === 'day')) await picture(page, `scene-${city.replace(/ /g, '')}-${tag}`);
      /* the lightest thing behind the city's name: the picture with the name taken off */
      const box = await page.locator('#city').boundingBox();
      await page.evaluate(() => { document.querySelector('#city').style.visibility = 'hidden'; });
      const under = await page.screenshot({ clip: box });
      const light = await page.evaluate(async b64 => {
        const img = new Image(); img.src = 'data:image/png;base64,' + b64; await img.decode();
        const c = document.createElement('canvas'); c.width = img.width; c.height = img.height;
        const x = c.getContext('2d'); x.drawImage(img, 0, 0);
        const d = x.getImageData(0, 0, c.width, c.height).data;
        const lin = v => (v /= 255) <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4;
        let most = 0;
        for (let i = 0; i < d.length; i += 4) most = Math.max(most, .2126 * lin(d[i]) + .7152 * lin(d[i + 1]) + .0722 * lin(d[i + 2]));
        return most;
      }, under.toString('base64'));
      const ratio = 1.05 / (light + .05);
      cityLowest = Math.min(cityLowest, ratio);
      check(ratio >= 4.5, `${city} ${tag}: the city's name at ${ratio.toFixed(2)} to 1`);
      await page.context().close();
    }
  }

  /* reduced motion: the picture holds still */
  reset({});
  page = await open({ reducedMotion: 'reduce' });
  await net(page, 'Home 2.4').waitFor();
  await page.waitForFunction(() => document.querySelector('#city').textContent.includes('Kuwait'));
  await page.waitForTimeout(200);
  const one = await page.evaluate(() => document.querySelector('#sky').toDataURL());
  await page.waitForTimeout(1200);
  check(one === await page.evaluate(() => document.querySelector('#sky').toDataURL()), 'it moves with reduced motion');
  await page.context().close();

  /* the keyboard takes half the screen: Connect stays in view */
  reset({});
  page = await open({ viewport: { width: 390, height: 760 } });
  await net(page, 'Home 2.4').click();
  await page.setViewportSize({ width: 390, height: 380 });
  await page.waitForTimeout(800);
  const go = await page.locator('#go').boundingBox();
  check(go.y >= 0 && go.y + go.height <= 380, `Connect at ${go.y.toFixed(0)} with 380 px left`);
  check(await page.evaluate(() => document.activeElement.id) === 'wifi-pw', 'the field lost the cursor');
  await picture(page, 'keyboard');
  await page.context().close();

  check(!errors.length, 'errors on the page: ' + errors.join(' | '));
  check(!outside.length, 'asked for something outside: ' + outside.join(' '));
  console.log(`page: ${PAGE.length} bytes packed, ${zlib.gunzipSync(PAGE).length} unpacked, ${CITIES.length} cities`);
  console.log(`lowest contrast of text on black ${lowest.toFixed(2)} to 1 (${lowestAt}); of the city's name on the picture ${cityLowest.toFixed(2)} to 1`);
  console.log(`${checks} checks, ${failed} failed`);
  await browser.close();
  server.close();
  process.exit(failed ? 1 : 0);
})().catch(e => { console.error(e); process.exit(1); });
