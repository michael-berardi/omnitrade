import { useMemo, useState } from "preact/hooks";
import type { TradeRow, TradesResponse } from "../types";
import { fmtAumLabel, fmtBps, fmtFamilyName, fmtInt, fmtNum, fmtPct, fmtUsd, valueClass } from "../format";
import { MetricLabel } from "./Tooltip";

export const AUM_PRESETS = [1e5, 1e6, 1e7, 1e8, 1e9];

export interface TradesViewProps {
  trades: TradesResponse | null;
  loading: boolean;
  selectedAum: number;
  onSelectAum: (aum: number) => void;
  activeFamily: string | null;
  onInspectSignal: (id: string) => void;
}

type TradeSortKey =
  | "score"
  | "confidence"
  | "edge_bps"
  | "edge_t"
  | "optimal_usd"
  | "capacity_usd"
  | "profit_at_optimal_usd"
  | "profit_aum";

export function TradesView({
  trades,
  loading,
  selectedAum,
  onSelectAum,
  activeFamily,
  onInspectSignal,
}: TradesViewProps) {
  const [sortKey, setSortKey] = useState<TradeSortKey>("score");
  const [sortDir, setSortDir] = useState<"asc" | "desc">("desc");
  const [dirFilter, setDirFilter] = useState<"all" | "long" | "short" | "flat">("all");

  const getAumProfit = (row: TradeRow): number =>
    row.profit_by_aum.find((p) => p.aum === selectedAum)?.exp_profit_usd ?? 0;

  const getAumSize = (row: TradeRow): number =>
    row.profit_by_aum.find((p) => p.aum === selectedAum)?.size_usd ?? 0;

  const compositeRow = useMemo(
    () => trades?.rows.find((r) => r.id === "composite") ?? null,
    [trades]
  );

  const visibleRows = useMemo(() => {
    if (!trades) return [];
    const list = trades.rows.filter((r) => {
      if (r.id === "composite") return false;
      if (activeFamily && r.family !== activeFamily) return false;
      if (dirFilter !== "all" && r.direction !== dirFilter) return false;
      return true;
    });
    const mult = sortDir === "asc" ? 1 : -1;
    return [...list].sort((a, b) => {
      const av = sortKey === "profit_aum" ? getAumProfit(a) : a[sortKey];
      const bv = sortKey === "profit_aum" ? getAumProfit(b) : b[sortKey];
      return ((Number(av) || 0) - (Number(bv) || 0)) * mult;
    });
  }, [trades, activeFamily, dirFilter, sortKey, sortDir, selectedAum]);

  const toggleSort = (key: TradeSortKey) => {
    if (sortKey === key) setSortDir((d) => (d === "desc" ? "asc" : "desc"));
    else {
      setSortKey(key);
      setSortDir("desc");
    }
  };

  const renderConfidenceCell = (row: TradeRow) => {
    const lo = Math.max(0, Math.min(100, row.confidence_lo * 100));
    const hi = Math.max(lo + 2, Math.min(100, row.confidence_hi * 100));
    const pt = Math.max(0, Math.min(100, row.confidence * 100));
    return (
      <div class="conf-cell">
        <div class="conf-top mono">
          <strong>{fmtPct(row.confidence, 0)}</strong>
          <span class="conf-range">
            {fmtPct(row.confidence_lo, 0)}–{fmtPct(row.confidence_hi, 0)}
          </span>
        </div>
        <div class="ci-mini-track" aria-hidden="true">
          <div class="ci-mini-mid" />
          <div class="ci-mini-bar" style={{ left: `${lo}%`, width: `${hi - lo}%` }} />
          <div class="ci-mini-dot" style={{ left: `${pt}%` }} />
        </div>
      </div>
    );
  };

  return (
    <div class="view-stack">
      <div class="view-header-bar">
        <div>
          <h1 class="view-title">Trade book</h1>
          <p class="view-subtitle">
            Today's ranked calls on <strong class="mono">{trades?.target ?? "SPY"}</strong> as of{" "}
            <span class="mono">{trades?.asof ?? "—"}</span> · Click any row to open its capacity curve and track record.
          </p>
        </div>

        <div class="aum-selector-box" role="group" aria-label="Portfolio size selector">
          <span class="control-label">Your portfolio size</span>
          <div class="seg-group">
            {AUM_PRESETS.map((aum) => (
              <button
                key={aum}
                type="button"
                class={`seg-btn mono ${selectedAum === aum ? "is-active" : ""}`}
                aria-pressed={selectedAum === aum}
                onClick={() => onSelectAum(aum)}
              >
                {fmtAumLabel(aum)}
              </button>
            ))}
          </div>
        </div>
      </div>

      {/* Composite summary highlight card */}
      {compositeRow && (
        <button
          type="button"
          class="composite-banner"
          onClick={() => onInspectSignal("composite")}
        >
          <div class="cb-left">
            <span class="cb-tag">Composite portfolio</span>
            <span class={`dir-badge dir-${compositeRow.direction}`}>
              {compositeRow.direction.toUpperCase()} {trades?.target ?? "SPY"}
            </span>
          </div>
          <div class="cb-stats mono">
            <div class="cb-stat">
              <span class="cb-label">Confidence</span>
              <strong>{fmtPct(compositeRow.confidence, 1)}</strong>
            </div>
            <div class="cb-stat">
              <span class="cb-label">Edge</span>
              <strong class={valueClass(compositeRow.edge_bps)}>
                {fmtBps(compositeRow.edge_bps)}
              </strong>
            </div>
            <div class="cb-stat">
              <span class="cb-label">Best size</span>
              <strong>{fmtUsd(compositeRow.optimal_usd)}</strong>
            </div>
            <div class="cb-stat">
              <span class="cb-label">Max size</span>
              <strong>{fmtUsd(compositeRow.capacity_usd)}</strong>
            </div>
            <div class="cb-stat">
              <span class="cb-label">At {fmtAumLabel(selectedAum)}</span>
              <strong class={valueClass(getAumProfit(compositeRow))}>
                {fmtUsd(getAumProfit(compositeRow), true)}
              </strong>
            </div>
          </div>
        </button>
      )}

      {/* Filter bar */}
      <div class="panel-card">
        <div class="table-toolbar">
          <div class="seg-group" role="group" aria-label="Filter by direction">
            {(["all", "long", "short", "flat"] as const).map((d) => (
              <button
                key={d}
                type="button"
                class={`seg-btn ${dirFilter === d ? "is-active" : ""}`}
                aria-pressed={dirFilter === d}
                onClick={() => setDirFilter(d)}
              >
                {d === "all" ? "All directions" : d[0].toUpperCase() + d.slice(1)}
              </button>
            ))}
          </div>

          <div class="table-meta-info mono">
            {loading ? "Updating…" : `${visibleRows.length} signals`}
            {trades && (
              <>
                {" · "}
                <span>20d liquidity {fmtUsd(trades.adv_usd)}</span>
                {" · "}
                <span>Daily swing {fmtPct(trades.daily_vol, 2)}</span>
              </>
            )}
          </div>
        </div>

        <div class="table-scroll">
          <table class="data-table">
            <thead>
              <tr>
                <th>Signal</th>
                <th>
                  <MetricLabel metricKey="direction" />
                </th>
                <th class="sortable" onClick={() => toggleSort("confidence")}>
                  <MetricLabel metricKey="confidence" />
                  {sortKey === "confidence" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("edge_bps")}>
                  <MetricLabel metricKey="edge_bps" align="right" />
                  {sortKey === "edge_bps" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("edge_t")}>
                  <MetricLabel metricKey="evidence_t" align="right" />
                  {sortKey === "edge_t" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("optimal_usd")}>
                  <MetricLabel metricKey="optimal_usd" align="right" />
                  {sortKey === "optimal_usd" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("capacity_usd")}>
                  <MetricLabel metricKey="capacity_usd" label="Max size before edge is gone" short="" align="right" />
                  {sortKey === "capacity_usd" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("profit_at_optimal_usd")}>
                  <MetricLabel metricKey="profit_optimal" label="Expected profit per trade" short="" align="right" />
                  {sortKey === "profit_at_optimal_usd" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("profit_aum")}>
                  <MetricLabel
                    metricKey="profit_aum"
                    label={`Profit at ${fmtAumLabel(selectedAum)}`}
                    short=""
                    align="right"
                  />
                  {sortKey === "profit_aum" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
              </tr>
            </thead>
            <tbody>
              {visibleRows.length === 0 ? (
                <tr>
                  <td colSpan={9} class="empty-cell">
                    No trades match the current filters.
                  </td>
                </tr>
              ) : (
                visibleRows.map((row) => {
                  const aumProfit = getAumProfit(row);
                  const aumSize = getAumSize(row);
                  return (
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
                          <span class="sig-name">{row.name}</span>
                          <span class="sig-sub">
                            {fmtFamilyName(row.family)} · <span class="mono">{row.id}</span>
                          </span>
                        </div>
                      </td>
                      <td>
                        <span class={`dir-pill dir-${row.direction}`}>
                          {row.direction}
                        </span>
                      </td>
                      <td>{renderConfidenceCell(row)}</td>
                      <td class={`num mono ${valueClass(row.edge_bps)}`}>
                        {fmtBps(row.edge_bps)}
                      </td>
                      <td class="num mono">
                        <span class={valueClass(row.edge_t)}>{fmtNum(row.edge_t, 2, true)}</span>
                        <div class="cell-sub">{fmtInt(row.trades_n)} trades</div>
                      </td>
                      <td class="num mono">{fmtUsd(row.optimal_usd)}</td>
                      <td class="num mono">{fmtUsd(row.capacity_usd)}</td>
                      <td class={`num mono ${valueClass(row.profit_at_optimal_usd)}`}>
                        {fmtUsd(row.profit_at_optimal_usd, true)}
                      </td>
                      <td class="num mono">
                        <span class={valueClass(aumProfit)}>{fmtUsd(aumProfit, true)}</span>
                        <div class="cell-sub">size {fmtUsd(aumSize)}</div>
                      </td>
                    </tr>
                  );
                })
              )}
            </tbody>
          </table>
        </div>
      </div>
    </div>
  );
}
