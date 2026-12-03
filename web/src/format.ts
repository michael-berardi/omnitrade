export function isFiniteNum(v: number | null | undefined): v is number {
  return typeof v === "number" && Number.isFinite(v);
}

export function fmtPct(v: number | null | undefined, digits = 2, signed = false): string {
  if (!isFiniteNum(v)) return "—";
  const pct = v * 100;
  const prefix = signed && pct > 0 ? "+" : "";
  return `${prefix}${pct.toFixed(digits)}%`;
}

export function fmtNum(v: number | null | undefined, digits = 2, signed = false): string {
  if (!isFiniteNum(v)) return "—";
  const prefix = signed && v > 0 ? "+" : "";
  return `${prefix}${v.toFixed(digits)}`;
}

export function fmtBps(v: number | null | undefined, digits = 1, signed = true): string {
  if (!isFiniteNum(v)) return "—";
  const prefix = signed && v > 0 ? "+" : "";
  return `${prefix}${v.toFixed(digits)} bps`;
}

export function fmtUsd(v: number | null | undefined, signed = false): string {
  if (!isFiniteNum(v)) return "—";
  const abs = Math.abs(v);
  const sign = v < 0 ? "-" : signed && v > 0 ? "+" : "";
  if (abs >= 1e9) return `${sign}$${(abs / 1e9).toFixed(abs >= 1e10 ? 1 : 2)}B`;
  if (abs >= 1e6) return `${sign}$${(abs / 1e6).toFixed(abs >= 1e8 ? 0 : 1)}M`;
  if (abs >= 1e3) return `${sign}$${(abs / 1e3).toFixed(abs >= 1e5 ? 0 : 1)}k`;
  if (abs >= 1) return `${sign}$${Math.round(abs).toLocaleString("en-US")}`;
  if (abs === 0) return "$0";
  return `${sign}$${abs.toFixed(2)}`;
}

export function fmtAumLabel(aum: number): string {
  if (aum >= 1e9) return `$${(aum / 1e9).toFixed(0)}B`;
  if (aum >= 1e6) return `$${(aum / 1e6).toFixed(0)}M`;
  if (aum >= 1e3) return `$${(aum / 1e3).toFixed(0)}k`;
  return `$${aum}`;
}

export function fmtInt(v: number | null | undefined): string {
  if (!isFiniteNum(v)) return "—";
  return Math.round(v).toLocaleString("en-US");
}

export function fmtElapsed(us: number | null | undefined): string {
  if (!isFiniteNum(us)) return "—";
  if (us < 1000) return `${Math.round(us)} µs`;
  if (us < 1_000_000) return `${(us / 1000).toFixed(1)} ms`;
  return `${(us / 1_000_000).toFixed(2)} s`;
}

export function fmtFamilyName(family: string): string {
  return family
    .replace(/[_-]+/g, " ")
    .replace(/\b\w/g, (c) => c.toUpperCase());
}

export function valueClass(v: number | null | undefined, invert = false): string {
  if (!isFiniteNum(v) || Math.abs(v) < 1e-9) return "val-neutral";
  const positive = invert ? v < 0 : v > 0;
  return positive ? "val-pos" : "val-neg";
}

function rankArray(arr: number[]): number[] {
  const indexed = arr.map((v, i) => ({ v, i }));
  indexed.sort((a, b) => a.v - b.v);
  const ranks = new Array<number>(arr.length);
  let i = 0;
  while (i < indexed.length) {
    let j = i;
    while (j + 1 < indexed.length && indexed[j + 1].v === indexed[i].v) {
      j++;
    }
    const avgRank = (i + j) / 2 + 1;
    for (let k = i; k <= j; k++) {
      ranks[indexed[k].i] = avgRank;
    }
    i = j + 1;
  }
  return ranks;
}

export function computeCorrelation(
  a: (number | null)[],
  b: (number | null)[],
  method: "pearson" | "spearman"
): { r: number | null; n: number } {
  const xs: number[] = [];
  const ys: number[] = [];
  const len = Math.min(a.length, b.length);
  for (let i = 0; i < len; i++) {
    const va = a[i];
    const vb = b[i];
    if (isFiniteNum(va) && isFiniteNum(vb)) {
      xs.push(va);
      ys.push(vb);
    }
  }
  const n = xs.length;
  if (n < 3) return { r: null, n };

  const u = method === "spearman" ? rankArray(xs) : xs;
  const v = method === "spearman" ? rankArray(ys) : ys;

  let sumU = 0;
  let sumV = 0;
  for (let i = 0; i < n; i++) {
    sumU += u[i];
    sumV += v[i];
  }
  const meanU = sumU / n;
  const meanV = sumV / n;

  let cov = 0;
  let varU = 0;
  let varV = 0;
  for (let i = 0; i < n; i++) {
    const du = u[i] - meanU;
    const dv = v[i] - meanV;
    cov += du * dv;
    varU += du * du;
    varV += dv * dv;
  }
  const denom = Math.sqrt(varU * varV);
  if (denom < 1e-12) return { r: 0, n };
  return { r: Math.max(-1, Math.min(1, cov / denom)), n };
}
