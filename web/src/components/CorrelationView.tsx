import { useEffect, useMemo, useState } from "preact/hooks";
import type { MetaResponse, PaletteMode, SeriesResponse } from "../types";
import { fetchSeries } from "../api";
import { computeCorrelation, fmtNum } from "../format";
import { CHART_PALETTES, heatCellStyle } from "../theme";
import { CanvasChart } from "./CanvasChart";
import { MetricLabel } from "./Tooltip";

export interface CorrelationViewProps {
  meta: MetaResponse;
  from: string;
  to: string;
  activeFamily: string | null;
  selectedIds: Set<string>;
  palette: PaletteMode;
}

interface PairCell {
  i: number;
  j: number;
  r: number | null;
  n: number;
}

export function CorrelationView({
  meta,
  from,
  to,
  activeFamily,
  selectedIds,
  palette,
}: CorrelationViewProps) {
  const [scope, setScope] = useState<"selected" | "all">(
    selectedIds.size >= 2 ? "selected" : "all"
  );
  const [method, setMethod] = useState<"pearson" | "spearman">("pearson");
  const [seriesMap, setSeriesMap] = useState<Record<string, SeriesResponse>>({});
  const [loading, setLoading] = useState(false);
  const [hoveredPair, setHoveredPair] = useState<[number, number] | null>(null);
  const [pinnedPair, setPinnedPair] = useState<[number, number] | null>(null);

  const activeSignals = useMemo(() => {
    const base = activeFamily
      ? meta.signals.filter((s) => s.family === activeFamily)
      : meta.signals;
    if (scope === "selected" && selectedIds.size >= 2) {
      const sub = base.filter((s) => selectedIds.has(s.id));
      if (sub.length >= 2) return sub;
    }
    return base;
  }, [meta.signals, activeFamily, scope, selectedIds]);

  useEffect(() => {
    const ac = new AbortController();
    setLoading(true);
    Promise.all(
      activeSignals.map(async (sig) => {
        const res = await fetchSeries(sig.id, from, to, ac.signal);
        return [sig.id, res] as const;
      })
    )
      .then((entries) => {
        if (ac.signal.aborted) return;
        const next: Record<string, SeriesResponse> = {};
        for (const [id, data] of entries) next[id] = data;
        setSeriesMap(next);
      })
      .catch(() => {
        // Ignore abort
      })
      .finally(() => {
        if (!ac.signal.aborted) setLoading(false);
      });
    return () => ac.abort();
  }, [activeSignals, from, to]);

  const matrix = useMemo(() => {
    const n = activeSignals.length;
    const grid: PairCell[][] = [];
    let absSum = 0;
    let rawSum = 0;
    let pairCount = 0;
    let maxPair: { a: string; b: string; r: number } | null = null;
    let minPair: { a: string; b: string; r: number } | null = null;

    for (let i = 0; i < n; i++) {
      const row: PairCell[] = [];
      const sa = seriesMap[activeSignals[i].id];
      for (let j = 0; j < n; j++) {
        if (i === j) {
          row.push({ i, j, r: 1, n: sa?.values.length ?? 0 });
          continue;
        }
        const sb = seriesMap[activeSignals[j].id];
        if (!sa || !sb) {
          row.push({ i, j, r: null, n: 0 });
          continue;
        }
        const mapB = new Map<string, number | null>();
        for (let k = 0; k < sb.dates.length; k++) mapB.set(sb.dates[k], sb.values[k]);
        const alignedA: (number | null)[] = [];
        const alignedB: (number | null)[] = [];
        for (let k = 0; k < sa.dates.length; k++) {
          const d = sa.dates[k];
          if (mapB.has(d)) {
            alignedA.push(sa.values[k]);
            alignedB.push(mapB.get(d)!);
          }
        }
        const { r, n: obs } = computeCorrelation(alignedA, alignedB, method);
        row.push({ i, j, r, n: obs });
        if (j > i && r !== null) {
          absSum += Math.abs(r);
          rawSum += r;
          pairCount++;
          if (!maxPair || r > maxPair.r) {
            maxPair = { a: activeSignals[i].name, b: activeSignals[j].name, r };
          }
          if (!minPair || r < minPair.r) {
            minPair = { a: activeSignals[i].name, b: activeSignals[j].name, r };
          }
        }
      }
      grid.push(row);
    }

    const meanAbs = pairCount > 0 ? absSum / pairCount : 0;
    const meanRaw = pairCount > 0 ? rawSum / pairCount : 0;
    const effBets = n > 0 ? n / (1 + Math.max(0, n - 1) * Math.max(0, meanRaw)) : 0;
    return { grid, meanAbs, effBets, maxPair, minPair };
  }, [activeSignals, seriesMap, method]);

  const activePair = pinnedPair ?? hoveredPair ?? (activeSignals.length >= 2 ? [0, 1] : null);
  const pairChart = useMemo(() => {
    if (!activePair) return null;
    const [i, j] = activePair;
    const sigA = activeSignals[i];
    const sigB = activeSignals[j];
    if (!sigA || !sigB) return null;
    const sa = seriesMap[sigA.id];
    const sb = seriesMap[sigB.id];
    if (!sa || !sb) return null;
    const mapB = new Map<string, number | null>();
    for (let k = 0; k < sb.dates.length; k++) mapB.set(sb.dates[k], sb.values[k]);
    const dates: string[] = [];
    const va: (number | null)[] = [];
    const vb: (number | null)[] = [];
    for (let k = 0; k < sa.dates.length; k++) {
      const d = sa.dates[k];
      if (mapB.has(d)) {
        dates.push(d);
        va.push(sa.values[k]);
        vb.push(mapB.get(d)!);
      }
    }
    const { r } = computeCorrelation(va, vb, method);
    return { sigA, sigB, dates, va, vb, r };
  }, [activePair, activeSignals, seriesMap, method]);

  const colors = CHART_PALETTES[palette];

  return (
    <div class="view-stack">
      <div class="view-header-bar">
        <div>
          <h1 class="view-title">Correlation</h1>
          <p class="view-subtitle">
            Check how much your signals overlap. Lower correlation means more independent sources of return.
          </p>
        </div>
        {loading && <span class="loading-pill">Loading series…</span>}
      </div>

      <div class="panel-card controls-panel">
        <div class="control-group" role="group" aria-label="Correlation method">
          <span class="control-label">Method</span>
          <div class="seg-group">
            {(["pearson", "spearman"] as const).map((m) => (
              <button
                key={m}
                type="button"
                class={`seg-btn ${method === m ? "is-active" : ""}`}
                aria-pressed={method === m}
                onClick={() => setMethod(m)}
              >
                {m === "pearson" ? "Linear (Pearson)" : "Rank (Spearman)"}
              </button>
            ))}
          </div>
        </div>

        <div class="control-group" role="group" aria-label="Signal scope">
          <span class="control-label">Signals</span>
          <div class="seg-group">
            <button
              type="button"
              class={`seg-btn ${scope === "selected" ? "is-active" : ""}`}
              aria-pressed={scope === "selected"}
              onClick={() => setScope("selected")}
            >
              In composite
            </button>
            <button
              type="button"
              class={`seg-btn ${scope === "all" ? "is-active" : ""}`}
              aria-pressed={scope === "all"}
              onClick={() => setScope("all")}
            >
              All signals
            </button>
          </div>
        </div>
      </div>

      <div class="kpi-grid">
        <div class="kpi-card">
          <MetricLabel metricKey="mean_abs_corr" />
          <div class="kpi-val mono">{fmtNum(matrix.meanAbs, 2)}</div>
          <div class="kpi-sub">Lower means more diverse</div>
        </div>
        <div class="kpi-card">
          <MetricLabel metricKey="eff_bets" />
          <div class="kpi-val mono">{fmtNum(matrix.effBets, 1)}</div>
          <div class="kpi-sub mono">out of {activeSignals.length} signals</div>
        </div>
        <div class="kpi-card">
          <div class="kpi-label">Most similar pair</div>
          <div class="kpi-val mono">{matrix.maxPair ? fmtNum(matrix.maxPair.r, 2, true) : "—"}</div>
          <div class="kpi-sub">
            {matrix.maxPair ? `${matrix.maxPair.a} · ${matrix.maxPair.b}` : "—"}
          </div>
        </div>
        <div class="kpi-card">
          <div class="kpi-label">Most opposite pair</div>
          <div class="kpi-val mono">{matrix.minPair ? fmtNum(matrix.minPair.r, 2, true) : "—"}</div>
          <div class="kpi-sub">
            {matrix.minPair ? `${matrix.minPair.a} · ${matrix.minPair.b}` : "—"}
          </div>
        </div>
      </div>

      <section class="panel-card">
        <div class="panel-header">
          <div>
            <h2 class="panel-title">Pairwise overlap matrix</h2>
            <p class="panel-desc">Hover or click any cell to compare those two signals side by side below.</p>
          </div>
        </div>
        <div class="table-scroll">
          <table class="data-table corr-table">
            <thead>
              <tr>
                <th>Signal</th>
                {activeSignals.map((sig) => (
                  <th key={sig.id} class="num mono corr-col-head" title={sig.name}>
                    {sig.id.replace("signal_", "S")}
                  </th>
                ))}
              </tr>
            </thead>
            <tbody>
              {activeSignals.map((sig, i) => (
                <tr key={sig.id}>
                  <td class="corr-row-head" title={sig.id}>
                    <span class="sig-name">{sig.name}</span>
                  </td>
                  {matrix.grid[i]?.map((cell, j) => {
                    const isPinned = pinnedPair && pinnedPair[0] === i && pinnedPair[1] === j;
                    const style =
                      i === j
                        ? { backgroundColor: "rgba(139, 124, 246, 0.14)", color: "var(--text-muted)" }
                        : heatCellStyle(cell.r, 1, palette);
                    return (
                      <td
                        key={`${i}-${j}`}
                        class={`num mono heat-cell corr-cell ${isPinned ? "is-pinned" : ""}`}
                        style={style}
                        onMouseEnter={() => {
                          if (i !== j) setHoveredPair([i, j]);
                        }}
                        onClick={() => {
                          if (i !== j) setPinnedPair([i, j]);
                        }}
                      >
                        {cell.r !== null ? cell.r.toFixed(2) : "—"}
                      </td>
                    );
                  })}
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </section>

      {pairChart && (
        <div class="panel-card chart-card-pad">
          <CanvasChart
            title={`${pairChart.sigA.name} vs ${pairChart.sigB.name}`}
            subtitle={`r = ${fmtNum(pairChart.r, 2, true)} · Click any date to inspect`}
            dates={pairChart.dates}
            series={[
              {
                id: pairChart.sigA.id,
                label: pairChart.sigA.name,
                values: pairChart.va,
                color: colors.accent,
                lineWidth: 1.7,
                formatValue: (v) => fmtNum(v, 2, true),
              },
              {
                id: pairChart.sigB.id,
                label: pairChart.sigB.name,
                values: pairChart.vb,
                color: colors.pos,
                lineWidth: 1.5,
                formatValue: (v) => fmtNum(v, 2, true),
              },
            ]}
            palette={palette}
            height={210}
            zeroLine
            yFormat={(v) => fmtNum(v, 1)}
          />
        </div>
      )}
    </div>
  );
}
