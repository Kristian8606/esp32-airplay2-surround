#!/usr/bin/env node
/* Test of Room EQ's subwoofer alignment (node tools/test_sub_align.js).
 *
 * The search functions are taken from web/roomeq.html as they are. Each case
 * builds the impulse responses Room EQ would measure at 48 kHz: the fronts
 * through their LR4 high-pass and a sealed box's roll-off, the subwoofer
 * through its LR4 low-pass, its amplifier's own delay and its low end, each
 * with its travel time and one wall reflection. The reference is the same
 * search on the exact responses of those filters (no measurement, no
 * window): the page must find its delay within 0.25 ms and its polarity,
 * and leave the sum within 1.5 dB of fronts and subwoofer in phase. With
 * the crossover Off it must find the subwoofer's own corner. */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const html = fs.readFileSync(path.join(__dirname, '..', 'web', 'roomeq.html'), 'utf8');
/* A declaration from the page: a function with its body, or one line. */
function take(name) {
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
  if (i < 0) throw new Error('not in roomeq.html: ' + name);
  return html.slice(i, html.indexOf('\n', i));
}
const names = ['G0', 'gridF', 'FDW_CYCLES', 'SA_FRONTS', 'groupDelay', 'saSolve',
  'saCorner', 'saSpec', 'saSum', 'saLoss', 'saSearch'];
const code = names.map(take).join('\n') +
  '\nthis.api={saSolve,saLoss,saSearch,SA_STEP,SA_MAX};';
const sandbox = { Math, Float64Array, Array };
vm.createContext(sandbox);
vm.runInContext(code, sandbox);
const { saSolve, saLoss, saSearch, SA_STEP } = sandbox.api;

const RATE = 48000, PRE = Math.round(0.05 * RATE), LEN = Math.round(0.6 * RATE);
/* RBJ biquads at 48 kHz. */
function biquad(type, f, q) {
  const w = 2 * Math.PI * f / RATE, c = Math.cos(w), a = Math.sin(w) / (2 * q);
  const b = type === 'lp' ? [(1 - c) / 2, 1 - c, (1 - c) / 2] : [(1 + c) / 2, -(1 + c), (1 + c) / 2];
  const a0 = 1 + a;
  return { b: b.map(v => v / a0), a: [1, -2 * c / a0, (1 - a) / a0] };
}
function filter(x, bq) {
  const y = new Float64Array(x.length);
  let x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  for (let i = 0; i < x.length; i++) {
    const v = bq.b[0] * x[i] + bq.b[1] * x1 + bq.b[2] * x2 - bq.a[1] * y1 - bq.a[2] * y2;
    x2 = x1; x1 = x[i]; y2 = y1; y1 = v; y[i] = v;
  }
  return y;
}
const Q = Math.SQRT1_2;
const lr4 = (type, f) => [biquad(type, f, Q), biquad(type, f, Q)];
/* The exact response of a chain at f: its biquads at z = e^(jw/RATE), the
 * delay and the reflection, as ir() builds it. [re, im] */
function exact(chain, t, pol, f) {
  const w = 2 * Math.PI * f / RATE;
  let r = pol, i = 0;
  const mul = (a, b) => { const x = r * a - i * b; i = r * b + i * a; r = x; };
  chain.forEach(bq => {
    const z1 = [Math.cos(-w), Math.sin(-w)], z2 = [Math.cos(-2 * w), Math.sin(-2 * w)];
    const nr = bq.b[0] + bq.b[1] * z1[0] + bq.b[2] * z2[0], ni = bq.b[1] * z1[1] + bq.b[2] * z2[1];
    const dr = 1 + bq.a[1] * z1[0] + bq.a[2] * z2[0], di = bq.a[1] * z1[1] + bq.a[2] * z2[1];
    const d = dr * dr + di * di;
    mul((nr * dr + ni * di) / d, (ni * dr - nr * di) / d);
  });
  const ts = Math.round(t * RATE) / RATE, tr = Math.round((t + 0.0029) * RATE) / RATE;
  const er = Math.cos(-2 * Math.PI * f * ts) + 0.5 * Math.cos(-2 * Math.PI * f * tr);
  const ei = Math.sin(-2 * Math.PI * f * ts) + 0.5 * Math.sin(-2 * Math.PI * f * tr);
  mul(er, ei);
  return [r, i];
}
/* A measured impulse response: the chain's response to an impulse at time t
 * (s after the emission), plus a reflection 1 m (2.9 ms) longer at -6 dB,
 * polarity pol; on Room EQ's axis (index PRE is the emission). */
function ir(chain, t, pol) {
  const x = new Float64Array(LEN);
  const at = s => PRE + Math.round(s * RATE);
  x[at(t)] += pol;
  x[at(t + 0.0029)] += 0.5 * pol;
  let y = x;
  chain.forEach(bq => { y = filter(y, bq); });
  let p = 0;
  for (let i = 0; i < LEN; i++) if (Math.abs(y[i]) > Math.abs(y[p])) p = i;
  return { h: y, t0: -PRE / RATE, rate: RATE, peak: (p - PRE) / RATE, g: 1 };
}
const C = 343;
/* fronts: [{m (distance), delay (s)}]; sub: {m, late (its amplifier, s),
 * pol, delay}; fc the crossover (0 = Off, the subwoofer's own at subFc). */
