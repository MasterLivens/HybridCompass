/* Renders the page that hc_web.c actually serves, in a fake DOM, against
 * fixture status.json payloads.  hc_web.c cannot be compiled for the host (it
 * needs esp_http_server), so this checks the part that only fails at runtime
 * in a browser: the JavaScript in PAGE[].
 *
 *   node host_test/web_dom_check.js <page.html>
 *
 * Three scenarios, because the compass must be honest in all of them:
 *   1. a published GNSS fix  -> needle rotates to the heading, RTK FIXED
 *   2. valid=false, heading null -> needle parked + dimmed, SUPPRESSED, and
 *      NO plausible-looking angle anywhere (the 0.0/NaN lie guard)
 *   3. fetch failure         -> "no data", never stale numbers silently kept
 * Exits non-zero and prints FAIL lines on any violation. */
'use strict';
const fs = require('fs');
const vm = require('vm');

const page = fs.readFileSync(process.argv[2], 'utf8');
const m = page.match(/<script>([\s\S]*)<\/script>/);
if (!m) { console.log('FAIL: no <script> in the served page'); process.exit(1); }

const fixed = {
  ip: '192.168.6.164', up: 123,
  src: 'GNSS', valid: true, fix: true,
  hdg_true: 211.55, hdg_mag: 214.21,
  gnsshd: 211.5, maghdg: 217.5, magcalhd: 217.5, magdec: -3.0,
  nsat: 30, gnssage: 42,
  lat: 22.7096340, lon: 114.3891550, posage: 483,
  magcal: 'stored', calrun: false, caln: 0, calspan: [0, 0, 0],
  rssi: -73, wifi: 'STA up', udp: 'pushing (18100)', hz: 20, url: 'hybridcompass.local',
  gbaud: 460800, kbps: [2.3, 1.2], pct: [5, 3], nmea: [30011, 4], ckerr: [5086, 0],
  mod0: 'LC29HEANR11A03S_RSA', mod1: '',
  bl: 0.726, acc: 0.52, qual: 4,
  gnssfixed: true, gnssscore: 100, magscore: 92,
  gnssinnov: 0.3, maginnov: 0.5, accshock: false, imuok: true,
  gnssreject: 0, magreject: 0, gnssgate: '',
  pps: [1, 0], B: 135.5, magT: 21.8, errs: [0, 0],
  magage: 19, bvalid: true, bridge: 12.3, gate: 'gate ok',
  out: [1234, 43, 6810], baud0183: 115200,
  cfgbl: 730, dec: -3.0, myaw: -170.2, hofs: 0.0,
  heap: 116000
};
const suppressed = {
  ip: '192.168.6.164', up: 124,
  src: 'none', valid: false, fix: false,
  hdg_true: null, hdg_mag: null,
  gnsshd: 133.9, maghdg: 326.5, magcalhd: null, magdec: -3.0,
  nsat: 0, gnssage: -1,
  lat: null, posage: -1,
  magcal: 'none', calrun: false, caln: 0, calspan: [0, 0, 0],
  rssi: -73, wifi: 'STA up', udp: 'off', hz: 5, url: 'hybridcompass.local',
  gbaud: 460800, kbps: [2.1, 1.2], pct: [4, 3], nmea: [120, 2], ckerr: [20, 0],
  mod0: 'LC29HEANR11A03S_RSA', mod1: '',
  bl: null, acc: null, qual: 0,
  gnssfixed: false, gnssscore: 0, magscore: 0,
  gnssinnov: null, maginnov: null, accshock: false, imuok: true,
  gnssreject: 0, magreject: 0, gnssgate: 'module not Fixed (qual=0 valid=0)',
  pps: [0, 0], B: 135.2, magT: 21.9, errs: [0, 0],
  magage: -1, bvalid: false, bridge: 0.0,
  gate: 'NOT CALIBRATED - long-press BOOT to start the 3-D calibration',
  out: [0, 0, 0], baud0183: 115200,
  cfgbl: 730, dec: -3.0, myaw: -170.2, hofs: 0.0,
  heap: 116000
};

const els = {};
function elem(id) {
  if (!els[id]) els[id] = { id: id, innerHTML: '', textContent: '', style: {} };
  return els[id];
}
const document = { getElementById: elem };
let bad = 0;
function check(name, cond) { if (!cond) { console.log('FAIL: ' + name); bad++; } }

let payload = null;   // what the page's fetch() resolves with
const ctx = {
  document: document,
  setInterval: function () { return 0; },   // do not loop
  encodeURIComponent: encodeURIComponent,
  Number: Number, isFinite: isFinite,
  console: console,
  fetch: async function (u) {
    if (u.indexOf('/status.json') < 0) throw new Error('unexpected fetch ' + u);
    if (payload === 'throw') throw new TypeError('network down');
    return { json: async function () { return payload; } };
  }
};
/* The page ends with setInterval(tick,500);tick() - swap the auto-call for a
 * handle so the harness can drive tick() itself, once per scenario. */
