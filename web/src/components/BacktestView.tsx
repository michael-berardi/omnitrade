import { useMemo, useState } from "preact/hooks";
import type {
  BacktestMode,
  BacktestResult,
  MetaResponse,
  PaletteMode,
  WeightingMethod,
} from "../types";
import { CHART_PALETTES, heatCellStyle } from "../theme";
import { fmtElapsed, fmtInt, fmtNum, fmtPct, valueClass } from "../format";
import { CanvasChart } from "./CanvasChart";
import { MetricLabel } from "./Tooltip";

export interface BacktestViewProps {
  meta: MetaResponse;
  result: BacktestResult | null;
  loading: boolean;
  mode: BacktestMode;
  weighting: WeightingMethod;
  trainFrac: number;
  logScale: boolean;
  selectedIds: Set<string>;
  weights: Record<string, number>;
  palette: PaletteMode;
  onModeChange: (mode: BacktestMode) => void;
  onWeightingChange: (w: WeightingMethod) => void;
  onTrainFracChange: (frac: number) => void;
  onToggleLogScale: () => void;
  onWeightChange: (id: string, weight: number) => void;
  onToggleSignal: (id: string) => void;
  onInspectSignal: (id: string) => void;
}

const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

const WEIGHTING_OPTIONS: { id: WeightingMethod; label: string }[] = [
  { id: "pack", label: "Pack" },
  { id: "equal", label: "Equal" },
  { id: "ewic", label: "Adaptive EW-IC" },
  { id: "ridge", label: "Ridge" },
];

const MODE_LABELS: Record<BacktestMode, string> = {
  long_only: "Long only",
  long_bias: "Long bias",
  long_short: "Long / Short",
};