function caseRun(c) {
  const fcF = c.fc || 0, fcS = c.fc || c.subFc;
  const fChain = [...(fcF ? lr4('hp', fcF) : []), biquad('hp', 45, Q)];
  const sChain = [...lr4('lp', fcS), biquad('hp', 22, Q)], sT = c.sub.m / C + c.sub.late;
  const parts = c.fronts.map(f => ({ sub: false, irs: [ir(fChain, f.m / C, 1)], delay: f.delay, trim: 0 }));
  parts.push({ sub: true, irs: [ir(sChain, sT, c.sub.pol)], delay: c.sub.delay, trim: 0 });
  const t0 = Date.now();
  const A = saSolve(parts, c.fc);
  const span = 1.5 / A.fx, dS = c.sub.delay, lo = Math.max(-span, -(dS + 0.05 - 0.002)), hi = Math.min(span, 0.05 - dS);
  A.cur = saLoss(A, 0, 1);
  A.best = saSearch(A, lo, hi);
  const ms = Date.now() - t0;
  /* The same search on the exact responses, the fronts with their Delay. */
  const E = { freqs: A.freqs, fx: A.fx, band: A.band, F: [[], []], S: [[], []] };
  A.freqs.forEach((f, k) => {
    let r = 0, i = 0;
    c.fronts.forEach(fr => { const h = exact(fChain, fr.m / C + fr.delay, 1, f); r += h[0]; i += h[1]; });
    E.F[0][k] = r; E.F[1][k] = i;
    const h = exact(sChain, sT + c.sub.delay, c.sub.pol, f);
    E.S[0][k] = h[0]; E.S[1][k] = h[1];
  });
  /* Where the subwoofer lines up in time: the tie-break of the reference. */
  const fr = c.fronts.reduce((a, f) => a + f.m / C + f.delay, 0) / c.fronts.length;
  E.prior = fr - (sT + c.sub.delay);
  E.best = saSearch(E, lo, hi);
  return { A, E, ms };
}
const cases = [
  { name: 'subwoofer late (its amplifier 4 ms), 80 Hz', fc: 80,
    fronts: [{ m: 3.0, delay: 0 }, { m: 2.6, delay: 0.4 / C * 1 }],
    sub: { m: 3.2, late: 0.004, pol: 1, delay: 0 }, pol: 1 },
  { name: 'subwoofer early (close to the seat), 80 Hz', fc: 80,
    fronts: [{ m: 3.0, delay: 0 }, { m: 3.0, delay: 0 }],
    sub: { m: 1.5, late: 0.0, pol: 1, delay: 0.0011 }, pol: 1 },
  { name: 'subwoofer wired the other way round, 100 Hz', fc: 100,
    fronts: [{ m: 2.8, delay: 0 }, { m: 2.8, delay: 0 }],
    sub: { m: 2.8, late: 0.0, pol: -1, delay: 0 }, pol: -1 },
  { name: 'already aligned, 120 Hz: nothing to change', fc: 120,
    fronts: [{ m: 2.5, delay: 0 }],
    sub: { m: 2.0, late: 0.0, pol: 1, delay: 0.5 / C }, pol: 1 },
  { name: 'crossover Off, its amplifier at 90 Hz, fronts full range', fc: 0, subFc: 90,
    fronts: [{ m: 3.0, delay: 0 }, { m: 3.0, delay: 0 }],
    sub: { m: 3.4, late: 0.002, pol: 1, delay: 0 }, pol: 1, loose: true },
];
let bad = 0;
for (const c of cases) {
  const { A, E, ms } = caseRun(c);
  const b = A.best, off = b.d - E.best.d;
  const ok = b.pol === E.best.pol && b.pol === c.pol && Math.abs(off) < 0.00025 && b.worst < 1.5 &&
    (c.fc ? A.fx === c.fc : Math.abs(Math.log2(A.fx / c.subFc)) < 0.25);
  if (!ok) bad++;
  console.log((ok ? 'ok  ' : 'FAIL') + ' ' + c.name + ': fx ' + Math.round(A.fx) + ' Hz, change ' +
    (b.d * 1000).toFixed(2) + ' ms (exact ' + (E.best.d * 1000).toFixed(2) + '), polarity ' +
    (b.pol < 0 ? 'flipped' : 'as it was') + ', worst loss ' + A.cur.worst.toFixed(1) + ' -> ' +
    b.worst.toFixed(1) + ' dB, ' + ms + ' ms');
}
/* A step is 0.01 ms. */
if (Math.abs(SA_STEP - 0.00001) > 1e-12) { bad++; console.log('FAIL step'); }
console.log(bad ? bad + ' failed' : 'all passed');
process.exit(bad ? 1 : 0);
