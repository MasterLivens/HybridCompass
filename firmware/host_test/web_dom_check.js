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
  nsat: 30, gnssage: 42,
  lat: 22.7096340, lon: 114.3891550, posage: 483,
  magcal: 'none', rssi: -73, wifi: 'STA up', udp: 'pushing (18100)'
};
const suppressed = {
  ip: '192.168.6.164', up: 124,
  src: 'none', valid: false, fix: false,
  hdg_true: null, hdg_mag: null,
  nsat: 0, gnssage: -1,
  lat: null, posage: -1,
  magcal: 'none', rssi: -73, wifi: 'STA up', udp: 'off'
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
  check('needle rotates to the heading',
        els.pin.style.transform === 'rotate(211.55deg)');
  check('needle full opacity when published', els.pin.style.opacity === '1');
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
        els.aux.innerHTML.indexOf('magcal none') >= 0 &&
        els.aux.innerHTML.indexOf('STA up -73 dBm') >= 0);

  /* ---- 2: suppressed / no data at all ---- */
  for (const id in els) { els[id].innerHTML = ''; els[id].textContent = ''; els[id].style = {}; }
  payload = suppressed;
  await ctx.__tick();
  check('suppressed: readout is blank, not 0', els.hdg.innerHTML === '--');
  check('suppressed: needle parked', els.pin.style.transform === 'rotate(0deg)');
  check('suppressed: needle dimmed', els.pin.style.opacity === '0.25');
  check('suppressed: says SUPPRESSED and no source',
        els.st.innerHTML.indexOf('SUPPRESSED') >= 0 &&
        els.st.innerHTML.indexOf('no source') >= 0);
  check('suppressed: says no GNSS data instead of an age',
        els.st.innerHTML.indexOf('no GNSS data') >= 0);
  check('suppressed: says no position',
        els.aux.innerHTML.indexOf('no position') >= 0);
  ['hdg', 'st', 'aux', 'id'].forEach(function (id) {
    const v = els[id].innerHTML + ' ' + els[id].textContent;
    check('suppressed: #' + id + ' renders a fabricated number',
          !/\b0\.0+\b/.test(v) && !/NaN|undefined|null/.test(v));
  });

  /* ---- 3: transport failure ---- */
  for (const id in els) { els[id].innerHTML = ''; els[id].textContent = ''; els[id].style = {}; }
  payload = 'throw';
  await ctx.__tick();
  check('fetch failure is announced', els.st.innerHTML.indexOf('no data from the device') >= 0);
  check('fetch failure counts retries', els.st.innerHTML.indexOf('1 fetch failed') >= 0);

  if (bad) { console.log(bad + ' failure(s)'); process.exit(1); }
  console.log('web compass page renders fixed/suppressed/offline from status.json: ok');
})();
