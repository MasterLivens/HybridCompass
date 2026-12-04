/* Renders the page that hc_web.c actually serves, in a fake DOM, against a
 * fixture status.json.  hc_web.c cannot be compiled for the host (it needs
 * esp_http_server), so this checks the part that only fails at runtime in a
 * browser: the JavaScript in PAGE[], and that every panel the page promises is
 * really filled.
 *
 *   node host_test/web_dom_check.js <page.html>
 *
 * Exits non-zero and prints FAIL lines when a panel is empty, mentions
 * "undefined", or loses a number the fixture says should be on screen. */
'use strict';
const fs = require('fs');
const vm = require('vm');

const page = fs.readFileSync(process.argv[2], 'utf8');
const m = page.match(/<script>([\s\S]*)<\/script>/);
if (!m) { console.log('FAIL: no <script> in the served page'); process.exit(1); }

/* Fixture: every key handler_status_json() is expected to emit, with values that
 * are all different from each other and from zero, so a wrong key shows up. */
const status = {
  id: 'HybridCompass fw 0.6.0-bench', ip: '192.168.6.164', up: 123,
  src: 'GNSS', valid: true, fix: true, magvalid: true, decset: true,
  hdg_true: 211.55, hdg_mag: 214.21, roll: -0.94, pitch: -0.62, rot: 0.168,
  rms: 0.1234, dds: 0.1951, worst: 0.2440,
  nsat: 16, ndd: 15, nchan: 40, nin: 16, nout: 0, funnel: [40, 26, 22, 17, 16],
  maghdg: 278.09,
  gnsshd: 197.20, gnsspt: -8.60, gnss2rms: 0.1705, gnss2sep: 77,
  gnssar: 211.55, magdec: -3.0, maghdgtrue: 275.09, hdgdiff: -77.9,
  gnssbasis: 'accepted fix', gnssevals: 1992, gnssage: 320, magage: 12, imuage: 8,
  gnssbaud: 115200, gnsskbps: [3.9, 3.4], gnssbus: [34, 30],
  pairwhy: 'ok', pairdt: 0, pairage1: 210, pairage2: 215, pairch: [33, 37],
  paircnt: [120, 3], itowdiff: 0.0,
  pairkey: '1PPS', pairpps: 0.007, pairedge: 0, pairlock: [1, 1],
  pairlok: [402, 401], pairlbad: [0, 0], pairresid: [0.4, -0.3],
  pairemit: [21, 24],
  lat: 22.709612, lon: 114.389179, alt: 130.7, acc: 4.9, posage: 480,
  posa: [22.7096340, 114.3891550, 127.2, 131.9, 4.7, 6.0, 483],
  posb: [22.7096180, 114.3891350, 128.4, 133.1, 7.7, 9.4, 492],
  f2f: [2.87, 224.6],
  B: 167.8, magT: 26.6, magcal: 'none', imuerr: 0, magerr: 0,
  pps1: '0 edges / 0 ns', pps2: '0 edges / 0 ns', skew: 0,
  rssi: -73, wifi: 'STA up', udp: 'off',
  svs: [[206, 72, 84, 36, 36, 19, '0002', 0.6796],
        [23, 60, 140, 43, 43, 11, '0021', 0.6268],
        [25, 55, 105, 46, 48, 10, '0420', 0.8315]]
};

const els = {};
function elem(id) {
  if (!els[id]) els[id] = { id: id, innerHTML: '', textContent: '' };
  return els[id];
}
const document = { getElementById: elem };
let bad = 0;
function check(name, cond) { if (!cond) { console.log('FAIL: ' + name); bad++; } }

/* No network here: feed the fixture straight to tick(), which is what the
 * setInterval in the page calls. */
const ctx = {
  document: document,
  setInterval: function () { return 0; },   // do not loop
  encodeURIComponent: encodeURIComponent,
  Number: Number, isFinite: isFinite,
  console: console,
  fetch: async function () { return { json: async function () { return status; } }; }
};
const body = m[1].replace(/tick\(\)\s*$/, 'await tick()');
vm.runInNewContext('(async function(){' + body + '})()', ctx);

setTimeout(function () {
  Object.keys(els).forEach(function (id) {
    const v = els[id].innerHTML + ' ' + els[id].textContent;
    check('panel #' + id + ' is empty', v.trim().length > 0);
    check('panel #' + id + ' contains undefined/nan where a number was supplied',
          !/undefined/.test(v));
  });
  const raw = els.raw.innerHTML;
  [['GNSS raw angle', '197.20'], ['pitch', '-8.60'], ['2nd best rms', '0.1705'],
   ['2nd best separation', '77'], ['AR fix', '211.55'],
   ['compass magnetic', '278.09'], ['declination', '-3.0'],
   ['compass true', '275.09'], ['GNSS - compass', '-77.9'],
   ['pairing reason', 'ok'], ['epoch offset', '0'],
   ['UART load kB/s', '3.9 / 3.4'], ['UART load share', '34 / 30'],
   ['UART line rate', '115200 bps'],
   ['nav time agreement', '0.000']].forEach(function (p) {
    check('raw panel is missing ' + p[0] + " '" + p[1] + "'", raw.indexOf(p[1]) >= 0);
  });
  check('raw panel does not name the sensors',
        raw.indexOf('GNSS carrier phase') >= 0 && raw.indexOf('Magnetometer') >= 0);
  check('sky table has the SV rows', /206/.test(els.sv.innerHTML) &&
        /0.6796/.test(els.sv.innerHTML));
  check('heading panel shows the published heading',
        els.hdg.innerHTML.indexOf('211.55') >= 0);
  check('raw panel states the 1PPS pairing key and the epoch-base proof',
        els.raw.innerHTML.indexOf('pairing key</td><td>1PPS<') >= 0 &&
        els.raw.innerHTML.indexOf('1PPS edge offset [ms]</td><td>0.007<') >= 0 &&
        els.raw.innerHTML.indexOf('a1 epoch base follows its 1PPS</td><td>yes<') >= 0 &&
        els.raw.innerHTML.indexOf('402/401 ok, 0/0 bad') >= 0);
  check('position panel shows both receivers own fixes',
        els.pos.innerHTML.indexOf('antenna 1 (aft/stern) 22.709634, 114.389155') >= 0 &&
        els.pos.innerHTML.indexOf('antenna 2 (bow) 22.709618, 114.389135') >= 0);
  check('position panel labels fix-to-fix as code-level noise, not the baseline',
        els.pos.innerHTML.indexOf('fix-to-fix 2.87 m apart, bearing 224.6 deg') >= 0 &&
        els.pos.innerHTML.indexOf('NOT the baseline') >= 0);
  if (bad) { console.log(bad + ' failure(s)'); process.exit(1); }
  console.log('web page renders every panel from a full status.json: ok');
}, 40);
