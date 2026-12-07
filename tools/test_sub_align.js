#!/usr/bin/env node
/* Test of Room EQ's subwoofer alignment (node tools/test_sub_align.js).
 *
 * The functions are taken from web/roomeq.html as they are. Each case
 * builds the impulse responses Room EQ would measure at 48 kHz: the fronts
 * through their LR4 high-pass and a sealed box's roll-off, the subwoofer
 * through its LR4 low-pass, its amplifier's own delay and its low end, each
 * with its travel time.
 * - Simple cases (one wall reflection): the proposal lines up the direct
 *   sounds within 0.6 ms of where they really start, in the right
 *   polarity, and the sum without the room is within 1.5 dB of fronts and
 *   subwoofer in phase; already lined up, nothing to change. With the
 *   fronts full range (crossover Off) it moves the subwoofer as the two
 *   filters ask, from where the direct sounds line up.
 * - Rooms (ten reflections, three room modes, one near the crossover, the
 *   noise of a measurement and the microphone moved by up to 10 cm): every
 *   measurement of one room in the right polarity, within 1 ms of the
 *   truth and within 1 ms of each other. The best sum at the seat, which
 *   the page used before, changes by a period or its polarity there.
 * - A subwoofer lost in the noise gives no proposal.
 * - Level: a subwoofer as loud as one front reads about 6 dB under the two
 *   fronts together, one twice as loud 6.02 dB more. */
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
const names = ['G0', 'gridF', 'FDW_CYCLES', 'SA_FRONTS', 'saSolve', 'saRise', 'saStartOf', 'saArrival',
  'saModel', 'saCorner', 'saSpec', 'saSum', 'saLoss', 'saPropose', 'saLevelDiff'];
const code = names.map(take).join('\n') +
  '\nthis.api={saSolve,saLoss,saPropose,saLevelDiff,SA_STEP,SA_MAX};';
const sandbox = { Math, Float64Array, Array };
vm.createContext(sandbox);
vm.runInContext(code, sandbox);
const { saSolve, saLoss, saPropose, saLevelDiff, SA_STEP } = sandbox.api;

