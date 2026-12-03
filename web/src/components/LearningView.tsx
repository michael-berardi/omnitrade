import { useMemo } from "preact/hooks";
import type { LearnMethod, LearnResponse, MetaResponse, PaletteMode } from "../types";
import { CHART_PALETTES } from "../theme";
import { fmtFamilyName, fmtNum, fmtPct, valueClass } from "../format";
import { CanvasChart } from "./CanvasChart";
import { StackedAreaChart } from "./StackedAreaChart";
import { MetricLabel } from "./Tooltip";

export interface LearningViewProps {
  meta: MetaResponse;
  learnResult: LearnResponse | null;
  loading: boolean;
  method: LearnMethod;
  halflife: number;
  rebalance: number;
  minT: number;
  activeFamily: string | null;
  palette: PaletteMode;
  onMethodChange: (m: LearnMethod) => void;
  onHalflifeChange: (v: number) => void;
  onRebalanceChange: (v: number) => void;
  onMinTChange: (v: number) => void;
  onInspectSignal: (id: string) => void;
}

const METHOD_LABELS: Record<LearnMethod, { label: string; desc: string }> = {
  ewic: {
    label: "Adaptive EW-IC",
    desc: "Weights each signal by recent exponentially weighted skill, pausing any signal whose evidence drops below threshold.",
  },
  ridge: {
    label: "Ridge regression",
    desc: "Fits positive shrunk weights on trailing returns every rebalance window to balance correlated signals.",
  },
  equal: {
    label: "Equal weight",
    desc: "Simple 1/N baseline giving every signal the same weight for comparison.",
  },
};

