#!/usr/bin/env node
/* Test of Room EQ's filter fit (node tools/test_fit_filters.js).
 *
 * fitFilters() is taken from web/roomeq.html as it is, with what it uses,
 * on subwoofer-like curves against a straight target line.
 * - The rule, as REW: everything above the line is cut down to it (within
 *   the flatness target and 0.5 dB); a wide dip below it no deeper than
 *   the limit each is raised to it, a deeper one is left as it is, and
 *   all filters together raise no more than the limit in all; with the
 *   limit at 0 dB nothing is raised, only cut.
 * - Merging: no two peaking filters of one kind closer than 1/12 octave
 *   unless one filter could not do it within 0.6 dB; the peaks still cut
 *   down to the line. */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

function load(file) {
  const html = fs.readFileSync(file, 'utf8');
  const take = name => {
    let i = html.indexOf('function ' + name + '(');
    if (i >= 0) {
      let k = html.indexOf('{', i), depth = 0;
      for (; k < html.length; k++) {
        if (html[k] === '{') depth++;
        else if (html[k] === '}' && --depth === 0) break;
      }
      return html.slice(i, k + 1);
    }
    i = html.search(new RegExp('^(const|var|let) ' + name + '\\b', 'm'));
    if (i < 0) throw new Error(file + ': no ' + name);
    return html.slice(i, html.indexOf('\n', i));
  };
  const code = ['G0', 'gridF', 'FS', 'bq', 'magDb', 'respOf', 'gi', 'maxQ', 'fitFilters'].map(take).join('\n') +
    '\nthis.api={fitFilters,gridF,GCOUNT,gi};';
  const box = { Math, Float64Array, Uint8Array, Array };
  vm.createContext(box);
  vm.runInContext(code, box);
  return box.api;
}
const now = load(path.join(__dirname, '..', 'web', 'roomeq.html'));

const pk = (f, c, g, w) => g * Math.exp(-Math.pow(Math.log2(f / c) / w, 2));
const o = { flat: 1, narrow: true, vary: true, ls: 0, hs: 0 };
let bad = 0;
const fit = (api, curve, cap, all) => {
  const S = new Float64Array(api.GCOUNT), T = new Float64Array(api.GCOUNT);
  for (let g = 0; g < api.GCOUNT; g++) { S[g] = curve(api.gridF(g)); T[g] = 0; }
  const r = api.fitFilters(S, T, 25, 120, o, 24, cap, all, []);
  const after = f => { const g = api.gi(f); return S[g] + r.F[g]; };
  return { S, r, after };
};
const check = (ok, text) => { if (!ok) bad++; console.log((ok ? 'ok  ' : 'FAIL') + ' ' + text); };

/* The rule, as REW, on wide features (more than half an octave) against
 * the line at 0 dB: a peak, a dip of 2 dB and, apart from it, one of 4 dB.
 * - each +3, in all +3: the peak cut to the line, the 2 dB dip raised to
 *   it, the 4 dB dip (deeper than the limit) left as it is;
 * - each +6: both dips within the limit, both raised to the line (in all
 *   +6), or by 3 dB at most with in all +3;
 * - each 0: nothing raised. */
{
  const curve = f => pk(f, 35, 6, 0.2) + pk(f, 55, -2, 0.2) + pk(f, 95, -4, 0.2);
  const cases = [
    { cap: 3, all: 3, d2: 0, d4: -4, why: '2 dB dip to the line, 4 dB dip left (deeper than 3)' },
    { cap: 6, all: 6, d2: 0, d4: 0, why: 'both dips within 6 dB: both to the line' },
    { cap: 6, all: 3, d2: 0, d4: -1, why: 'both within 6 dB, but 3 dB in all: the 4 dB dip ends 1 dB short' },
    { cap: 0, all: 3, d2: -2, d4: -4, why: 'cuts only' },
  ];
  for (const c of cases) {
    const { r, after } = fit(now, curve, c.cap, c.all);
    const p = after(35), d2 = after(55), d4 = after(95);
    /* The flatness target (1 dB) and 0.5 dB; a dip left as it is may move
     * a little with the skirts of the filters beside it (0.3 dB up, 1 dB
     * down), it is not raised by a filter of its own. */
    const near = (v, w) => Math.abs(v - w) <= o.flat + 0.5;
    const left = (v, w) => v <= w + 0.3 && v >= w - 1.0;
    const ok = near(p, 0) && (c.d2 === -2 ? left(d2, -2) : near(d2, c.d2)) && (c.d4 === -4 ? left(d4, -4) : near(d4, c.d4)) &&
      (c.cap > 0 || r.filters.every(x => x.g <= 0));
    check(ok, 'rule, ' + c.cap + ' dB each, ' + c.all + ' in all: peak +6 -> ' + p.toFixed(1) + ', dip -2 -> ' + d2.toFixed(1) +
      ', dip -4 -> ' + d4.toFixed(1) + ' dB (' + c.why + ')');
  }
}

/* Merging, on room modes close together; the peaks still cut to the line. */
const cases = [
  { name: 'two room modes and a dip', S: f => pk(f, 45, 8, 0.12) + pk(f, 72, 5, 0.12) + pk(f, 56, -6, 0.08), peaks: [45, 72] },
  { name: 'one wide mode with a shoulder', S: f => pk(f, 38, 9, 0.2) + pk(f, 41, 4, 0.06) + pk(f, 90, 3, 0.15), peaks: [38, 90] },
  { name: 'three close modes', S: f => pk(f, 32, 6, 0.08) + pk(f, 34, 6, 0.08) + pk(f, 60, 7, 0.1), peaks: [33, 60] },
];
for (const c of cases) {
  const { r, after } = fit(now, c.S, 3, 3), f = r.filters;
  let close = 0;
  for (let i = 0; i < f.length; i++) for (let j = i + 1; j < f.length; j++)
    if (!f[i].t && !f[j].t && Math.sign(f[i].g) === Math.sign(f[j].g) && Math.abs(Math.log2(f[i].f / f[j].f)) <= 1 / 12) close++;
  const pks = c.peaks.map(after);
  check(pks.every(v => v <= o.flat + 0.6 + 0.5), c.name + ': ' + f.length + ' filters, peaks after ' + pks.map(v => v.toFixed(1)).join(' / ') +
    ' dB, ' + close + ' pair(s) closer than 1/12 octave');
  console.log('     ' + f.map(x => (x.t || 'PK') + ' ' + x.f.toFixed(1) + ' Hz ' + (x.g > 0 ? '+' : '') + x.g.toFixed(1) + ' dB Q ' + x.q.toFixed(2)).join(' · '));
}
console.log(bad ? bad + ' failed' : 'all passed');
process.exit(bad ? 1 : 0);