const RATE = 48000, PRE = Math.round(0.05 * RATE), LEN = Math.round(0.6 * RATE), C = 343;
/* RBJ biquads at 48 kHz: low-pass, high-pass, peaking (a room mode). */
function biquad(type, f, q, gdb) {
  const w = 2 * Math.PI * f / RATE, c = Math.cos(w), a = Math.sin(w) / (2 * q);
  let b, a0, a1, a2;
  if (type === 'pk') {
    const A = Math.pow(10, gdb / 40);
    b = [1 + a * A, -2 * c, 1 - a * A]; a0 = 1 + a / A; a1 = -2 * c; a2 = 1 - a / A;
  } else {
    b = type === 'lp' ? [(1 - c) / 2, 1 - c, (1 - c) / 2] : [(1 + c) / 2, -(1 + c), (1 + c) / 2];
    a0 = 1 + a; a1 = -2 * c; a2 = 1 - a;
  }
  return { b: b.map(v => v / a0), a: [1, a1 / a0, a2 / a0] };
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
/* Deterministic random numbers and Gaussian noise. */
function rng(seed) {
  let s = seed >>> 0 || 1;
  return () => { s ^= s << 13; s >>>= 0; s ^= s >>> 17; s ^= s << 5; s >>>= 0; return s / 4294967296; };
}
function gauss(r) { let u = 0; while (!u) u = r(); return Math.sqrt(-2 * Math.log(u)) * Math.cos(2 * Math.PI * r()); }
/* The exact response of a chain at f with its direct sound at t and
 * reflections [{dt, g}], polarity pol: [re, im]. */
function exact(chain, t, pol, f, refl) {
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
  let er = 0, ei = 0;
  [{ dt: 0, g: 1 }, ...(refl || [])].forEach(q => {
    er += q.g * Math.cos(-2 * Math.PI * f * (t + q.dt)); ei += q.g * Math.sin(-2 * Math.PI * f * (t + q.dt));
  });
  mul(er, ei);
  return [r, i];
}
/* A measured impulse response on Room EQ's axis (index PRE is the
 * emission): the chain's response to the direct sound at t (s after the
 * emission) and its reflections, polarity pol, plus white noise snr dB
 * under the peak (as a sweep's deconvolution leaves it). */
function ir(chain, t, pol, refl, snr, r) {
  const x = new Float64Array(LEN);
  const put = (s, g) => { const p = PRE + s * RATE, k = Math.floor(p), f = p - k; x[k] += g * (1 - f); x[k + 1] += g * f; };
  put(t, pol);
  refl.forEach(q => put(t + q.dt, pol * q.g));
  let y = x;
  chain.forEach(bq => { y = filter(y, bq); });
  let p = 0;
  for (let i = 0; i < LEN; i++) if (Math.abs(y[i]) > Math.abs(y[p])) p = i;
  if (snr !== undefined) {
    const n = Math.abs(y[p]) * Math.pow(10, -snr / 20);
    for (let i = 0; i < LEN; i++) y[i] += n * gauss(r);
  }
  return { h: y, t0: -PRE / RATE, rate: RATE, peak: (p - PRE) / RATE, g: 1 };
}
let bad = 0;
const check = (ok, text) => { if (!ok) bad++; console.log((ok ? 'ok  ' : 'FAIL') + ' ' + text); };
const ms = v => (v * 1000).toFixed(2);

/* Simple cases. fronts: [{m (distance), delay (s)}]; sub: {m, late (its
 * amplifier, s), pol, delay}; fc the crossover (0 = Off, the subwoofer's
 * own at subFc). */
const WALL = [{ dt: 0.0029, g: 0.5 }];
function simple(c) {
  const fcF = c.fc || 0, fcS = c.fc || c.subFc;
  const fChain = [...(fcF ? lr4('hp', fcF) : []), biquad('hp', 45, Q)];
  const sChain = [...lr4('lp', fcS), biquad('hp', 22, Q)], sT = c.sub.m / C + c.sub.late;
  const parts = c.fronts.map(f => ({ sub: false, irs: [ir(fChain, f.m / C, 1, WALL)], delay: f.delay, trim: 0 }));
  parts.push({ sub: true, irs: [ir(sChain, sT, c.sub.pol, WALL)], delay: c.sub.delay, trim: 0 });
  const A = saSolve(parts, c.fc, c.fc), P = saPropose(A, c.sub.delay, Math.max(...c.fronts.map(f => f.delay)));
  const truth = c.fronts.reduce((a, f) => a + f.m / C + f.delay, 0) / c.fronts.length - (sT + c.sub.delay);
  /* The sum without the room, with the proposal. */
  const E = { freqs: A.freqs, fx: A.fx, band: A.band, F: [[], []], S: [[], []] };
  A.freqs.forEach((f, k) => {
    let r = 0, i = 0;
    c.fronts.forEach(fr => { const h = exact(fChain, fr.m / C + fr.delay, 1, f); r += h[0]; i += h[1]; });
    E.F[0][k] = r; E.F[1][k] = i;
    const h = exact(sChain, sT + c.sub.delay, c.sub.pol, f);
    E.S[0][k] = h[0]; E.S[1][k] = h[1];
  });
  return { A, P, truth, free: saLoss(E, P.d, P.pol) };
}
const cases = [
  { name: 'subwoofer late (its amplifier 4 ms), 80 Hz', fc: 80,
    fronts: [{ m: 3.0, delay: 0 }, { m: 2.6, delay: 0.4 / C }],
    sub: { m: 3.2, late: 0.004, pol: 1, delay: 0 }, pol: 1 },
  { name: 'subwoofer early (close to the seat), 80 Hz', fc: 80,
    fronts: [{ m: 3.0, delay: 0 }, { m: 3.0, delay: 0 }],
    sub: { m: 1.5, late: 0.0, pol: 1, delay: 0.0011 }, pol: 1 },
  { name: 'subwoofer wired the other way round, 100 Hz', fc: 100,
    fronts: [{ m: 2.8, delay: 0 }, { m: 2.8, delay: 0 }],
    sub: { m: 2.8, late: 0.0, pol: -1, delay: 0 }, pol: -1 },
  { name: 'already aligned, 120 Hz: nothing to change', fc: 120,
    fronts: [{ m: 2.5, delay: 0 }],
    sub: { m: 2.0, late: 0.0, pol: 1, delay: 0.5 / C }, pol: 1, none: true },
  { name: 'crossover Off, its amplifier at 90 Hz, fronts full range', fc: 0, subFc: 90,
    fronts: [{ m: 3.0, delay: 0 }, { m: 3.0, delay: 0 }],
    sub: { m: 3.4, late: 0.002, pol: 1, delay: 0 }, pol: 1 },
];
for (const c of cases) {
  const { A, P, truth, free } = simple(c);
  /* Fronts full range: the subwoofer's low-pass alone turns its phase, so
   * the proposal moves it from the direct sound as the two filters ask. */
  const want = truth + (c.fc ? 0 : A.model.d);
  const ok = P.pol === c.pol && (c.none ? P.d === 0 : Math.abs(P.d - want) <= 0.0006) &&
    free.worst <= 1.5 && (c.fc ? A.fx === c.fc && A.model.d === 0 && A.model.pol === 1 : Math.abs(Math.log2(A.fx / c.subFc)) < 0.25);
  check(ok, c.name + ': fx ' + Math.round(A.fx) + ' Hz, change ' + ms(P.d) + ' ms (direct sounds ' + ms(truth) + ' apart' +
    (c.fc ? '' : ', the filters ' + ms(A.model.d) + ' more') + '), polarity ' + (P.pol < 0 ? 'turned' : 'as it was') +
    ', without the room the sum loses at most ' + free.worst.toFixed(1) + ' dB');
}

/* Rooms: ten reflections each (some from the other side, -), three room
 * modes, each source exciting them as much as its place does. */
function room(seed) {
  const r = rng(seed * 7919 + 13);
  const refl = () => {
    const a = [];
    let t = 0;
    for (let i = 0; i < 10; i++) { t += 0.0015 + r() * 0.004; a.push({ dt: t, g: (0.35 + 0.4 * r()) * Math.pow(0.85, i) * (r() < 0.15 ? -1 : 1) }); }
    return a;
  };
  const modes = [{ f: 38 + r() * 14, q: 6 + r() * 6 }, { f: 70 + r() * 25, q: 6 + r() * 6 }, { f: 100 + r() * 40, q: 5 + r() * 6 }];
  return { fronts: [refl(), refl()], sub: refl(), modes,
    gF: [modes.map(() => -6 + 12 * r()), modes.map(() => -6 + 12 * r())], gS: modes.map(() => -2 + 12 * r()) };
}
/* The microphone moved: each reflection up to 0.3 ms (10 cm) longer or shorter. */
const moved = (rm, r) => {
  const m = a => a.map(q => ({ dt: Math.max(0.0005, q.dt + (2 * r() - 1) * 0.0003), g: q.g }));
  return Object.assign({}, rm, { fronts: rm.fronts.map(m), sub: m(rm.sub) });
};
const setups = [
  { name: '120 Hz, subwoofer 3 ms late in its amplifier', fx: 120, fm: [2.9, 3.2], fd: [0.0009, 0], sm: 2.6, late: 0.003, pol: 1, sd: 0 },
  { name: '120 Hz, subwoofer next to the seat', fx: 120, fm: [3.0, 3.0], fd: [0, 0], sm: 1.2, late: 0, pol: 1, sd: 0 },
  { name: '100 Hz, subwoofer wired the other way round, far', fx: 100, fm: [2.5, 2.7], fd: [0, 0], sm: 4.0, late: 0.006, pol: -1, sd: 0.002 },
  { name: '80 Hz, subwoofer 12 ms late, 8.4 ms delay now', fx: 80, fm: [3.2, 3.0], fd: [0, 0.0006], sm: 3.5, late: 0.012, pol: 1, sd: 0.0084 },
  { name: '100 Hz, fronts full range (Front speakers off)', fx: 100, fm: [2.8, 3.0], fd: [0, 0], sm: 2.4, late: 0.002, pol: 1, sd: 0.006, full: true },
];
const t0 = Date.now();
for (const su of setups) {
  let worst = 0, spreadMax = 0, polOk = true;
  for (let seed = 1; seed <= 4; seed++) {
    const rm = room(seed), r = rng(seed * 31 + 7);
    const F = i => [...(su.full ? [] : lr4('hp', su.fx)), biquad('hp', 55, Q), ...rm.modes.map((m, k) => biquad('pk', m.f, m.q, rm.gF[i][k]))];
    const S = [...lr4('lp', su.fx), biquad('hp', 25, Q), ...rm.modes.map((m, k) => biquad('pk', m.f, m.q, rm.gS[k]))];
    const truth = (su.fm[0] / C + su.fd[0] + su.fm[1] / C + su.fd[1]) / 2 - (su.sm / C + su.late + su.sd);
    const ds = [];
    for (const snr of [undefined, 35, 30, 25]) {
      const m = snr ? moved(rm, r) : rm;
      const parts = [0, 1].map(i => ({ sub: false, irs: [ir(F(i), su.fm[i] / C, 1, m.fronts[i], snr, r)], delay: su.fd[i], trim: 0 }));
      parts.push({ sub: true, irs: [ir(S, su.sm / C + su.late, su.pol, m.sub, snr, r)], delay: su.sd, trim: 0 });
      const A = saSolve(parts, su.fx, su.full ? 0 : su.fx), P = saPropose(A, su.sd, Math.max(...su.fd));
      if (P.pol !== su.pol * A.model.pol) polOk = false;
      worst = Math.max(worst, Math.abs(P.d - truth - A.model.d));
      ds.push(P.d);
    }
    spreadMax = Math.max(spreadMax, Math.max(...ds) - Math.min(...ds));
  }
  check(polOk && worst <= 0.001 && spreadMax <= 0.001, 'rooms, ' + su.name + ': polarity ' + (polOk ? 'right' : 'WRONG') +
    ' every time, at most ' + ms(worst) + ' ms from the truth, measurements of one room within ' + ms(spreadMax) + ' ms');
}
console.log('     (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');

/* A subwoofer lost in the noise (12 dB under its peak): no proposal. */
{
  const r = rng(5);
  const parts = [{ sub: false, irs: [ir([...lr4('hp', 100), biquad('hp', 45, Q)], 3 / C, 1, WALL, 40, r)], delay: 0, trim: 0 },
    { sub: true, irs: [ir([...lr4('lp', 100), biquad('hp', 22, Q)], 3 / C, 1, WALL, 12, r)], delay: 0, trim: 0 }];
  const A = saSolve(parts, 100);
  check(A.arr === null, 'a subwoofer 12 dB above the noise: ' + (A.arr === null ? 'no proposal, measure again' : 'a proposal anyway'));
}

/* The level, 80 Hz: two fronts and a subwoofer as loud as one of them, then
 * one twice as loud. The room (the reflection) changes what the seat gets,
 * so the reference is the same bands of the exact responses; twice as loud
 * must read 6.02 dB more. */
const lv = [];
for (const gain of [1, 2]) {
  const fChain = [...lr4('hp', 80), biquad('hp', 45, Q)], sChain = [...lr4('lp', 80), biquad('hp', 22, Q)];
  const fronts = [3.0, 2.8], sT = 3.1 / C;
  const parts = fronts.map(m => ({ sub: false, irs: [ir(fChain, m / C, 1, WALL)], delay: 0, trim: 0 }));
  const sIr = ir(sChain, sT, 1, WALL);
  for (let i = 0; i < sIr.h.length; i++) sIr.h[i] *= gain;
  parts.push({ sub: true, irs: [sIr], delay: 0, trim: 0 });
  const A = saSolve(parts, 80), L = saLevelDiff(A);
  const E = { freqs: A.freqs, fx: A.fx, F: [[], []], S: [[], []] };
  A.freqs.forEach((f, k) => {
    let r = 0, i = 0;
    fronts.forEach(m => { const h = exact(fChain, m / C, 1, f, WALL); r += h[0]; i += h[1]; });
    E.F[0][k] = r; E.F[1][k] = i;
    const h = exact(sChain, sT, 1, f, WALL);
    E.S[0][k] = gain * h[0]; E.S[1][k] = gain * h[1];
  });
  const X = saLevelDiff(E);
  lv.push(L ? L.db : NaN);
  check(L && X && Math.abs(L.db - X.db) < 0.5, 'level, a subwoofer ' + (gain === 1 ? 'as loud as one front' : 'twice as loud') + ': ' +
    (L ? L.db.toFixed(2) : '?') + ' dB against the fronts together (exact ' + (X ? X.db.toFixed(2) : '?') + '; bands ' +
    (L ? Math.round(L.sLo) + '-' + Math.round(L.sHi) + ' / ' + Math.round(L.fLo) + '-' + Math.round(L.fHi) + ' Hz' : '') + ')');
}
check(Math.abs(lv[1] - lv[0] - 20 * Math.log10(2)) < 0.1, 'level: twice as loud reads ' + (lv[1] - lv[0]).toFixed(2) + ' dB more (6.02 expected)');
/* A step is 0.01 ms. */
check(Math.abs(SA_STEP - 0.00001) < 1e-12, 'delay step 0.01 ms');
console.log(bad ? bad + ' failed' : 'all passed');
process.exit(bad ? 1 : 0);