export function LearningView({
  meta,
  learnResult,
  loading,
  method,
  halflife,
  rebalance,
  minT,
  activeFamily,
  palette,
  onMethodChange,
  onHalflifeChange,
  onRebalanceChange,
  onMinTChange,
  onInspectSignal,
}: LearningViewProps) {
  const colors = CHART_PALETTES[palette];

  const filteredSignals = useMemo(
    () =>
      activeFamily
        ? meta.signals.filter((s) => s.family === activeFamily)
        : meta.signals,
    [meta.signals, activeFamily]
  );

  const healthRows = useMemo(() => {
    if (!learnResult) return [];
    const metaMap = new Map(meta.signals.map((s) => [s.id, s]));
    const latestWeights =
      learnResult.weights_history[learnResult.weights_history.length - 1]?.weights ?? {};
    return learnResult.signal_health
      .map((h) => ({
        ...h,
        meta: metaMap.get(h.id),
        weight: latestWeights[h.id] ?? 0,
      }))
      .filter((r) => !activeFamily || r.meta?.family === activeFamily)
      .sort((a, b) => b.weight - a.weight || b.ic_t - a.ic_t);
  }, [learnResult, meta.signals, activeFamily]);

  const activeCount = healthRows.filter((h) => h.state === "active").length;
  const demotedCount = healthRows.filter((h) => h.state === "demoted").length;

  return (
    <div class="view-stack">
      <div class="view-header-bar">
        <div>
          <h1 class="view-title">Walk-forward learning</h1>
          <p class="view-subtitle">
            {METHOD_LABELS[method].desc} Every weight is fitted strictly on past data before it is used.
          </p>
        </div>
        {loading && <span class="loading-pill">Recomputing…</span>}
      </div>

      {/* Controls bar */}
      <div class="panel-card controls-panel">
        <div class="control-group" role="group" aria-label="Learning method">
          <span class="control-label">Method</span>
          <div class="seg-group">
            {(["ewic", "ridge", "equal"] as LearnMethod[]).map((m) => (
              <button
                key={m}
                type="button"
                class={`seg-btn ${method === m ? "is-active" : ""}`}
                aria-pressed={method === m}
                onClick={() => onMethodChange(m)}
              >
                {METHOD_LABELS[m].label}
              </button>
            ))}
          </div>
        </div>

        <div class="control-group">
          <label class="control-label" for="learn-halflife">
            Memory half-life (days)
          </label>
          <input
            id="learn-halflife"
            type="number"
            class="num-input mono"
            min={21}
            max={504}
            step={21}
            value={halflife}
            onInput={(e) => {
              const v = parseInt((e.target as HTMLInputElement).value, 10);
              if (Number.isFinite(v) && v >= 10) onHalflifeChange(v);
            }}
          />
        </div>

        <div class="control-group">
          <label class="control-label" for="learn-rebal">
            Rebalance every (days)
          </label>
          <input
            id="learn-rebal"
            type="number"
            class="num-input mono"
            min={5}
            max={126}
            step={1}
            value={rebalance}
            onInput={(e) => {
              const v = parseInt((e.target as HTMLInputElement).value, 10);
              if (Number.isFinite(v) && v >= 5) onRebalanceChange(v);
            }}
          />
        </div>

        <div class="control-group">
          <label class="control-label" for="learn-mint">
            Min evidence (t)
          </label>
          <input
            id="learn-mint"
            type="number"
            class="num-input mono"
            min={0}
            max={4}
            step={0.25}
            value={minT}
            onInput={(e) => {
              const v = parseFloat((e.target as HTMLInputElement).value);
              if (Number.isFinite(v) && v >= 0) onMinTChange(v);
            }}
          />
        </div>
      </div>

      {/* KPI summary strip */}
      {learnResult && (
        <div class="kpi-grid">
          <div class="kpi-card">
            <MetricLabel metricKey="sharpe" />
            <div class={`kpi-val mono ${valueClass(learnResult.stats.sharpe)}`}>
              {fmtNum(learnResult.stats.sharpe)}
            </div>
            <div class="kpi-sub mono">
              Benchmark {fmtNum(learnResult.stats.bench_sharpe)}
            </div>
          </div>
          <div class="kpi-card">
            <MetricLabel metricKey="oos_sharpe" />
            <div class={`kpi-val mono ${valueClass(learnResult.stats.oos_sharpe)}`}>
              {fmtNum(learnResult.stats.oos_sharpe)}
            </div>
            <div class="kpi-sub mono">In-sample {fmtNum(learnResult.stats.is_sharpe)}</div>
          </div>
          <div class="kpi-card">
            <MetricLabel metricKey="cagr" />
            <div class={`kpi-val mono ${valueClass(learnResult.stats.cagr)}`}>
              {fmtPct(learnResult.stats.cagr, 1, true)}
            </div>
            <div class="kpi-sub mono">
              Worst drop {fmtPct(learnResult.stats.maxdd, 1)}
            </div>
          </div>
          <div class="kpi-card">
            <MetricLabel metricKey="signal_health" />
            <div class="kpi-val mono">
              <span class="val-pos">{activeCount}</span>
              <span class="muted-id"> / {healthRows.length}</span>
            </div>
            <div class="kpi-sub mono">{demotedCount} paused below min t</div>
          </div>
        </div>
      )}

      {/* Weights-over-time stacked area chart */}
      {learnResult ? (
        <div class="panel-card chart-card-pad">
          <StackedAreaChart
            title="Portfolio weights over time"
            history={learnResult.weights_history}
            signals={filteredSignals}
            palette={palette}
            height={250}
          />
        </div>
      ) : (
        <div class="panel-card panel-loading">Running walk-forward learning…</div>
      )}

      {/* Learned equity vs benchmark */}
      {learnResult && (
        <div class="panel-card chart-card-pad">
          <CanvasChart
            title={`Walk-forward equity (${METHOD_LABELS[method].label}) vs ${meta.target}`}
            subtitle="Click any point to inspect date"
            dates={learnResult.dates}
            series={[
              {
                id: "eq",
                label: METHOD_LABELS[method].label,
                values: learnResult.equity,
                color: colors.accent,
                lineWidth: 2,
                formatValue: (v) => `${v.toFixed(2)}×`,
              },
              {
                id: "bench",
                label: meta.target,
                values: learnResult.bench,
                color: colors.bench,
                dashed: true,
                lineWidth: 1.3,
                formatValue: (v) => `${v.toFixed(2)}×`,
              },
            ]}
            palette={palette}
            height={210}
            splitDate={learnResult.split_date}
            yFormat={(v) => `${v.toFixed(2)}×`}
          />
        </div>
      )}

      {/* Signal health list */}
      <section class="panel-card" aria-label="Signal health list">
        <div class="panel-header">
          <div>
            <h2 class="panel-title">Signal health</h2>
            <p class="panel-desc">
              Signals automatically pause (demote) when trailing evidence falls below t = {minT.toFixed(2)}, and return when skill recovers.
            </p>
          </div>
        </div>
        <div class="table-scroll">
          <table class="data-table">
            <thead>
              <tr>
                <th>Signal</th>
                <th>Family</th>
                <th>
                  <MetricLabel metricKey="signal_health" label="Status" />
                </th>
                <th class="num">Current weight</th>
                <th class="num">
                  <MetricLabel metricKey="ic" label="Trailing skill" align="right" />
                </th>
                <th class="num">
                  <MetricLabel metricKey="evidence_t" align="right" />
                </th>
                <th class="num">Last status change</th>
              </tr>
            </thead>
            <tbody>
              {healthRows.map((row) => (
                <tr
                  key={row.id}
                  class="clickable-row"
                  tabIndex={0}
                  onClick={() => onInspectSignal(row.id)}
                  onKeyDown={(e) => {
                    if (e.key === "Enter" || e.key === " ") {
                      e.preventDefault();
                      onInspectSignal(row.id);
                    }
                  }}
                >
                  <td>
                    <div class="sig-cell">
                      <span class="sig-name">{row.meta?.name ?? row.id}</span>
                      <span class="sig-sub mono">{row.id}</span>
                    </div>
                  </td>
                  <td>
                    <span class="family-pill-sm">
                      {fmtFamilyName(row.meta?.family ?? "")}
                    </span>
                  </td>
                  <td>
                    <span class={`health-pill health-${row.state}`}>
                      {row.state === "active" ? "Active" : "Demoted"}
                    </span>
                  </td>
                  <td class="num mono">{fmtPct(row.weight, 1)}</td>
                  <td class={`num mono ${valueClass(row.ic_trailing)}`}>
                    {fmtNum(row.ic_trailing, 3, true)}
                  </td>
                  <td class={`num mono ${valueClass(row.ic_t)}`}>
                    {fmtNum(row.ic_t, 2, true)}
                  </td>
                  <td class="num mono muted-id">{row.last_change}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </section>
    </div>
  );
}