export function BacktestView({
  meta,
  result,
  loading,
  mode,
  weighting,
  trainFrac,
  logScale,
  selectedIds,
  weights,
  palette,
  onModeChange,
  onWeightingChange,
  onTrainFracChange,
  onToggleLogScale,
  onWeightChange,
  onToggleSignal,
  onInspectSignal,
}: BacktestViewProps) {
  const [hoverIdx, setHoverIdx] = useState<number | null>(null);
  const [pinnedIdx, setPinnedIdx] = useState<number | null>(null);
  const [monthlyView, setMonthlyView] = useState<"strategy" | "excess" | "bench">("strategy");

  const colors = CHART_PALETTES[palette];
  const stats = result?.stats;

  const monthlyGrid = useMemo(() => {
    if (!result) {
      return {
        years: [] as string[],
        cells: new Map<string, number>(),
        ytd: new Map<string, number>(),
        maxAbs: 0.08,
      };
    }
    const yearsSet = new Set<string>();
    const cells = new Map<string, number>();
    const ytdStrat = new Map<string, number>();
    const ytdBench = new Map<string, number>();

    for (const m of result.monthly) {
      const [yr, mo] = m.ym.split("-");
      if (!yr || !mo) continue;
      yearsSet.add(yr);
      const val =
        monthlyView === "strategy"
          ? m.ret
          : monthlyView === "excess"
          ? m.ret - m.bench
          : m.bench;
      cells.set(`${yr}-${mo}`, val);
      ytdStrat.set(yr, (ytdStrat.get(yr) ?? 1) * (1 + m.ret));
      ytdBench.set(yr, (ytdBench.get(yr) ?? 1) * (1 + m.bench));
    }

    const ytd = new Map<string, number>();
    for (const yr of yearsSet) {
      const sTot = (ytdStrat.get(yr) ?? 1) - 1;
      const bTot = (ytdBench.get(yr) ?? 1) - 1;
      ytd.set(
        yr,
        monthlyView === "strategy" ? sTot : monthlyView === "excess" ? sTot - bTot : bTot
      );
    }

    let maxAbs = 0.04;
    for (const v of cells.values()) {
      if (Math.abs(v) > maxAbs) maxAbs = Math.abs(v);
    }
    return {
      years: Array.from(yearsSet).sort(),
      cells,
      ytd,
      maxAbs: Math.min(0.18, maxAbs),
    };
  }, [result, monthlyView]);

  const activeMetaSignals = useMemo(() => {
    if (selectedIds.size === 0) return meta.signals;
    return meta.signals.filter((s) => selectedIds.has(s.id));
  }, [meta.signals, selectedIds]);

  return (
    <div class="view-stack">
      <div class="view-header-bar">
        <div>
          <h1 class="view-title">Backtest</h1>
          <p class="view-subtitle">
            Historical simulation on <strong class="mono">{meta.target}</strong>. Click any chart point to pin that date across all four panels.
          </p>
        </div>
        <div class="header-actions">
          {stats && (
            <span class="mono muted-id">Computed in {fmtElapsed(stats.elapsed_us)}</span>
          )}
          {loading && <span class="loading-pill">Running…</span>}
        </div>
      </div>

      {/* Controls bar */}
      <div class="panel-card controls-panel">
        <div class="control-group" role="group" aria-label="Weighting method">
          <span class="control-label">Weighting</span>
          <div class="seg-group">
            {WEIGHTING_OPTIONS.map((opt) => (
              <button
                key={opt.id}
                type="button"
                class={`seg-btn ${weighting === opt.id ? "is-active" : ""}`}
                aria-pressed={weighting === opt.id}
                onClick={() => onWeightingChange(opt.id)}
              >
                {opt.label}
              </button>
            ))}
          </div>
        </div>

        <div class="control-group" role="group" aria-label="Position mode">
          <span class="control-label">Position mode</span>
          <div class="seg-group">
            {(["long_only", "long_bias", "long_short"] as BacktestMode[]).map((m) => (
              <button
                key={m}
                type="button"
                class={`seg-btn ${mode === m ? "is-active" : ""}`}
                aria-pressed={mode === m}
                onClick={() => onModeChange(m)}
              >
                {MODE_LABELS[m]}
              </button>
            ))}
          </div>
        </div>

        {weighting === "pack" && (
          <div class="control-group">
            <label class="control-label" for="train-frac-range">
              Train / test split
            </label>
            <input
              id="train-frac-range"
              type="range"
              min="0.2"
              max="0.8"
              step="0.05"
              value={trainFrac}
              onInput={(e) => onTrainFracChange(parseFloat((e.target as HTMLInputElement).value))}
            />
            <span class="mono muted-id">{Math.round(trainFrac * 100)}%</span>
          </div>
        )}
      </div>

      {/* Headline KPI cards */}
      {stats && (
        <div class="kpi-grid">
          <div class="kpi-card">
            <MetricLabel metricKey="oos_sharpe" />
            <div class={`kpi-val mono ${valueClass(stats.oos_sharpe)}`}>
              {fmtNum(stats.oos_sharpe)}
            </div>
            <div class="kpi-sub mono">
              In-sample {fmtNum(stats.is_sharpe)} · Overfit check {fmtPct(stats.deflated_sharpe, 0)}
            </div>
          </div>
          <div class="kpi-card">
            <MetricLabel metricKey="cagr" />
            <div class={`kpi-val mono ${valueClass(stats.cagr)}`}>
              {fmtPct(stats.cagr, 1, true)}
            </div>
            <div class="kpi-sub mono">
              {meta.target} {fmtPct(stats.bench_cagr, 1, true)}
            </div>
          </div>
          <div class="kpi-card">
            <MetricLabel metricKey="maxdd" />
            <div class="kpi-val mono val-neg">{fmtPct(stats.maxdd, 1)}</div>
            <div class="kpi-sub mono">
              {meta.target} {fmtPct(stats.bench_maxdd, 1)}
            </div>
          </div>
          <div class="kpi-card">
            <MetricLabel metricKey="sharpe" />
            <div class={`kpi-val mono ${valueClass(stats.sharpe)}`}>
              {fmtNum(stats.sharpe)}
            </div>
            <div class="kpi-sub mono">
              {meta.target} {fmtNum(stats.bench_sharpe)} · t = {fmtNum(stats.t_stat, 2)}
            </div>
          </div>
        </div>
      )}

      {/* Main 2-column grid: 4 synchronized charts + stats ledger / weights */}
      <div class="backtest-grid">
        <div class="charts-column">
          {result ? (
            <>
              <div class="panel-card chart-card-pad">
                <CanvasChart
                  title="Equity growth vs benchmark"
                  dates={result.dates}
                  series={[
                    {
                      id: "eq",
                      label: weighting === "pack" ? "Strategy" : `Strategy (${weighting})`,
                      values: result.equity,
                      color: colors.accent,
                      lineWidth: 2,
                      formatValue: (v) => `${v.toFixed(2)}×`,
                    },
                    {
                      id: "bench",
                      label: meta.target,
                      values: result.bench,
                      color: colors.bench,
                      dashed: true,
                      lineWidth: 1.3,
                      formatValue: (v) => `${v.toFixed(2)}×`,
                    },
                  ]}
                  palette={palette}
                  height={240}
                  logScale={logScale}
                  splitDate={result.split_date}
                  yFormat={(v) => `${v.toFixed(2)}×`}
                  hoverIndex={hoverIdx}
                  onHoverIndex={setHoverIdx}
                  pinnedIndex={pinnedIdx}
                  onPinIndex={setPinnedIdx}
                  rightSlot={
                    <button
                      type="button"
                      class={`ghost-btn ${logScale ? "is-active" : ""}`}
                      aria-pressed={logScale}
                      onClick={onToggleLogScale}
                      title="Toggle log scale (L)"
                    >
                      Log scale
                    </button>
                  }
                />
              </div>

              <div class="panel-card chart-card-pad">
                <CanvasChart
                  title="Drawdown from peak"
                  dates={result.dates}
                  series={[
                    {
                      id: "dd",
                      label: "Strategy",
                      values: result.drawdown,
                      color: colors.neg,
                      fillColor: colors.negFill,
                      kind: "area",
                      lineWidth: 1.4,
                      formatValue: (v) => fmtPct(v, 1),
                    },
                    {
                      id: "bdd",
                      label: meta.target,
                      values: result.bench_drawdown,
                      color: colors.bench,
                      dashed: true,
                      lineWidth: 1.1,
                      formatValue: (v) => fmtPct(v, 1),
                    },
                  ]}
                  palette={palette}
                  height={130}
                  splitDate={result.split_date}
                  zeroLine
                  yFormat={(v) => fmtPct(v, 0)}
                  hoverIndex={hoverIdx}
                  onHoverIndex={setHoverIdx}
                  pinnedIndex={pinnedIdx}
                  onPinIndex={setPinnedIdx}
                />
              </div>

              <div class="panel-card chart-card-pad">
                <CanvasChart
                  title="Daily position & exposure"
                  dates={result.dates}
                  series={[
                    {
                      id: "pos",
                      label: "Position",
                      values: result.position,
                      color: colors.pos,
                      kind: "bars",
                      formatValue: (v) => fmtPct(v, 0, true),
                    },
                  ]}
                  palette={palette}
                  height={110}
                  splitDate={result.split_date}
                  zeroLine
                  yDomain={mode === "long_short" ? [-1.05, 1.05] : [-0.05, 1.05]}
                  yFormat={(v) => fmtPct(v, 0)}
                  hoverIndex={hoverIdx}
                  onHoverIndex={setHoverIdx}
                  pinnedIndex={pinnedIdx}
                  onPinIndex={setPinnedIdx}
                />
              </div>

              <div class="panel-card chart-card-pad">
                <CanvasChart
                  title="Rolling 3-month Sharpe"
                  dates={result.dates}
                  series={[
                    {
                      id: "rsh",
                      label: "63d Sharpe",
                      values: result.rolling_sharpe,
                      color: colors.accent,
                      lineWidth: 1.5,
                      formatValue: (v) => fmtNum(v, 2),
                    },
                  ]}
                  palette={palette}
                  height={125}
                  splitDate={result.split_date}
                  zeroLine
                  yFormat={(v) => fmtNum(v, 1)}
                  hoverIndex={hoverIdx}
                  onHoverIndex={setHoverIdx}
                  pinnedIndex={pinnedIdx}
                  onPinIndex={setPinnedIdx}
                />
              </div>
            </>
          ) : (
            <div class="panel-card panel-loading">Running backtest…</div>
          )}
        </div>

        {/* Right column: Full stats ledger + weights */}
        <div class="bt-side-column">
          {stats && (
            <section class="panel-card">
              <div class="panel-header">
                <h2 class="panel-title">Performance ledger</h2>
              </div>
              <div class="ledger-list">
                <div class="ledger-row">
                  <MetricLabel metricKey="cagr" />
                  <span class={`mono ${valueClass(stats.cagr)}`}>{fmtPct(stats.cagr, 2, true)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="vol" />
                  <span class="mono">{fmtPct(stats.vol, 2)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="sortino" />
                  <span class={`mono ${valueClass(stats.sortino)}`}>{fmtNum(stats.sortino)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="calmar" />
                  <span class={`mono ${valueClass(stats.calmar)}`}>{fmtNum(stats.calmar)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="hit_rate" />
                  <span class="mono">{fmtPct(stats.hit_rate, 1)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="alpha" />
                  <span class={`mono ${valueClass(stats.alpha)}`}>{fmtPct(stats.alpha, 2, true)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="beta" />
                  <span class="mono">{fmtNum(stats.beta)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="info_ratio" />
                  <span class={`mono ${valueClass(stats.info_ratio)}`}>{fmtNum(stats.info_ratio)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="turnover" />
                  <span class="mono">{fmtNum(stats.turnover, 1)}×/yr</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="exposure" />
                  <span class="mono">{fmtPct(stats.exposure, 1)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel label="Rebalance trades" tooltip="Total number of meaningful position changes over the backtest." />
                  <span class="mono">{fmtInt(stats.trades)}</span>
                </div>
                <div class="ledger-row">
                  <MetricLabel metricKey="deflated_sharpe" />
                  <span class="mono">{fmtPct(stats.deflated_sharpe, 1)}</span>
                </div>
              </div>
            </section>
          )}

          <section class="panel-card">
            <div class="panel-header">
              <div>
                <h2 class="panel-title">Composite weights</h2>
                <p class="panel-desc">
                  {weighting === "pack"
                    ? "Adjust weights or toggle signals; backtest updates automatically."
                    : `Weights are set automatically by ${weighting.toUpperCase()} walk-forward learning.`}
                </p>
              </div>
            </div>
            <div class="weights-editor-list">
              {activeMetaSignals.map((sig) => (
                <div class="weight-row" key={sig.id}>
                  <label class="weight-check-label">
                    <input
                      type="checkbox"
                      class="row-checkbox"
                      checked={selectedIds.has(sig.id)}
                      disabled={weighting !== "pack"}
                      onChange={() => onToggleSignal(sig.id)}
                    />
                    <button
                      type="button"
                      class="link-btn weight-sig-name"
                      onClick={() => onInspectSignal(sig.id)}
                    >
                      {sig.name}
                    </button>
                  </label>
                  <input
                    type="number"
                    class="weight-input mono"
                    step="0.1"
                    min="-5"
                    max="5"
                    disabled={weighting !== "pack"}
                    value={weights[sig.id] ?? sig.weight}
                    aria-label={`Weight for ${sig.name}`}
                    onInput={(e) => {
                      const v = parseFloat((e.target as HTMLInputElement).value);
                      if (Number.isFinite(v)) onWeightChange(sig.id, v);
                    }}
                  />
                </div>
              ))}
            </div>
          </section>
        </div>
      </div>

      {/* Monthly returns heatmap */}
      {result && monthlyGrid.years.length > 0 && (
        <section class="panel-card">
          <div class="panel-header">
            <div>
              <h2 class="panel-title">Monthly returns</h2>
              <p class="panel-desc">Calendar breakdown of strategy returns, excess over benchmark, or benchmark alone.</p>
            </div>
            <div class="seg-group" role="group" aria-label="Monthly returns view">
              {(["strategy", "excess", "bench"] as const).map((v) => (
                <button
                  key={v}
                  type="button"
                  class={`seg-btn ${monthlyView === v ? "is-active" : ""}`}
                  aria-pressed={monthlyView === v}
                  onClick={() => setMonthlyView(v)}
                >
                  {v === "strategy" ? "Strategy" : v === "excess" ? "Excess" : meta.target}
                </button>
              ))}
            </div>
          </div>

          <div class="table-scroll">
            <table class="data-table monthly-table">
              <thead>
                <tr>
                  <th>Year</th>
                  {MONTHS.map((m) => (
                    <th key={m} class="num">{m}</th>
                  ))}
                  <th class="num">Total</th>
                </tr>
              </thead>
              <tbody>
                {monthlyGrid.years.map((yr) => {
                  const ytdVal = monthlyGrid.ytd.get(yr) ?? null;
                  return (
                    <tr key={yr}>
                      <td class="mono"><strong>{yr}</strong></td>
                      {MONTHS.map((_, idx) => {
                        const mo = String(idx + 1).padStart(2, "0");
                        const val = monthlyGrid.cells.get(`${yr}-${mo}`) ?? null;
                        const style = heatCellStyle(val, monthlyGrid.maxAbs, palette);
                        return (
                          <td key={mo} class="num mono heat-cell" style={style}>
                            {val !== null ? fmtPct(val, 1, true) : "—"}
                          </td>
                        );
                      })}
                      <td class={`num mono ${valueClass(ytdVal)}`}>
                        <strong>{ytdVal !== null ? fmtPct(ytdVal, 1, true) : "—"}</strong>
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        </section>
      )}
    </div>
  );
}
