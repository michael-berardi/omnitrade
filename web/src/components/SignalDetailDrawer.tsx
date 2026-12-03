import { useEffect, useState } from "preact/hooks";
import type {
  BacktestResult,
  MetaResponse,
  PaletteMode,
  SeriesResponse,
  SignalStats,
  TradeRow,
  TradesResponse,
} from "../types";
import { fetchBacktest, fetchSeries } from "../api";
import { CHART_PALETTES } from "../theme";
import { fmtBps, fmtFamilyName, fmtInt, fmtNum, fmtPct, fmtUsd, valueClass } from "../format";
import { CanvasChart } from "./CanvasChart";
import { CapacityChart } from "./CapacityChart";
import { IconClose } from "./Icons";
import { MetricLabel } from "./Tooltip";

export interface SignalDetailDrawerProps {
  signalId: string | null;
  onClose: () => void;
  meta: MetaResponse;
  scanRows: SignalStats[];
  trades: TradesResponse | null;
  selectedAum: number;
  from: string;
  to: string;
  costBps: number;
  palette: PaletteMode;
}

export function SignalDetailDrawer({
  signalId,
  onClose,
  meta,
  scanRows,
  trades,
  selectedAum,
  from,
  to,
  costBps,
  palette,
}: SignalDetailDrawerProps) {
  const [series, setSeries] = useState<SeriesResponse | null>(null);
  const [standaloneBt, setStandaloneBt] = useState<BacktestResult | null>(null);
  const [loading, setLoading] = useState(false);

  useEffect(() => {
    if (!signalId) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") onClose();
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [signalId, onClose]);

  useEffect(() => {
    if (!signalId) return;
    const ac = new AbortController();
    setLoading(true);
    const isComp = signalId === "composite";
    const seriesPromise = isComp
      ? Promise.resolve<SeriesResponse | null>(null)
      : fetchSeries(signalId, from, to, ac.signal);
    const btSignals = isComp ? [] : [{ id: signalId, weight: 1 }];

    Promise.all([
      seriesPromise,
      fetchBacktest(
        {
          signals: btSignals,
          mode: "long_bias",
          cost_bps: costBps,
          from,
          to,
          train_frac: 0.5,
        },
        ac.signal
      ),
    ])
      .then(([s, bt]) => {
        if (!ac.signal.aborted) {
          setSeries(s);
          setStandaloneBt(bt);
        }
      })
      .catch(() => {
        // Ignore abort
      })
      .finally(() => {
        if (!ac.signal.aborted) setLoading(false);
      });

    return () => ac.abort();
  }, [signalId, from, to, costBps]);

  if (!signalId) return null;

  const sigMeta = meta.signals.find((s) => s.id === signalId);
  const statRow = scanRows.find((r) => r.id === signalId);
  const tradeRow: TradeRow | undefined = trades?.rows.find((r) => r.id === signalId);
  const aumEntry = tradeRow?.profit_by_aum.find((p) => p.aum === selectedAum);
  const colors = CHART_PALETTES[palette];

  const title =
    tradeRow?.name ?? sigMeta?.name ?? (signalId === "composite" ? "Composite portfolio" : signalId);
  const familyLabel =
    signalId === "composite"
      ? "Composite"
      : fmtFamilyName(tradeRow?.family ?? sigMeta?.family ?? "");

  const confPct = (tradeRow?.confidence ?? 0.5) * 100;
  const loPct = (tradeRow?.confidence_lo ?? 0.45) * 100;
  const hiPct = (tradeRow?.confidence_hi ?? 0.55) * 100;

  return (
    <div class="drawer-backdrop" onClick={onClose} role="dialog" aria-modal="true" aria-label={`Signal details for ${title}`}>
      <aside class="detail-drawer" onClick={(e) => e.stopPropagation()}>
        <div class="drawer-header">
          <div class="drawer-title-block">
            <div class="drawer-kicker">
              <span class="family-pill">{familyLabel}</span>
              <span class="mono muted-id">{signalId}</span>
            </div>
            <h2 class="drawer-title">{title}</h2>
          </div>
          <button type="button" class="icon-btn" onClick={onClose} aria-label="Close signal details">
            <IconClose size={18} />
          </button>
        </div>

        <div class="drawer-body">
          {tradeRow && (
            <section class="drawer-section">
              <div class="drawer-call-strip">
                <div class="drawer-call-left">
                  <span class={`dir-badge dir-${tradeRow.direction}`}>
                    {tradeRow.direction.toUpperCase()} {meta.target}
                  </span>
                  <span class="drawer-call-sub">
                    Signal strength <strong class="mono">{fmtNum(tradeRow.signal, 2, true)}σ</strong>
                  </span>
                </div>
                <div class="drawer-call-right mono">
                  <span class={valueClass(tradeRow.edge_bps)}>
                    {fmtBps(tradeRow.edge_bps)}
                  </span>
                  <span class="muted-id"> · best {fmtUsd(tradeRow.optimal_usd)}</span>
                </div>
              </div>

              <div class="ci-panel">
                <div class="ci-header">
                  <MetricLabel metricKey="confidence" />
                  <span class="mono ci-readout">
                    <strong>{fmtPct(tradeRow.confidence, 1)}</strong>{" "}
                    <span class="muted-id">
                      ({fmtPct(tradeRow.confidence_lo, 0)} – {fmtPct(tradeRow.confidence_hi, 0)})
                    </span>
                  </span>
                </div>
                <div class="ci-track-lg" aria-label={`Confidence ${confPct.toFixed(0)} percent, range ${loPct.toFixed(0)} to ${hiPct.toFixed(0)} percent`}>
                  <div class="ci-midline" title="50% coin-flip baseline" />
                  <div
                    class="ci-range-bar"
                    style={{
                      left: `${Math.max(0, Math.min(100, loPct))}%`,
                      width: `${Math.max(2, Math.min(100, hiPct - loPct))}%`,
                    }}
                  />
                  <div
                    class="ci-point-dot"
                    style={{ left: `${Math.max(0, Math.min(100, confPct))}%` }}
                  />
                </div>
                <div class="ci-scale mono">
                  <span>0%</span>
                  <span>50% (coin flip)</span>
                  <span>100%</span>
                </div>
              </div>
            </section>
          )}

          <section class="drawer-section">
            <h3 class="drawer-section-title">Signal vs {meta.target} price</h3>
            {loading && !standaloneBt ? (
              <div class="panel-loading">Loading history…</div>
            ) : standaloneBt ? (
              <CanvasChart
                title={series ? "Signal z-score vs benchmark" : "Composite equity vs benchmark"}
                subtitle="Click any point to inspect date"
                dates={standaloneBt.dates}
                series={
                  series
                    ? [
                        {
                          id: "sig",
                          label: "Signal (z)",
                          values: series.values,
                          color: colors.accent,
                          axis: "left",
                          lineWidth: 1.6,
                          formatValue: (v) => fmtNum(v, 2, true),
                        },
                        {
                          id: "bench",
                          label: `${meta.target} equity`,
                          values: standaloneBt.bench,
                          color: colors.bench,
                          axis: "right",
                          dashed: true,
                          lineWidth: 1.3,
                          formatValue: (v) => `${v.toFixed(2)}×`,
                        },
                      ]
                    : [
                        {
                          id: "eq",
                          label: "Composite",
                          values: standaloneBt.equity,
                          color: colors.accent,
                          lineWidth: 1.8,
                          formatValue: (v) => `${v.toFixed(2)}×`,
                        },
                        {
                          id: "bench",
                          label: meta.target,
                          values: standaloneBt.bench,
                          color: colors.bench,
                          dashed: true,
                          lineWidth: 1.3,
                          formatValue: (v) => `${v.toFixed(2)}×`,
                        },
                      ]
                }
                palette={palette}
                height={185}
                splitDate={standaloneBt.split_date}
                zeroLine={Boolean(series)}
                yFormat={(v) => `${v.toFixed(2)}×`}
                leftYFormat={(v) => fmtNum(v, 1)}
              />
            ) : null}
          </section>

          {tradeRow && trades && (
            <section class="drawer-section">
              <h3 class="drawer-section-title">Capacity curve</h3>
              <CapacityChart
                edgeBps={tradeRow.edge_bps}
                advUsd={trades.adv_usd}
                dailyVol={trades.daily_vol}
                optimalUsd={tradeRow.optimal_usd}
                capacityUsd={tradeRow.capacity_usd}
                userSizeUsd={aumEntry?.size_usd ?? 0}
                palette={palette}
                height={175}
              />
              <div class="capacity-facts">
                <div class="fact-chip">
                  <MetricLabel metricKey="optimal_usd" />
                  <strong class="mono">{fmtUsd(tradeRow.optimal_usd)}</strong>
                </div>
                <div class="fact-chip">
                  <MetricLabel metricKey="capacity_usd" />
                  <strong class="mono">{fmtUsd(tradeRow.capacity_usd)}</strong>
                </div>
                <div class="fact-chip">
                  <MetricLabel metricKey="profit_optimal" />
                  <strong class={`mono ${valueClass(tradeRow.profit_at_optimal_usd)}`}>
                    {fmtUsd(tradeRow.profit_at_optimal_usd, true)}
                  </strong>
                </div>
                <div class="fact-chip">
                  <MetricLabel metricKey="profit_aum" />
                  <strong class={`mono ${valueClass(aumEntry?.exp_profit_usd)}`}>
                    {fmtUsd(aumEntry?.exp_profit_usd ?? 0, true)}
                  </strong>
                </div>
              </div>
            </section>
          )}

          <section class="drawer-section">
            <h3 class="drawer-section-title">Track record</h3>
            <div class="drawer-stats-grid">
              <div class="mini-stat">
                <MetricLabel metricKey="oos_sharpe" />
                <span class={`mini-stat-val mono ${valueClass(statRow?.oos_sharpe ?? standaloneBt?.stats.oos_sharpe)}`}>
                  {fmtNum(statRow?.oos_sharpe ?? standaloneBt?.stats.oos_sharpe)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel metricKey="is_sharpe" />
                <span class={`mini-stat-val mono ${valueClass(statRow?.is_sharpe ?? standaloneBt?.stats.is_sharpe)}`}>
                  {fmtNum(statRow?.is_sharpe ?? standaloneBt?.stats.is_sharpe)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel metricKey="evidence_t" />
                <span class={`mini-stat-val mono ${valueClass(tradeRow?.edge_t ?? statRow?.ic_t)}`}>
                  {fmtNum(tradeRow?.edge_t ?? statRow?.ic_t, 2, true)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel metricKey="ic" />
                <span class={`mini-stat-val mono ${valueClass(statRow?.ic)}`}>
                  {fmtNum(statRow?.ic, 3, true)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel metricKey="hit_rate" />
                <span class="mini-stat-val mono">
                  {fmtPct(statRow?.hit_rate ?? standaloneBt?.stats.hit_rate, 1)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel metricKey="maxdd" />
                <span class="mini-stat-val mono val-neg">
                  {fmtPct(statRow?.maxdd ?? standaloneBt?.stats.maxdd, 1)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel label="Similar past trades" tooltip="Number of historical out-of-sample trades in the same signal strength bucket." />
                <span class="mini-stat-val mono">
                  {fmtInt(tradeRow?.trades_n ?? statRow?.n)}
                </span>
              </div>
              <div class="mini-stat">
                <MetricLabel metricKey="corr_bench" />
                <span class="mini-stat-val mono">
                  {fmtNum(statRow?.corr_bench, 2, true)}
                </span>
              </div>
            </div>
          </section>
        </div>
      </aside>
    </div>
  );
}
