import type {
  BacktestMode,
  BacktestRequest,
  BacktestResult,
  BacktestStats,
  FamilySummary,
  HealthResponse,
  LearnRequest,
  LearnResponse,
  MetaResponse,
  MonthlyReturn,
  ProfitByAum,
  ScanRequest,
  ScanResponse,
  SeriesResponse,
  SignalHealth,
  SignalMeta,
  SignalStats,
  SummaryResponse,
  TradeDirection,
  TradeRow,
  TradesRequest,
  TradesResponse,
  WeightSnapshot,
} from "./types";
import { computeCorrelation } from "./format";

function mulberry32(seed: number): () => number {
  let a = seed >>> 0;
  return () => {
    a |= 0;
    a = (a + 0x6d2b79f5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function randn(rng: () => number): number {
  let u = 0;
  let v = 0;
  while (u === 0) u = rng();
  while (v === 0) v = rng();
  return Math.sqrt(-2.0 * Math.log(u)) * Math.cos(2.0 * Math.PI * v);
}

function generateTradingDates(startIso: string, count: number): string[] {
  const dates: string[] = [];
  const d = new Date(`${startIso}T00:00:00Z`);
  while (dates.length < count) {
    const day = d.getUTCDay();
    if (day !== 0 && day !== 6) {
      dates.push(d.toISOString().slice(0, 10));
    }
    d.setUTCDate(d.getUTCDate() + 1);
  }
  return dates;
}

interface MockSignalSpec extends SignalMeta {
  phi: number;
  edge: number;
  oosDecay: number;
  factorWeights: [number, number, number];
  seed: number;
}

const SIGNAL_SPECS: MockSignalSpec[] = [
  {
    id: "signal_01",
    name: "Example signal 01",
    family: "family_a",
    weight: 1.0,
    sign: -1,
    phi: 0.86,
    edge: 0.085,
    oosDecay: 0.92,
    factorWeights: [0.55, 0.1, -0.15],
    seed: 101,
  },
  {
    id: "signal_02",
    name: "Example signal 02",
    family: "family_a",
    weight: 0.8,
    sign: -1,
    phi: 0.8,
    edge: 0.068,
    oosDecay: 0.88,
    factorWeights: [0.48, 0.15, -0.1],
    seed: 102,
  },
  {
    id: "signal_03",
    name: "Example signal 03",
    family: "family_a",
    weight: 0.9,
    sign: 1,
    phi: 0.9,
    edge: 0.072,
    oosDecay: 0.96,
    factorWeights: [-0.15, 0.45, 0.25],
    seed: 103,
  },
  {
    id: "signal_04",
    name: "Example signal 04",
    family: "family_b",
    weight: 1.2,
    sign: -1,
    phi: 0.92,
    edge: 0.095,
    oosDecay: 0.9,
    factorWeights: [0.2, 0.55, -0.2],
    seed: 201,
  },
  {
    id: "signal_05",
    name: "Example signal 05",
    family: "family_b",
    weight: 1.1,
    sign: 1,
    phi: 0.91,
    edge: 0.082,
    oosDecay: 0.85,
    factorWeights: [-0.2, 0.5, 0.15],
    seed: 202,
  },
  {
    id: "signal_06",
    name: "Example signal 06",
    family: "family_b",
    weight: 0.7,
    sign: 1,
    phi: 0.88,
    edge: 0.052,
    oosDecay: 0.8,
    factorWeights: [-0.1, 0.4, 0.1],
    seed: 203,
  },
  {
    id: "signal_07",
    name: "Example signal 07",
    family: "family_c",
    weight: 1.0,
    sign: 1,
    phi: 0.89,
    edge: 0.078,
    oosDecay: 0.94,
    factorWeights: [0.05, -0.1, 0.6],
    seed: 301,
  },
  {
    id: "signal_08",
    name: "Example signal 08",
    family: "family_c",
    weight: 0.9,
    sign: -1,
    phi: 0.85,
    edge: 0.074,
    oosDecay: 0.86,
    factorWeights: [0.15, 0.25, 0.42],
    seed: 302,
  },
  {
    id: "signal_09",
    name: "Example signal 09",
    family: "family_c",
    weight: 0.75,
    sign: 1,
    phi: 0.9,
    edge: 0.056,
    oosDecay: 0.78,
    factorWeights: [-0.1, 0.2, 0.45],
    seed: 303,
  },
  {
    id: "signal_10",
    name: "Example signal 10",
    family: "family_d",
    weight: 1.2,
    sign: -1,
    phi: 0.84,
    edge: 0.092,
    oosDecay: 0.95,
    factorWeights: [0.35, -0.25, 0.3],
    seed: 401,
  },
  {
    id: "signal_11",
    name: "Example signal 11",
    family: "family_d",
    weight: 0.6,
    sign: -1,
    phi: 0.82,
    edge: 0.038,
    oosDecay: 0.65,
    factorWeights: [0.25, -0.15, 0.2],
    seed: 402,
  },
  {
    id: "signal_12",
    name: "Example signal 12",
    family: "family_d",
    weight: 0.85,
    sign: -1,
    phi: 0.83,
    edge: 0.064,
    oosDecay: 0.88,
    factorWeights: [0.32, -0.2, 0.25],
    seed: 403,
  },
];

interface MockDataset {
  dates: string[];
  benchRet: number[];
  series: Record<string, number[]>;
}

let cachedDataset: MockDataset | null = null;

function getDataset(): MockDataset {
  if (cachedDataset) return cachedDataset;

  const n = 504;
  const dates = generateTradingDates("2024-12-02", n);
  const rng = mulberry32(424242);

  // Common latent factors so signals have realistic block correlations
  const f0: number[] = new Array(n);
  const f1: number[] = new Array(n);
  const f2: number[] = new Array(n);
  let x0 = 0;
  let x1 = 0;
  let x2 = 0;
  for (let t = 0; t < n; t++) {
    x0 = 0.86 * x0 + 0.51 * randn(rng);
    x1 = 0.90 * x1 + 0.44 * randn(rng);
    x2 = 0.88 * x2 + 0.47 * randn(rng);
    f0[t] = x0;
    f1[t] = x1;
    f2[t] = x2;
  }

  // Generate synthetic benchmark returns with a few regimes
  const benchRet: number[] = new Array(n);
  for (let t = 0; t < n; t++) {
    let drift = 0.00062;
    let vol = 0.0108;
    // Synthetic pullback
    if (t >= 62 && t <= 94) {
      drift = -0.0038;
      vol = 0.0165;
    } else if (t >= 95 && t <= 140) {
      drift = 0.0022;
      vol = 0.0125;
    } else if (t >= 215 && t <= 240) {
      // Autumn 2025 wobble
      drift = -0.0026;
      vol = 0.015;
    } else if (t >= 340 && t <= 368) {
      // Mid-2026 consolidation
      drift = -0.0018;
      vol = 0.0135;
    }
    benchRet[t] = drift + vol * randn(rng);
  }
  benchRet[0] = 0;

  // Generate each signal's z-scored series (strictly causal: s_t predicts benchRet[t+1])
  const series: Record<string, number[]> = {};
  for (const spec of SIGNAL_SPECS) {
    const srng = mulberry32(spec.seed * 7919);
    const raw = new Array<number>(n);
    let state = 0;
    const [w0, w1, w2] = spec.factorWeights;
    for (let t = 0; t < n; t++) {
      const nextR = t + 1 < n ? benchRet[t + 1] : 0;
      const oosScale = t > n * 0.5 ? spec.oosDecay : 1.0;
      // Predictive component aligned with spec.sign so sign * s_t predicts nextR
      const signalImpulse = spec.sign * (nextR / 0.0115) * spec.edge * oosScale * 3.1;
      const common = w0 * f0[t] + w1 * f1[t] + w2 * f2[t];
      const idio = randn(srng) * 0.65;
      state = spec.phi * state + (1 - spec.phi) * (common + idio) + signalImpulse;
      raw[t] = state;
    }
    // Standardize to clean z-score distribution
    let mean = 0;
    for (let t = 0; t < n; t++) mean += raw[t];
    mean /= n;
    let varSum = 0;
    for (let t = 0; t < n; t++) {
      const d = raw[t] - mean;
      varSum += d * d;
    }
    const std = Math.sqrt(varSum / n) || 1;
    series[spec.id] = raw.map((v) => Math.max(-3.6, Math.min(3.6, (v - mean) / std)));
  }

  cachedDataset = { dates, benchRet, series };
  return cachedDataset;
}

function sliceIndices(dates: string[], from?: string, to?: string): [number, number] {
  let start = 0;
  let end = dates.length - 1;
  if (from) {
    const idx = dates.findIndex((d) => d >= from);
    start = idx === -1 ? dates.length : idx;
  }
  if (to) {
    let idx = dates.length - 1;
    while (idx >= 0 && dates[idx] > to) idx--;
    end = idx;
  }
  if (end < start) return [0, Math.min(dates.length - 1, 1)];
  return [start, end];
}

function applyMode(p: number, mode: BacktestMode): number {
  if (mode === "long_only") return Math.max(0, p);
  if (mode === "long_bias") return 0.5 + 0.5 * p;
  return p;
}

function calcSharpe(rets: number[]): number {
  if (rets.length < 2) return 0;
  let sum = 0;
  for (const r of rets) sum += r;
  const mean = sum / rets.length;
  let v = 0;
  for (const r of rets) {
    const d = r - mean;
    v += d * d;
  }
  const std = Math.sqrt(v / (rets.length - 1));
  if (std < 1e-12) return 0;
  return (mean / std) * Math.sqrt(252);
}

function calcSortino(rets: number[]): number {
  if (rets.length < 2) return 0;
  let sum = 0;
  let downSq = 0;
  for (const r of rets) {
    sum += r;
    if (r < 0) downSq += r * r;
  }
  const mean = sum / rets.length;
  const downDev = Math.sqrt(downSq / rets.length);
  if (downDev < 1e-12) return 0;
  return (mean / downDev) * Math.sqrt(252);
}

function calcNormalCdf(x: number): number {
  const t = 1 / (1 + 0.2316419 * Math.abs(x));
  const d = 0.3989422804014327 * Math.exp((-x * x) / 2);
  const prob =
    d *
    t *
    (0.31938153 +
      t * (-0.356563782 + t * (1.781477937 + t * (-1.821255978 + t * 1.330274429))));
  return x > 0 ? 1 - prob : prob;
}

function computeSingleSignalStats(
  spec: MockSignalSpec,
  ds: MockDataset,
  start: number,
  end: number,
  costBps: number,
  trainFrac: number
): SignalStats {
  const len = end - start + 1;
  const splitIdx = Math.max(20, Math.min(len - 20, Math.floor(len * trainFrac)));
  const sArr = ds.series[spec.id];

  const sigVals: number[] = [];
  const nextRets: number[] = [];
  const stratRets: number[] = [];
  const benchSlice: number[] = [];

  let prevP = 0;
  let eq = 1;
  let peak = 1;
  let maxdd = 0;
  let absExp = 0;
  let hits = 0;
  let activeDays = 0;

  for (let i = 0; i < len; i++) {
    const t = start + i;
    const s = sArr[t];
    const p = Math.max(-1, Math.min(1, (spec.sign * s) / 2.0));
    const R = i === 0 ? 0 : ds.benchRet[t];
    const cost = (costBps / 1e4) * Math.abs(p - prevP);
    const r = i === 0 ? 0 : prevP * R - cost;

    if (i > 0) {
      stratRets.push(r);
      benchSlice.push(R);
      eq *= 1 + r;
      if (eq > peak) peak = eq;
      const dd = eq / peak - 1;
      if (dd < maxdd) maxdd = dd;
      if (Math.abs(prevP) > 1e-6) {
        activeDays++;
        if (r > 0) hits++;
      }
      absExp += Math.abs(prevP);
    }

    if (i + 1 < len) {
      sigVals.push(spec.sign * s);
      nextRets.push(ds.benchRet[t + 1]);
    }
    prevP = p;
  }

  const { r: icVal, n: icN } = computeCorrelation(sigVals, nextRets, "spearman");
  const ic = icVal ?? 0;
  const icT =
    icN > 2 && Math.abs(ic) < 0.9999
      ? (ic * Math.sqrt(icN - 2)) / Math.sqrt(1 - ic * ic)
      : 0;

  const sharpe = calcSharpe(stratRets);
  const isSharpe = calcSharpe(stratRets.slice(0, Math.max(2, splitIdx - 1)));
  const oosSharpe = calcSharpe(stratRets.slice(Math.max(0, splitIdx - 1)));
  const years = Math.max(1 / 252, stratRets.length / 252);
  const cagr = Math.pow(Math.max(0.01, eq), 1 / years) - 1;
  const { r: corrBench } = computeCorrelation(stratRets, benchSlice, "pearson");

  return {
    id: spec.id,
    name: spec.name,
    family: spec.family,
    ic,
    ic_t: icT,
    hit_rate: activeDays > 0 ? hits / activeDays : 0.5,
    sharpe,
    is_sharpe: isSharpe,
    oos_sharpe: oosSharpe,
    cagr,
    maxdd,
    corr_bench: corrBench ?? 0,
    exposure: stratRets.length > 0 ? absExp / stratRets.length : 0,
    n: len,
  };
}

export function mockHealth(): HealthResponse {
  return { ok: true, version: "0.2.0-mock" };
}

export function mockMeta(): MetaResponse {
  const ds = getDataset();
  return {
    target: "SPY",
    first: ds.dates[0],
    last: ds.dates[ds.dates.length - 1],
    pack: "example-pack (mock)",
    signals: SIGNAL_SPECS.map(({ id, name, family, weight, sign }) => ({
      id,
      name,
      family,
      weight,
      sign,
    })),
  };
}

export function mockScan(req: ScanRequest): ScanResponse {
  const ds = getDataset();
  const [start, end] = sliceIndices(ds.dates, req.from, req.to);
  const costBps = req.cost_bps ?? 1;
  const rows = SIGNAL_SPECS.map((spec) =>
    computeSingleSignalStats(spec, ds, start, end, costBps, 0.5)
  );
  return { rows };
}

export function mockSeries(id: string, from?: string, to?: string): SeriesResponse {
  const ds = getDataset();
  const [start, end] = sliceIndices(ds.dates, from, to);
  const arr = ds.series[id];
  if (!arr) {
    return { dates: [], values: [] };
  }
  return {
    dates: ds.dates.slice(start, end + 1),
    values: arr.slice(start, end + 1),
  };
}

export function mockBacktest(req: BacktestRequest): BacktestResult {
  const t0 = performance.now();
  const ds = getDataset();
  const [start, end] = sliceIndices(ds.dates, req.from, req.to);
  const len = end - start + 1;
  const trainFrac = Math.max(0.1, Math.min(0.9, req.train_frac ?? 0.5));
  const splitIdx = Math.max(10, Math.min(len - 10, Math.floor(len * trainFrac)));
  const costBps = req.cost_bps ?? 1;
  const mode: BacktestMode = req.mode ?? "long_bias";

  const activeSpecs =
    req.signals && req.signals.length > 0
      ? req.signals
          .map((sw) => {
            const found = SIGNAL_SPECS.find((s) => s.id === sw.id);
            return found ? { spec: found, weight: sw.weight } : null;
          })
          .filter((x): x is { spec: MockSignalSpec; weight: number } => x !== null)
      : SIGNAL_SPECS.map((spec) => ({ spec, weight: spec.weight }));

  const dates = ds.dates.slice(start, end + 1);
  const equity = new Array<number>(len);
  const bench = new Array<number>(len);
  const position = new Array<number>(len);
  const drawdown = new Array<number>(len);
  const bench_drawdown = new Array<number>(len);
  const rolling_sharpe = new Array<number | null>(len);
  const stratRets: number[] = [];
  const benchRets: number[] = [];

  let eq = 1.0;
  let bEq = 1.0;
  let eqPeak = 1.0;
  let bPeak = 1.0;
  let maxdd = 0;
  let benchMaxdd = 0;
  let prevPos = 0;
  let turnoverSum = 0;
  let exposureSum = 0;
  let trades = 0;
  let hits = 0;

  const monthlyMap = new Map<string, { eqStart: number; eqEnd: number; bStart: number; bEnd: number }>();

  for (let i = 0; i < len; i++) {
    const t = start + i;
    let wSum = 0;
    let wpSum = 0;
    for (const { spec, weight } of activeSpecs) {
      const s = ds.series[spec.id][t];
      const pSig = Math.max(-1, Math.min(1, (spec.sign * s) / 2.0));
      wpSum += weight * pSig;
      wSum += Math.abs(weight);
    }
    const rawComp = wSum > 1e-12 ? wpSum / wSum : 0;
    const pos = applyMode(rawComp, mode);
    position[i] = pos;

    const bRet = i === 0 ? 0 : ds.benchRet[t];
    const deltaP = i === 0 ? Math.abs(pos) : Math.abs(pos - prevPos);
    const cost = (costBps / 1e4) * deltaP;
    const sRet = i === 0 ? 0 : prevPos * bRet - cost;

    if (i > 0) {
      stratRets.push(sRet);
      benchRets.push(bRet);
      turnoverSum += deltaP;
      exposureSum += Math.abs(prevPos);
      if (Math.abs(pos - prevPos) > 0.05) trades++;
      if (sRet > 0) hits++;
    }

    const eqBefore = eq;
    const bBefore = bEq;
    eq *= 1 + sRet;
    bEq *= 1 + bRet;

    if (eq > eqPeak) eqPeak = eq;
    if (bEq > bPeak) bPeak = bEq;
    const dd = eq / eqPeak - 1;
    const bdd = bEq / bPeak - 1;
    if (dd < maxdd) maxdd = dd;
    if (bdd < benchMaxdd) benchMaxdd = bdd;

    equity[i] = eq;
    bench[i] = bEq;
    drawdown[i] = dd;
    bench_drawdown[i] = bdd;

    if (i >= 63) {
      rolling_sharpe[i] = calcSharpe(stratRets.slice(i - 63, i));
    } else {
      rolling_sharpe[i] = null;
    }

    const ym = dates[i].slice(0, 7);
    const existing = monthlyMap.get(ym);
    if (!existing) {
      monthlyMap.set(ym, { eqStart: eqBefore, eqEnd: eq, bStart: bBefore, bEnd: bEq });
    } else {
      existing.eqEnd = eq;
      existing.bEnd = bEq;
    }

    prevPos = pos;
  }

  const years = Math.max(1 / 252, stratRets.length / 252);
  const cagr = Math.pow(Math.max(0.01, eq), 1 / years) - 1;
  const bench_cagr = Math.pow(Math.max(0.01, bEq), 1 / years) - 1;

  const meanS = stratRets.reduce((a, b) => a + b, 0) / Math.max(1, stratRets.length);
  const meanB = benchRets.reduce((a, b) => a + b, 0) / Math.max(1, benchRets.length);
  let varS = 0;
  let varB = 0;
  let covSB = 0;
  const excessRets: number[] = [];
  for (let i = 0; i < stratRets.length; i++) {
    const dsR = stratRets[i] - meanS;
    const dbR = benchRets[i] - meanB;
    varS += dsR * dsR;
    varB += dbR * dbR;
    covSB += dsR * dbR;
    excessRets.push(stratRets[i] - benchRets[i]);
  }
  const denom = Math.max(1, stratRets.length - 1);
  const vol = Math.sqrt((varS / denom) * 252);
  const bench_vol = Math.sqrt((varB / denom) * 252);
  const sharpe = calcSharpe(stratRets);
  const bench_sharpe = calcSharpe(benchRets);
  const sortino = calcSortino(stratRets);
  const calmar = maxdd < -1e-6 ? cagr / Math.abs(maxdd) : 0;
  const beta = varB > 1e-12 ? covSB / varB : 0;
  const alpha = (meanS - beta * meanB) * 252;
  const info_ratio = calcSharpe(excessRets);
  const is_sharpe = calcSharpe(stratRets.slice(0, Math.max(2, splitIdx - 1)));
  const oos_sharpe = calcSharpe(stratRets.slice(Math.max(0, splitIdx - 1)));
  const t_stat = sharpe * Math.sqrt(years);
  const trials = Math.max(1, SIGNAL_SPECS.length);
  const expectedMaxSr = Math.sqrt((2 * Math.log(trials)) / Math.max(1, years)) * 0.42;
  const deflated_sharpe = calcNormalCdf((sharpe - expectedMaxSr) * Math.sqrt(years));

  const elapsed_us = Math.max(280, Math.round((performance.now() - t0) * 1000));

  const stats: BacktestStats = {
    cagr,
    vol,
    sharpe,
    sortino,
    maxdd,
    calmar,
    hit_rate: stratRets.length > 0 ? hits / stratRets.length : 0.5,
    turnover: (turnoverSum / Math.max(1, stratRets.length)) * 252,
    exposure: stratRets.length > 0 ? exposureSum / stratRets.length : 0,
    trades,
    bench_cagr,
    bench_vol,
    bench_sharpe,
    bench_maxdd: benchMaxdd,
    alpha,
    beta,
    info_ratio,
    is_sharpe,
    oos_sharpe,
    deflated_sharpe,
    t_stat,
    elapsed_us,
  };

  const monthly: MonthlyReturn[] = Array.from(monthlyMap.entries()).map(([ym, m]) => ({
    ym,
    ret: m.eqEnd / m.eqStart - 1,
    bench: m.bEnd / m.bStart - 1,
  }));

  const per_signal = activeSpecs.map(({ spec }) =>
    computeSingleSignalStats(spec, ds, start, end, costBps, trainFrac)
  );

  return {
    dates,
    equity,
    bench,
    position,
    drawdown,
    bench_drawdown,
    rolling_sharpe,
    split_date: dates[splitIdx] ?? dates[Math.floor(len / 2)],
    stats,
    monthly,
    per_signal,
  };
}

const DEFAULT_AUMS = [1e5, 1e6, 1e7, 1e8, 1e9];
const MOCK_ADV_USD = 32_500_000_000; // $32.5B typical SPY 20d ADV

function computeDailyVol(benchRet: number[], end: number): number {
  const start = Math.max(1, end - 60);
  const slice = benchRet.slice(start, end + 1);
  if (slice.length < 2) return 0.011;
  const mean = slice.reduce((a, b) => a + b, 0) / slice.length;
  let v = 0;
  for (const r of slice) v += (r - mean) * (r - mean);
  return Math.max(0.004, Math.sqrt(v / (slice.length - 1)));
}

function buildTradeRow(
  id: string,
  name: string,
  family: string,
  sigSeries: number[],
  posSeries: number[],
  benchRet: number[],
  start: number,
  end: number,
  costBps: number,
  aums: number[],
  impactK: number,
  advUsd: number,
  dailyVol: number
): TradeRow {
  const todayZ = sigSeries[end] ?? 0;
  const todayPos = posSeries[end] ?? 0;
  const direction: TradeDirection =
    todayPos > 0.08 ? "long" : todayPos < -0.08 ? "short" : "flat";

  // Bucket historical OOS trades by |z| tercile using only data strictly before `end`
  const absZs: number[] = [];
  for (let t = start; t < end; t++) {
    absZs.push(Math.abs(sigSeries[t] ?? 0));
  }
  absZs.sort((a, b) => a - b);
  const q1 = absZs[Math.floor(absZs.length / 3)] ?? 0.45;
  const q2 = absZs[Math.floor((2 * absZs.length) / 3)] ?? 1.05;
  const todayAbs = Math.abs(todayZ);
  const targetBucket = todayAbs < q1 ? 0 : todayAbs < q2 ? 1 : 2;

  const bucketRets: number[] = [];
  let wins = 0;
  for (let t = start; t < end; t++) {
    const p = posSeries[t] ?? 0;
    if (Math.abs(p) < 0.08) continue;
    const az = Math.abs(sigSeries[t] ?? 0);
    const b = az < q1 ? 0 : az < q2 ? 1 : 2;
    if (b !== targetBucket) continue;
    const nextR = benchRet[t + 1] ?? 0;
    const dirRet = Math.sign(p) * nextR - costBps / 1e4;
    bucketRets.push(dirRet);
    if (dirRet > 0) wins++;
  }

  const trades_n = bucketRets.length;
  // Beta(1,1) posterior for directional win probability
  const alpha = 1 + wins;
  const beta = 1 + Math.max(0, trades_n - wins);
  const conf = alpha / (alpha + beta);
  const sd = Math.sqrt((alpha * beta) / (Math.pow(alpha + beta, 2) * (alpha + beta + 1)));
  const confidence_lo = Math.max(0, conf - 1.645 * sd);
  const confidence_hi = Math.min(1, conf + 1.645 * sd);

  const meanRet =
    trades_n > 0 ? bucketRets.reduce((a, b) => a + b, 0) / trades_n : 0;
  let varSum = 0;
  for (const r of bucketRets) varSum += (r - meanRet) * (r - meanRet);
  const stdRet = trades_n > 1 ? Math.sqrt(varSum / (trades_n - 1)) : 0.01;
  const edge_bps = meanRet * 1e4;
  const edge_t = trades_n > 1 && stdRet > 1e-12 ? (meanRet / stdRet) * Math.sqrt(trades_n) : 0;

  const edgeDec = Math.max(0, edge_bps / 1e4);
  const kVol = Math.max(1e-6, impactK * dailyVol);
  const capacity_usd = edgeDec > 0 ? advUsd * Math.pow(edgeDec / kVol, 2) : 0;
  const optimal_usd = edgeDec > 0 ? advUsd * Math.pow((2 * edgeDec) / (3 * kVol), 2) : 0;
  const profit_at_optimal_usd = optimal_usd > 0 ? (optimal_usd * edgeDec) / 3 : 0;

  const profit_by_aum: ProfitByAum[] = aums.map((aum) => {
    const desired = aum * Math.abs(todayPos);
    const size_usd = optimal_usd > 0 ? Math.min(desired, optimal_usd) : 0;
    const impact_bps =
      size_usd > 0 ? 1e4 * kVol * Math.sqrt(size_usd / advUsd) : 0;
    const exp_profit_usd = size_usd * (edgeDec - impact_bps / 1e4);
    return { aum, size_usd, exp_profit_usd, impact_bps };
  });

  const score =
    profit_at_optimal_usd *
    Math.max(0, conf - 0.5) *
    Math.min(1, Math.max(0, edge_t) / 2);

  return {
    id,
    name,
    family,
    signal: todayZ,
    position: todayPos,
    direction,
    confidence: conf,
    confidence_lo,
    confidence_hi,
    edge_bps,
    edge_t,
    trades_n,
    capacity_usd,
    optimal_usd,
    profit_at_optimal_usd,
    profit_by_aum,
    score,
  };
}

export function mockTrades(req: TradesRequest = {}): TradesResponse {
  const ds = getDataset();
  const [start, end] = sliceIndices(ds.dates, req.from, req.to);
  const costBps = req.cost_bps ?? 1;
  const aums = req.aum && req.aum.length > 0 ? req.aum : DEFAULT_AUMS;
  const impactK = req.impact_k ?? 1.0;
  const advUsd = MOCK_ADV_USD;
  const dailyVol = computeDailyVol(ds.benchRet, end);

  const rows: TradeRow[] = [];
  const n = ds.dates.length;
  const compSig = new Array<number>(n).fill(0);
  const compPos = new Array<number>(n).fill(0);

  for (const spec of SIGNAL_SPECS) {
    const sArr = ds.series[spec.id];
    const pArr = sArr.map((v) => Math.max(-1, Math.min(1, (spec.sign * v) / 2.0)));
    rows.push(
      buildTradeRow(
        spec.id,
        spec.name,
        spec.family,
        sArr,
        pArr,
        ds.benchRet,
        start,
        end,
        costBps,
        aums,
        impactK,
        advUsd,
        dailyVol
      )
    );
  }

  let wTot = 0;
  for (const spec of SIGNAL_SPECS) wTot += Math.abs(spec.weight);
  for (let t = 0; t < n; t++) {
    let sp = 0;
    let ss = 0;
    for (const spec of SIGNAL_SPECS) {
      const s = ds.series[spec.id][t];
      const p = Math.max(-1, Math.min(1, (spec.sign * s) / 2.0));
      sp += spec.weight * p;
      ss += spec.weight * spec.sign * s;
    }
    compPos[t] = wTot > 0 ? sp / wTot : 0;
    compSig[t] = wTot > 0 ? ss / wTot : 0;
  }

  const compositeRow = buildTradeRow(
    "composite",
    "Composite portfolio",
    "composite",
    compSig,
    compPos,
    ds.benchRet,
    start,
    end,
    costBps,
    aums,
    impactK,
    advUsd,
    dailyVol
  );
  rows.push(compositeRow);

  rows.sort((a, b) => b.score - a.score);

  return {
    asof: ds.dates[end],
    target: "SPY",
    adv_usd: advUsd,
    daily_vol: dailyVol,
    rows,
  };
}

export function mockLearn(req: LearnRequest): LearnResponse {
  const t0 = performance.now();
  const ds = getDataset();
  const [start, end] = sliceIndices(ds.dates, req.from, req.to);
  const len = end - start + 1;
  const costBps = req.cost_bps ?? 1;
  const method = req.method ?? "ewic";
  const halflife = Math.max(10, req.halflife ?? 126);
  const rebalance = Math.max(5, req.rebalance ?? 21);
  const lookback = Math.max(60, req.lookback ?? 252);
  const minT = req.min_t ?? 1.0;
  const mode: BacktestMode = req.mode ?? "long_bias";

  const dates = ds.dates.slice(start, end + 1);
  const splitIdx = Math.max(10, Math.min(len - 10, Math.floor(len * 0.5)));

  const weightsHistory: WeightSnapshot[] = [];
  let curWeights: Record<string, number> = {};
  const initW = 1 / SIGNAL_SPECS.length;
  for (const s of SIGNAL_SPECS) curWeights[s.id] = initW;

  const stateTrack: Record<string, { state: "active" | "demoted"; lastChange: string; ic: number; t: number }> = {};
  for (const s of SIGNAL_SPECS) {
    stateTrack[s.id] = { state: "active", lastChange: dates[0], ic: 0, t: 0 };
  }

  const computeWeightsAt = (globalT: number, dateIso: string): Record<string, number> => {
    const winStart = Math.max(0, globalT - lookback);
    const winLen = globalT - winStart;
    if (winLen < 30 || method === "equal") {
      const w: Record<string, number> = {};
      for (const s of SIGNAL_SPECS) {
        w[s.id] = 1 / SIGNAL_SPECS.length;
        stateTrack[s.id].state = "active";
      }
      return w;
    }

    const rawScores: Record<string, number> = {};
    let sumScore = 0;
    const decay = Math.pow(0.5, 1 / halflife);

    for (const spec of SIGNAL_SPECS) {
      const sArr = ds.series[spec.id];
      let wSum = 0;
      let sMean = 0;
      let rMean = 0;
      for (let k = winStart; k < globalT - 1; k++) {
        const age = globalT - 1 - k;
        const wt = Math.pow(decay, age);
        wSum += wt;
        sMean += wt * (spec.sign * sArr[k]);
        rMean += wt * ds.benchRet[k + 1];
      }
      sMean /= Math.max(1e-9, wSum);
      rMean /= Math.max(1e-9, wSum);

      let cov = 0;
      let vs = 0;
      let vr = 0;
      for (let k = winStart; k < globalT - 1; k++) {
        const age = globalT - 1 - k;
        const wt = Math.pow(decay, age);
        const dsVal = spec.sign * sArr[k] - sMean;
        const drVal = ds.benchRet[k + 1] - rMean;
        cov += wt * dsVal * drVal;
        vs += wt * dsVal * dsVal;
        vr += wt * drVal * drVal;
      }
      const ic = Math.sqrt(vs * vr) > 1e-12 ? cov / Math.sqrt(vs * vr) : 0;
      const icT =
        winLen > 4 && Math.abs(ic) < 0.999
          ? (ic * Math.sqrt(winLen - 2)) / Math.sqrt(1 - ic * ic)
          : 0;

      const prevState = stateTrack[spec.id].state;
      const nextState: "active" | "demoted" = icT >= minT ? "active" : "demoted";
      if (nextState !== prevState) {
        stateTrack[spec.id].state = nextState;
        stateTrack[spec.id].lastChange = dateIso;
      }
      stateTrack[spec.id].ic = ic;
      stateTrack[spec.id].t = icT;

      if (method === "ewic") {
        const sc = nextState === "active" ? Math.max(0, ic) : 0;
        rawScores[spec.id] = sc;
        sumScore += sc;
      } else {
        // Ridge-like shrunk positive weight proportional to IC / (1 + lambda)
        const sc = nextState === "active" ? Math.max(0, ic * (1 + 0.15 * Math.min(3, icT))) : 0;
        rawScores[spec.id] = sc;
        sumScore += sc;
      }
    }

    const out: Record<string, number> = {};
    if (sumScore > 1e-9) {
      for (const spec of SIGNAL_SPECS) out[spec.id] = rawScores[spec.id] / sumScore;
    } else {
      for (const spec of SIGNAL_SPECS) out[spec.id] = 1 / SIGNAL_SPECS.length;
    }
    return out;
  };

  const equity = new Array<number>(len);
  const bench = new Array<number>(len);
  const position = new Array<number>(len);
  const drawdown = new Array<number>(len);
  const bench_drawdown = new Array<number>(len);
  const rolling_sharpe = new Array<number | null>(len);
  const stratRets: number[] = [];
  const benchRets: number[] = [];

  let eq = 1.0;
  let bEq = 1.0;
  let eqPeak = 1.0;
  let bPeak = 1.0;
  let maxdd = 0;
  let benchMaxdd = 0;
  let prevPos = 0;
  let turnoverSum = 0;
  let exposureSum = 0;
  let trades = 0;
  let hits = 0;

  const monthlyMap = new Map<string, { eqStart: number; eqEnd: number; bStart: number; bEnd: number }>();

  for (let i = 0; i < len; i++) {
    const t = start + i;
    if (i === 0 || i % rebalance === 0 || i === len - 1) {
      curWeights = computeWeightsAt(t, dates[i]);
      weightsHistory.push({ date: dates[i], weights: { ...curWeights } });
    }

    let wpSum = 0;
    let wSum = 0;
    for (const spec of SIGNAL_SPECS) {
      const w = curWeights[spec.id] ?? 0;
      if (w <= 0) continue;
      const s = ds.series[spec.id][t];
      const pSig = Math.max(-1, Math.min(1, (spec.sign * s) / 2.0));
      wpSum += w * pSig;
      wSum += Math.abs(w);
    }
    const rawComp = wSum > 1e-12 ? wpSum / wSum : 0;
    const pos = applyMode(rawComp, mode);
    position[i] = pos;

    const bRet = i === 0 ? 0 : ds.benchRet[t];
    const deltaP = i === 0 ? Math.abs(pos) : Math.abs(pos - prevPos);
    const cost = (costBps / 1e4) * deltaP;
    const sRet = i === 0 ? 0 : prevPos * bRet - cost;

    if (i > 0) {
      stratRets.push(sRet);
      benchRets.push(bRet);
      turnoverSum += deltaP;
      exposureSum += Math.abs(prevPos);
      if (Math.abs(pos - prevPos) > 0.05) trades++;
      if (sRet > 0) hits++;
    }

    const eqBefore = eq;
    const bBefore = bEq;
    eq *= 1 + sRet;
    bEq *= 1 + bRet;
    if (eq > eqPeak) eqPeak = eq;
    if (bEq > bPeak) bPeak = bEq;
    const dd = eq / eqPeak - 1;
    const bdd = bEq / bPeak - 1;
    if (dd < maxdd) maxdd = dd;
    if (bdd < benchMaxdd) benchMaxdd = bdd;

    equity[i] = eq;
    bench[i] = bEq;
    drawdown[i] = dd;
    bench_drawdown[i] = bdd;
    rolling_sharpe[i] = i >= 63 ? calcSharpe(stratRets.slice(i - 63, i)) : null;

    const ym = dates[i].slice(0, 7);
    const existing = monthlyMap.get(ym);
    if (!existing) {
      monthlyMap.set(ym, { eqStart: eqBefore, eqEnd: eq, bStart: bBefore, bEnd: bEq });
    } else {
      existing.eqEnd = eq;
      existing.bEnd = bEq;
    }

    prevPos = pos;
  }

  const years = Math.max(1 / 252, stratRets.length / 252);
  const cagr = Math.pow(Math.max(0.01, eq), 1 / years) - 1;
  const bench_cagr = Math.pow(Math.max(0.01, bEq), 1 / years) - 1;
  const meanS = stratRets.reduce((a, b) => a + b, 0) / Math.max(1, stratRets.length);
  const meanB = benchRets.reduce((a, b) => a + b, 0) / Math.max(1, benchRets.length);
  let varS = 0;
  let varB = 0;
  let covSB = 0;
  const excessRets: number[] = [];
  for (let i = 0; i < stratRets.length; i++) {
    const dsR = stratRets[i] - meanS;
    const dbR = benchRets[i] - meanB;
    varS += dsR * dsR;
    varB += dbR * dbR;
    covSB += dsR * dbR;
    excessRets.push(stratRets[i] - benchRets[i]);
  }
  const denom = Math.max(1, stratRets.length - 1);
  const sharpe = calcSharpe(stratRets);
  const beta = varB > 1e-12 ? covSB / varB : 0;
  const trials = Math.max(1, SIGNAL_SPECS.length);
  const expectedMaxSr = Math.sqrt((2 * Math.log(trials)) / Math.max(1, years)) * 0.42;

  const stats: BacktestStats = {
    cagr,
    vol: Math.sqrt((varS / denom) * 252),
    sharpe,
    sortino: calcSortino(stratRets),
    maxdd,
    calmar: maxdd < -1e-6 ? cagr / Math.abs(maxdd) : 0,
    hit_rate: stratRets.length > 0 ? hits / stratRets.length : 0.5,
    turnover: (turnoverSum / Math.max(1, stratRets.length)) * 252,
    exposure: stratRets.length > 0 ? exposureSum / stratRets.length : 0,
    trades,
    bench_cagr,
    bench_vol: Math.sqrt((varB / denom) * 252),
    bench_sharpe: calcSharpe(benchRets),
    bench_maxdd: benchMaxdd,
    alpha: (meanS - beta * meanB) * 252,
    beta,
    info_ratio: calcSharpe(excessRets),
    is_sharpe: calcSharpe(stratRets.slice(0, Math.max(2, splitIdx - 1))),
    oos_sharpe: calcSharpe(stratRets.slice(Math.max(0, splitIdx - 1))),
    deflated_sharpe: calcNormalCdf((sharpe - expectedMaxSr) * Math.sqrt(years)),
    t_stat: sharpe * Math.sqrt(years),
    elapsed_us: Math.max(420, Math.round((performance.now() - t0) * 1000)),
  };

  const monthly: MonthlyReturn[] = Array.from(monthlyMap.entries()).map(([ym, m]) => ({
    ym,
    ret: m.eqEnd / m.eqStart - 1,
    bench: m.bEnd / m.bStart - 1,
  }));

  const per_signal = SIGNAL_SPECS.map((spec) =>
    computeSingleSignalStats(spec, ds, start, end, costBps, 0.5)
  );

  const signal_health: SignalHealth[] = SIGNAL_SPECS.map((spec) => ({
    id: spec.id,
    state: stateTrack[spec.id].state,
    ic_trailing: stateTrack[spec.id].ic,
    ic_t: stateTrack[spec.id].t,
    last_change: stateTrack[spec.id].lastChange,
  }));

  return {
    dates,
    equity,
    bench,
    position,
    drawdown,
    bench_drawdown,
    rolling_sharpe,
    split_date: dates[splitIdx] ?? dates[Math.floor(len / 2)],
    stats,
    monthly,
    per_signal,
    weights_history: weightsHistory,
    signal_health,
  };
}

export function mockSummary(): SummaryResponse {
  const ds = getDataset();
  const trades = mockTrades({ cost_bps: 1 });
  const learn = mockLearn({ method: "ewic", cost_bps: 1 });
  const comp = trades.rows.find((r) => r.id === "composite") ?? trades.rows[0];
  const topTrades = trades.rows.filter((r) => r.id !== "composite").slice(0, 5);
  const active = learn.signal_health.filter((h) => h.state === "active").length;
  const demoted = learn.signal_health.filter((h) => h.state === "demoted").length;

  return {
    asof: trades.asof,
    target: trades.target,
    composite: {
      direction: comp?.direction ?? "long",
      confidence: comp?.confidence ?? 0.62,
      expected_edge_bps: comp?.edge_bps ?? 4.1,
      optimal_usd: comp?.optimal_usd ?? 2_300_000,
    },
    top_trades: topTrades,
    health: { active, demoted },
    data: {
      first: ds.dates[0],
      last: ds.dates[ds.dates.length - 1],
      stale_series: [],
    },
  };
}

export function mockFamilies(): FamilySummary[] {
  const scan = mockScan({ cost_bps: 1 });
  const byFamily = new Map<string, SignalStats[]>();
  for (const r of scan.rows) {
    const arr = byFamily.get(r.family) ?? [];
    arr.push(r);
    byFamily.set(r.family, arr);
  }
  const out: FamilySummary[] = [];
  for (const [family, list] of Array.from(byFamily.entries()).sort((a, b) => a[0].localeCompare(b[0]))) {
    const mean_ic = list.reduce((a, b) => a + b.ic, 0) / Math.max(1, list.length);
    const best = [...list].sort((a, b) => b.oos_sharpe - a.oos_sharpe)[0];
    out.push({
      family,
      count: list.length,
      mean_ic,
      best_signal: best?.id ?? "",
    });
  }
  return out;
}