const body = m[1].replace(/tick\(\)\s*$/, 'globalThis.__tick=tick;');
vm.runInNewContext('(async function(){' + body + '})()', ctx);

(async function () {
  /* ---- 1: published fixed heading ---- */
  payload = fixed;
  await ctx.__tick();
  const ang = el => { const k = /rotate\((-?[\d.]+)deg\)/.exec(el.style.transform || '');
                      return k === null ? NaN : Number(k[1]); };
  const near = (a, b) => Math.abs(((a - b) % 360 + 540) % 360 - 180) < 0.01;
  check('needle rotates to the heading', near(ang(els.pin), 211.55));
  check('needle full opacity when published', els.pin.style.opacity === '1');
  check('magnetometer needle plotted at magnetic+declination (=true est)',
        near(ang(els.pin2), 214.5) && els.pin2.style.display !== 'none');
  check('legend names both needles with their own angles',
        els.lg.innerHTML.indexOf('GNSS 211.5&#176;') >= 0 &&
        els.lg.innerHTML.indexOf('MAG 217.5&#176; magnetic') >= 0);
  check('big readout shows the heading', els.hdg.innerHTML.indexOf('211.6&#176;') >= 0);
  check('state says RTK FIXED and published',
        els.st.innerHTML.indexOf('RTK FIXED') >= 0 &&
        els.st.innerHTML.indexOf('published') >= 0);
  check('sv count and sample age shown',
        els.st.innerHTML.indexOf('sv 30') >= 0 &&
        els.st.innerHTML.indexOf('42 ms old') >= 0);
  check('aux line has mag heading, position, cal and radio',
        els.aux.innerHTML.indexOf('mag 214.2&#176;') >= 0 &&
        els.aux.innerHTML.indexOf('22.709634, 114.389155') >= 0 &&
        els.aux.innerHTML.indexOf('magcal stored') >= 0 &&
        els.aux.innerHTML.indexOf('STA up -73 dBm') >= 0);
  /* the diagnostics block answers the classic bench questions - every row */
  const dx = els.dx.textContent;
  check('dx: GNSS link row carries the counts',
        dx.indexOf('a1 2.3 kB/s (5% of 460800) nmea 30011 ckerr 5086') >= 0);
  check('dx: module version row', dx.indexOf('LC29HEANR11A03S_RSA') >= 0 &&
        dx.indexOf('no reply on a2') >= 0);
  check('dx: TAR row shows measured baseline against the configured one',
        dx.indexOf('qual 4') >= 0 && dx.indexOf('bl 0.726 m (cfg 0.730)') >= 0);
  check('dx: TAR row carries reliability score/innovation/gate state',
        dx.indexOf('score 100') >= 0 && dx.indexOf('innov 0.3 deg') >= 0 &&
        dx.indexOf('gated ok') >= 0);
  check('dx: sensors row PPS lock and errors',
        dx.indexOf('PPS a1 LOCK a2 free') >= 0 && dx.indexOf('imu/mag err 0/0') >= 0);
  check('dx: compass row carries heading age, cal state, bridge, gate',
        dx.indexOf('hdg 217.5 19ms  cal stored  bridge 12.3 uT  gate ok') >= 0 &&
        dx.indexOf('score 92') >= 0);
  check('dx: output counters', dx.indexOf('N2K tx 1234 err 43') >= 0);
  check('dx: effective config values',
        dx.indexOf('bl 730 mm  dec -3  myaw -170.2') >= 0);
  check('dx: system row', dx.indexOf('free heap 113 kB') >= 0);
  check('push-rate selector initialised from status.json',
        els.hz.value === '20');
  check('mag cal button shows start and stored state',
        els.calb.textContent === 'start' && els.cals.textContent === 'stored');

  /* ---- 1b: wrap-around continuity (the classic needle bug: 359 -> 1 used
     * to animate 358 degrees the WRONG way round). The applied rotation must
     * take the short arc: |delta| <= 180 per frame, angle still correct. ---- */
  { const a0 = ang(els.pin);
    payload = Object.assign({}, fixed, { hdg_true: 359.9, gnsshd: 359.9 });
    await ctx.__tick();
    const a1 = ang(els.pin);
    payload = Object.assign({}, fixed, { hdg_true: 0.2, gnsshd: 0.2 });
    await ctx.__tick();
    const a2 = ang(els.pin);
    check('wrap 359.9 -> 0.2 keeps the short arc (|delta|<=180)',
          Math.abs(a1 - a0) <= 180 && Math.abs(a2 - a1) <= 180 &&
          Math.abs(a2 - a1) < 5);
    check('after wrap the needle still points at 0.2 deg', near(a2, 0.2));
  }

  /* ---- 1c: magnetometer calibration running, spans updating ---- */
  payload = Object.assign({}, fixed, {
    magcal: 'none', calrun: true, caln: 1234, calspan: [42.1, 36.7, 44.2],
    magcalhd: null
  });
  await ctx.__tick();
  check('cal running: button turns into stop+store',
        els.calb.textContent === 'stop+store');
  check('cal running: sample count and per-axis spans shown',
        els.cals.textContent.indexOf('n 1234') >= 0 &&
        els.cals.textContent.indexOf('span 42/37/44') >= 0);

  /* ---- 1d: indoor MAG source: red GNSS needle must NOT masquerade as GNSS,
     * blue needle uses calibrated compass heading and tracks at true rate ---- */
  payload = Object.assign({}, fixed, {
    src: 'MAG', valid: true, fix: false, qual: 5,
    hdg_true: 214.5, hdg_mag: 217.5,
    gnsshd: 64.8, maghdg: 229.7, magcalhd: 217.5, magdec: -3.0
  });
  await ctx.__tick();
  check('indoor MAG: red GNSS needle is hidden even with a Float gnsshd value',
        els.pin.style.opacity === '0' &&
        els.lg.innerHTML.indexOf('GNSS -- (unfixed)') >= 0 &&
        els.lg.innerHTML.indexOf('64.8') < 0);
  check('indoor MAG: blue needle uses calibrated heading, not raw diagnostic',
        near(ang(els.pin2), 214.5) &&
        els.lg.innerHTML.indexOf('MAG 217.5&#176; magnetic') >= 0);
  check('indoor MAG: published heading still shows and says compass/published',
        els.hdg.innerHTML.indexOf('214.5&#176;') >= 0 &&
        els.st.innerHTML.indexOf('compass') >= 0 &&
        els.st.innerHTML.indexOf('published') >= 0);
  check('indoor MAG: diagnostics Compass row shows calibrated heading',
        els.dx.textContent.indexOf('hdg 217.5') >= 0);

  /* ---- 2: suppressed / no data at all ---- */
  for (const id in els) { els[id].innerHTML = ''; els[id].textContent = ''; els[id].style = {}; }
  payload = suppressed;
  await ctx.__tick();
  check('suppressed: readout is blank, not 0', els.hdg.innerHTML === '--');
  check('suppressed: GNSS needle hides when not Fixed (no raw float needle)',
        els.pin.style.opacity === '0' &&
        els.lg.innerHTML.indexOf('GNSS -- (unfixed)') >= 0 &&
        els.lg.innerHTML.indexOf('133.9') < 0);
  check('suppressed: magnetic needle still shown (it is a measurement, not an output)',
        els.pin2.style.display !== 'none' &&
        near(ang(els.pin2), 323.5));
  check('suppressed: legend shows MAG and marks GNSS unfixed',
        els.lg.innerHTML.indexOf('GNSS -- (unfixed)') >= 0 &&
        els.lg.innerHTML.indexOf('MAG 326.5&#176;') >= 0);
  check('suppressed: says SUPPRESSED and no source',
        els.st.innerHTML.indexOf('SUPPRESSED') >= 0 &&
        els.st.innerHTML.indexOf('no source') >= 0);
  check('suppressed: says no GNSS data instead of an age',
        els.st.innerHTML.indexOf('no GNSS data') >= 0);
  check('suppressed: says no position',
        els.aux.innerHTML.indexOf('no position') >= 0);
  check('suppressed: cal button idle and says not calibrated',
        els.calb.textContent === 'start' &&
        els.cals.textContent === 'not calibrated');
  ['hdg', 'st', 'aux', 'id', 'lg'].forEach(function (id) {
    const v = els[id].innerHTML + ' ' + els[id].textContent;
    check('suppressed: #' + id + ' renders a fabricated number',
          !/\b0\.0+\b/.test(v) && !/NaN|undefined|null/.test(v));
  });

  /* the suppressed fixture: no baseline, qual 0, no outputs - and NO
   * fabricated numbers hiding in the diagnostics text either */
  check('dx suppressed: qual 0 and no baseline instead of zeroes',
        els.dx.textContent.indexOf('qual 0') >= 0 &&
        els.dx.textContent.indexOf('bl -- m') >= 0);
  check('dx suppressed: compass row says WHY the needle is not trusted',
        els.dx.textContent.indexOf('cal none') >= 0 &&
        els.dx.textContent.indexOf('NOT CALIBRATED') >= 0 &&
        els.dx.textContent.indexOf('bridge measuring') >= 0);

  /* ---- 3: transport failure ---- */
  for (const id in els) { els[id].innerHTML = ''; els[id].textContent = ''; els[id].style = {}; }
  payload = 'throw';
  await ctx.__tick();
  check('fetch failure is announced', els.st.innerHTML.indexOf('no data from the device') >= 0);
  check('fetch failure counts retries', els.st.innerHTML.indexOf('1 fetch failed') >= 0);

  if (bad) { console.log(bad + ' failure(s)'); process.exit(1); }
  console.log('web compass page renders fixed/suppressed/offline from status.json: ok');
})();
