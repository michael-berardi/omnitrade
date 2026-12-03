import type {
  ActiveView,
  BacktestResult,
  FamilySummary,
  PaletteMode,
  SummaryResponse,
  TradeRow,
  TradesResponse,
} from "../types";
import { CHART_PALETTES } from "../theme";
import { fmtAumLabel, fmtBps, fmtFamilyName, fmtNum, fmtPct, fmtUsd, valueClass } from "../format";
import { CanvasChart } from "./CanvasChart";
import { MetricLabel } from "./Tooltip";

export interface TodayViewProps {
  summary: SummaryResponse | null;
  trades: TradesResponse | null;
  btResult: BacktestResult | null;
  families: FamilySummary[];
  activeFamily: string | null;
  selectedAum: number;
  palette: PaletteMode;
  onInspectSignal: (id: string) => void;
  onSelectFamily: (family: string | null) => void;
  onNavigate: (view: ActiveView) => void;
}

export function TodayView({
  summary,
  trades,
  btResult,
  families,
  activeFamily,
  selectedAum,
  palette,
  onInspectSignal,
  onSelectFamily,
  onNavigate,
}: TodayViewProps) {
  const colors = CHART_PALETTES[palette];
  const comp = summary?.composite;
  const target = summary?.target ?? trades?.target ?? "SPY";
  const dir = comp?.direction ?? "long";
  const dirLabel = dir === "long" ? "LONG" : dir === "short" ? "SHORT" : "FLAT";
  const confPct = Math.round((comp?.confidence ?? 0.62) * 100);
  const edgeBps = comp?.expected_edge_bps ?? 0;
  const optUsd = comp?.optimal_usd ?? 0;

  const allSignalTrades: TradeRow[] = (trades?.rows ?? summary?.top_trades ?? []).filter(
    (r) => r.id !== "composite" && (!activeFamily || r.family === activeFamily)
  );
  const topFive = allSignalTrades.slice(0, 5);

  const compTradeRow = trades?.rows.find((r) => r.id === "composite");
  const compAumEntry = compTradeRow?.profit_by_aum.find((p) => p.aum === selectedAum);

  return (
    <div class="view-stack">
      {/* Level 0 Hero Answer */}
      <section class="hero-card" aria-label="Today's model call">
        <div class="hero-top-row">
          <span class={`dir-badge dir-${dir}`}>
            {dirLabel} {target}
          </span>
          <span class="hero-date mono">As of {summary?.asof ?? trades?.asof ?? "—"}</span>
          {activeFamily && (
            <span class="hero-filter-tag">
              Filtered: {fmtFamilyName(activeFamily)}
            </span>
          )}
        </div>

        <h1 class="hero-headline">
          Model leans{" "}
          <span class={`hero-dir-text dir-text-${dir}`}>
            {dirLabel} {target}
          </span>{" "}
          today · <span class="mono">{confPct}%</span> confidence · expected{" "}
          <span class={`mono ${valueClass(edgeBps)}`}>{fmtBps(edgeBps)}</span> · best size{" "}
          <span class="mono">{fmtUsd(optUsd)}</span>
        </h1>

        <p class="hero-sub">
          {compAumEntry
            ? `At your selected portfolio size (${fmtAumLabel(selectedAum)}), the composite sizes to ${fmtUsd(compAumEntry.size_usd)} with an estimated ${fmtUsd(compAumEntry.exp_profit_usd, true)} expected profit per trade.`
            : "Click any signal below to inspect its chart, confidence range, and capacity curve."}
        </p>

        <div class="hero-actions">
          <button type="button" class="primary-btn" onClick={() => onNavigate("trades")}>
            Open full trade book
          </button>
          <button type="button" class="secondary-btn" onClick={() => onInspectSignal("composite")}>
            Inspect composite capacity
          </button>
          <button type="button" class="ghost-btn" onClick={() => onNavigate("backtest")}>
            Review backtest
          </button>
        </div>
      </section>

      {/* Main 2-column grid: Top 5 trades + Equity sparkline & Health */}
      <div class="today-grid">
        <section class="panel-card" aria-label="Top 5 trades today">
          <div class="panel-header">
            <div>
              <h2 class="panel-title">
                Top {topFive.length} trades today
                {activeFamily ? ` · ${fmtFamilyName(activeFamily)}` : ""}
              </h2>
              <p class="panel-desc">
                Ranked by expected profit, directional confidence, and statistical evidence. Click a row to zoom in.
              </p>
            </div>
            <button type="button" class="ghost-btn" onClick={() => onNavigate("trades")}>
              All trades →
            </button>
          </div>

          <div class="top-trades-list">
            {topFive.length === 0 ? (
              <div class="empty-state">No trades match the current family filter.</div>
            ) : (
              topFive.map((row, idx) => {
                const aumRow = row.profit_by_aum.find((p) => p.aum === selectedAum);
                const lo = Math.max(0, Math.min(100, row.confidence_lo * 100));
                const hi = Math.max(lo + 2, Math.min(100, row.confidence_hi * 100));
                const pt = Math.max(0, Math.min(100, row.confidence * 100));
                return (
                  <button
                    key={row.id}
                    type="button"
                    class="trade-row-card"
                    onClick={() => onInspectSignal(row.id)}
                  >
                    <div class="trc-rank mono">#{idx + 1}</div>
                    <div class="trc-main">
                      <div class="trc-name-row">
                        <span class="trc-name">{row.name}</span>
                        <span class="family-pill-sm">{fmtFamilyName(row.family)}</span>
                      </div>
                      <div class="trc-ci-row">
                        <span class={`dir-pill dir-${row.direction}`}>{row.direction}</span>
                        <div class="ci-mini-track" aria-hidden="true">
                          <div class="ci-mini-mid" />
                          <div class="ci-mini-bar" style={{ left: `${lo}%`, width: `${hi - lo}%` }} />
                          <div class="ci-mini-dot" style={{ left: `${pt}%` }} />
                        </div>
                        <span class="mono trc-conf">{fmtPct(row.confidence, 0)}</span>
                      </div>
                    </div>
                    <div class="trc-metrics mono">
                      <div class="trc-metric">
                        <span class="trc-metric-label">Edge</span>
                        <span class={valueClass(row.edge_bps)}>{fmtBps(row.edge_bps)}</span>
                      </div>
                      <div class="trc-metric">
                        <span class="trc-metric-label">Best size</span>
                        <span>{fmtUsd(row.optimal_usd)}</span>
                      </div>
                      <div class="trc-metric">
                        <span class="trc-metric-label">At {fmtAumLabel(selectedAum)}</span>
                        <span class={valueClass(aumRow?.exp_profit_usd)}>
                          {fmtUsd(aumRow?.exp_profit_usd ?? 0, true)}
                        </span>
                      </div>
                    </div>
                  </button>
                );
              })
            )}
          </div>
        </section>

        <div class="today-right-col">
          {/* Equity sparkline */}
          <section class="panel-card" aria-label="Composite equity curve">
            {btResult ? (
              <CanvasChart
                title="Composite equity vs benchmark"
                subtitle="Click any point to inspect"
                dates={btResult.dates}
                series={[
                  {
                    id: "eq",
                    label: "Strategy",
                    values: btResult.equity,
                    color: colors.accent,
                    lineWidth: 2,
                    formatValue: (v) => `${v.toFixed(2)}×`,
                  },
                  {
                    id: "bench",
                    label: target,
                    values: btResult.bench,
                    color: colors.bench,
                    dashed: true,
                    lineWidth: 1.3,
                    formatValue: (v) => `${v.toFixed(2)}×`,
                  },
                ]}
                palette={palette}
                height={185}
                splitDate={btResult.split_date}
                yFormat={(v) => `${v.toFixed(2)}×`}
                compact
              />
            ) : (
              <div class="panel-loading">Loading equity sparkline…</div>
            )}

            {btResult && (
              <div class="sparkline-stats-row">
                <div class="spark-stat">
                  <MetricLabel metricKey="oos_sharpe" />
                  <strong class={`mono ${valueClass(btResult.stats.oos_sharpe)}`}>
                    {fmtNum(btResult.stats.oos_sharpe)}
                  </strong>
                </div>
                <div class="spark-stat">
                  <MetricLabel metricKey="cagr" />
                  <strong class={`mono ${valueClass(btResult.stats.cagr)}`}>
                    {fmtPct(btResult.stats.cagr, 1, true)}
                  </strong>
                </div>
                <div class="spark-stat">
                  <MetricLabel metricKey="maxdd" />
                  <strong class="mono val-neg">{fmtPct(btResult.stats.maxdd, 1)}</strong>
                </div>
              </div>
            )}
          </section>

          {/* Compact health & data status */}
          <div class="mini-cards-row">
            <button type="button" class="status-card" onClick={() => onNavigate("learning")}>
              <div class="status-card-label">
                <MetricLabel metricKey="signal_health" />
              </div>
              <div class="status-card-value mono">
                <span class="val-pos">{summary?.health.active ?? 0} active</span>
                <span class="muted-id"> · </span>
                <span class={(summary?.health.demoted ?? 0) > 0 ? "val-warn" : "muted-id"}>
                  {summary?.health.demoted ?? 0} demoted
                </span>
              </div>
              <div class="status-card-foot">Walk-forward self-learning →</div>
            </button>

            <button type="button" class="status-card" onClick={() => onNavigate("data")}>
              <div class="status-card-label">Data coverage</div>
              <div class="status-card-value mono">
                {(summary?.data.stale_series?.length ?? 0) === 0 ? (
                  <span class="val-pos">All fresh</span>
                ) : (
                  <span class="val-warn">{summary?.data.stale_series?.length ?? 0} series stale</span>
                )}
              </div>
              <div class="status-card-foot mono">
                {summary?.data.first ?? "—"} → {summary?.data.last ?? "—"}
              </div>
            </button>
          </div>
        </div>
      </div>

      {/* Level 1 Signal Families strip */}
      <section class="panel-card" aria-label="Signal families overview">
        <div class="panel-header">
          <div>
            <h2 class="panel-title">Signal families</h2>
            <p class="panel-desc">Click any family to zoom into its signals across all views.</p>
          </div>
          {activeFamily && (
            <button type="button" class="ghost-btn" onClick={() => onSelectFamily(null)}>
              Show all families
            </button>
          )}
        </div>
        <div class="family-cards-grid">
          {families.map((fam) => {
            const selected = activeFamily === fam.family;
            return (
              <button
                key={fam.family}
                type="button"
                class={`family-card ${selected ? "is-selected" : ""}`}
                onClick={() => onSelectFamily(selected ? null : fam.family)}
              >
                <div class="fc-top">
                  <span class="fc-name">{fmtFamilyName(fam.family)}</span>
                  <span class="fc-count mono">{fam.count} signals</span>
                </div>
                <div class="fc-meta">
                  <span class="fc-ic">
                    Avg skill <strong class={`mono ${valueClass(fam.mean_ic)}`}>{fmtNum(fam.mean_ic, 3, true)}</strong>
                  </span>
                  <span class="fc-best mono">Top: {fam.best_signal}</span>
                </div>
              </button>
            );
          })}
        </div>
      </section>
    </div>
  );
}
