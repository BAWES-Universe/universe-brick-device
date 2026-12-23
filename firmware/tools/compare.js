// Draws the same moments in the approved mock and puts them beside the board's pictures.
// Usage: node tools/compare.js <mock index.html> <dir with brick_snap output> <out dir>
const fs = require('fs');
const path = require('path');
const { chromium } = require('playwright');

const [mock, ppmDir, outDir] = process.argv.slice(2);
if (!outDir) { console.error('usage: node tools/compare.js <mock> <ppm dir> <out dir>'); process.exit(2); }
const html = fs.readFileSync(mock, 'utf8').replace('window.__t={', `window.__x={
  draw(){g=screenCtx;g.setTransform(1,0,0,1,0,0);g.globalAlpha=1;dt=0;V[cur].draw();drawBits()},
  set now(v){now=v},set blinkT(v){blinkT=v},set mood(v){mood=v},get bits(){return bits},set dizzy(v){dizzy=v},set scene(v){scene=v},set cur(v){cur=v},ringApps};window.__t={`);

const moments = [
  ['01_sunset_rest', 'Sunset', 1.0], ['02_night_rest', 'Night', 7.4], ['03_rain_rest', 'Rain', 1.0], ['04_black_rest', 'Black', 1.0],
  ['05_blink', 'Sunset', 1.0, { blinkT: -0.05 }], ['06_poked', 'Sunset', 1.0, { B: { q: 0.22 } }],
  ['07_petted', 'Sunset', 1.3, { B: { pet: 1 } }], ['08_tickled', 'Sunset', 1.0, { B: { tk: 1 } }],
  ['09_held', 'Sunset', 1.0, { B: { held: true, x: 170, y: 250 }, P: { on: true, x: 170, y: 184 } }],
  ['10_flung_slow', 'Night', 2.5, { B: { free: true, x: 300, y: 270, vx: 300 } }],
  ['11_flung_fast', 'Rain', 2.5, { B: { free: true, x: 160, y: 260, vx: -900 } }],
  ['12_dizzy', 'Sunset', 1.0, { dizzy: 2 }], ['13_eyes_follow', 'Sunset', 1.0, { P: { on: true, x: 390, y: 120 } }],
  ['14_apps', 'Sunset', 5.0, { view: 'apps', sel: -1 }], ['15_apps_picked', 'Sunset', 5.0, { view: 'apps', sel: 0 }],
  ['16_game_ready', 'Sunset', 3.0, { view: 'flappy', F: { y: 210, v: 0, run: false, dead: 0, n: 0, p: [{ x: 430, g: 195 }, { x: 620, g: 242 }, { x: 810, g: 229 }] } }],
  ['17_game_flying', 'Sunset', 3.0, { view: 'flappy', F: { y: 235, v: -200, run: true, dead: 0, n: 12, p: [{ x: 96, g: 230 }, { x: 286, g: 262 }, { x: 476, g: 200 }] } }],
  ['18_game_over', 'Sunset', 3.0, { view: 'flappy', F: { y: 330, v: 500, run: false, dead: 1, n: 12, p: [{ x: 190, g: 230 }, { x: 286, g: 262 }, { x: 476, g: 200 }] } }],
  ['19_dozing', 'Sunset', 1.0, { mood: 'sleep', bits: [[291, 170], [300, 112]] }],
];

(async () => {
  fs.mkdirSync(outDir, { recursive: true });
  const browser = await chromium.launch();
  const page = await browser.newPage();
  const font = fs.readFileSync(path.join(__dirname, 'fonts/Rubik.ttf'));
  await page.addInitScript(() => { window.requestAnimationFrame = () => 0; });
  await page.route('**/*', r => {
    const url = r.request().url();
    if (url === 'http://mock/rubik.ttf') return r.fulfill({ contentType: 'font/ttf', body: font });
    if (url === 'http://mock/') return r.fulfill({ contentType: 'text/html', body: html });
    return r.abort();
  });

  for (const [name, scene, now, set = {}] of moments) {
    await page.goto('http://mock/');
    const mockUrl = await page.evaluate(async ([scene, now, set]) => {
      const f = new FontFace('Rubik', 'url(http://mock/rubik.ttf)', { weight: '300 900' });
      document.fonts.add(await f.load());
      const x = window.__x, t = window.__t, cv = document.getElementById('screen');
      cv.width = cv.height = 466;
      x.now = now; x.scene = scene; x.blinkT = 9; x.cur = 'home';
      t.B.x = 233; t.B.y = 318; t.B.q = 0;
      t.P.on = false;
      if (set.blinkT !== undefined) x.blinkT = set.blinkT;
      if (set.dizzy) x.dizzy = set.dizzy;
      if (set.mood) x.mood = set.mood;
      for (const [bx, by] of set.bits || []) x.bits.push({ x: bx, y: by, vx: 0, vy: 0, l: 1, c: '#c9d2ff', z: 8 });
      Object.assign(t.B, set.B || {});
      Object.assign(t.P, set.P || {});
      if (set.view === 'apps') {
        x.cur = 'apps'; x.ringApps.length = 0; x.ringApps.push('flappy');
        t.V.apps.t = 0; t.V.apps.sel = set.sel;
      }
      if (set.view === 'flappy') { x.cur = 'flappy'; Object.assign(t.V.flappy, set.F); }
      x.draw();
      return cv.toDataURL('image/png');
    }, [scene, now, set]);

    const ppm = fs.readFileSync(path.join(ppmDir, name + '.ppm'));
    const header = 'P6\n466 466\n255\n';
    const body = ppm.subarray(header.length);
    if (ppm.toString('latin1', 0, header.length) !== header || body.length !== 466 * 466 * 3)
      throw new Error(`${name}.ppm is not a complete 466x466 picture`);
    const [device, pair] = await page.evaluate(async ([rgb, mockUrl]) => {
      const bytes = Uint8Array.from(atob(rgb), c => c.charCodeAt(0));
      const dev = document.createElement('canvas'); dev.width = dev.height = 466;
      const k = dev.getContext('2d'), img = k.createImageData(466, 466);
      for (let i = 0; i < 466 * 466; i++) img.data.set([bytes[i * 3], bytes[i * 3 + 1], bytes[i * 3 + 2], 255], i * 4);
      k.putImageData(img, 0, 0);
      const m = new Image(); m.src = mockUrl; await m.decode();
      const c = document.createElement('canvas'); c.width = 466 * 2 + 24; c.height = 466 + 40;
      const p = c.getContext('2d');
      p.fillStyle = '#3a3a40'; p.fillRect(0, 0, c.width, c.height);
      p.font = '500 22px Rubik'; p.fillStyle = '#fff'; p.textAlign = 'center';
      p.fillText('Approved mock', 233, 28); p.fillText('Device code', 466 + 24 + 233, 28);
      // the round glass: what falls outside the circle is never seen
      for (const [picture, left] of [[m, 0], [dev, 466 + 24]]) {
        p.save(); p.beginPath(); p.arc(left + 233, 40 + 233, 233, 0, 7); p.clip();
        p.drawImage(picture, left, 40); p.restore();
      }
      return [dev.toDataURL('image/png'), c.toDataURL('image/png')];
    }, [body.toString('base64'), mockUrl]);
    const bytes = url => Buffer.from(url.split(',')[1], 'base64');
    fs.writeFileSync(path.join(outDir, name + '.png'), bytes(device));
    fs.writeFileSync(path.join(outDir, name + '_vs_mock.png'), bytes(pair));
  }
  await browser.close();
})();
