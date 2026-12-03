import { useMemo, useState } from "preact/hooks";
import type { MetaResponse, SignalStats } from "../types";
import { fmtFamilyName, fmtNum, fmtPct, valueClass } from "../format";
import { MetricLabel } from "./Tooltip";

type SortKey =
  | "name"
  | "family"
  | "ic"
  | "ic_t"
  | "oos_sharpe"
  | "is_sharpe"
  | "sharpe"
  | "hit_rate"
  | "maxdd"
  | "corr_bench";

export interface SignalsViewProps {
  meta: MetaResponse;
  rows: SignalStats[];
  loading: boolean;
  activeFamily: string | null;
  selectedIds: Set<string>;
  weights: Record<string, number>;
  onToggleSignal: (id: string) => void;
  onWeightChange: (id: string, weight: number) => void;
  onSelectPreset: (ids: string[]) => void;
  onOpenBacktest: () => void;
  onInspectSignal: (id: string) => void;
}

export function SignalsView({
  meta,
  rows,
  loading,
  activeFamily,
  selectedIds,
  weights,
  onToggleSignal,
  onWeightChange,
  onSelectPreset,
  onOpenBacktest,
  onInspectSignal,
}: SignalsViewProps) {
  const [query, setQuery] = useState("");
  const [sortKey, setSortKey] = useState<SortKey>("oos_sharpe");
  const [sortDir, setSortDir] = useState<"asc" | "desc">("desc");

  const filteredRows = useMemo(() => {
    const q = query.trim().toLowerCase();
    const list = rows.filter((r) => {
      if (activeFamily && r.family !== activeFamily) return false;
      if (
        q &&
        !r.name.toLowerCase().includes(q) &&
        !r.id.toLowerCase().includes(q) &&
        !r.family.toLowerCase().includes(q)
      ) {
        return false;
      }
      return true;
    });
    const mult = sortDir === "asc" ? 1 : -1;
    return [...list].sort((a, b) => {
      const av = a[sortKey];
      const bv = b[sortKey];
      if (typeof av === "string" && typeof bv === "string") {
        return av.localeCompare(bv) * mult;
      }
      return ((Number(av) || 0) - (Number(bv) || 0)) * mult;
    });
  }, [rows, activeFamily, query, sortKey, sortDir]);

  const toggleSort = (key: SortKey) => {
    if (sortKey === key) setSortDir((d) => (d === "desc" ? "asc" : "desc"));
    else {
      setSortKey(key);
      setSortDir("desc");
    }
  };

  return (
    <div class="view-stack">
      <div class="view-header-bar">
        <div>
          <h1 class="view-title">Signals</h1>
          <p class="view-subtitle">
            Standalone historical quality of each signal on <strong class="mono">{meta.target}</strong>. Click any row to inspect its chart, confidence, and capacity curve.
          </p>
        </div>
        <div class="header-actions">
          <span class="mono muted-id">
            {selectedIds.size} of {meta.signals.length} in composite
          </span>
          <button type="button" class="primary-btn" onClick={onOpenBacktest}>
            Backtest composite →
          </button>
        </div>
      </div>

      <div class="panel-card">
        <div class="table-toolbar">
          <div class="search-and-presets">
            <input
              type="search"
              class="search-input"
              placeholder="Filter signals by name or id…"
              value={query}
              onInput={(e) => setQuery((e.target as HTMLInputElement).value)}
              aria-label="Filter signals"
            />
            <div class="preset-group" role="group" aria-label="Composite selection presets">
              <button
                type="button"
                class="ghost-btn"
                onClick={() => onSelectPreset(filteredRows.map((r) => r.id))}
              >
                Select all
              </button>
              <button
                type="button"
                class="ghost-btn"
                onClick={() =>
                  onSelectPreset(
                    [...filteredRows]
                      .sort((a, b) => b.oos_sharpe - a.oos_sharpe)
                      .slice(0, 5)
                      .map((r) => r.id)
                  )
                }
              >
                Top 5 OOS
              </button>
              <button
                type="button"
                class="ghost-btn"
                onClick={() =>
                  onSelectPreset(
                    filteredRows.filter((r) => r.oos_sharpe > 0).map((r) => r.id)
                  )
                }
              >
                Positive OOS
              </button>
              <button type="button" class="ghost-btn" onClick={() => onSelectPreset([])}>
                Clear
              </button>
            </div>
          </div>
          <div class="table-meta-info mono">
            {loading ? "Scanning…" : `${filteredRows.length} signals`}
          </div>
        </div>

        <div class="table-scroll">
          <table class="data-table">
            <thead>
              <tr>
                <th class="col-check">Use</th>
                <th class="sortable" onClick={() => toggleSort("name")}>
                  Signal{sortKey === "name" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="sortable" onClick={() => toggleSort("family")}>
                  Family{sortKey === "family" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("oos_sharpe")}>
                  <MetricLabel metricKey="oos_sharpe" align="right" />
                  {sortKey === "oos_sharpe" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("is_sharpe")}>
                  <MetricLabel metricKey="is_sharpe" align="right" />
                  {sortKey === "is_sharpe" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("ic")}>
                  <MetricLabel metricKey="ic" align="right" />
                  {sortKey === "ic" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("ic_t")}>
                  <MetricLabel metricKey="evidence_t" align="right" />
                  {sortKey === "ic_t" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("hit_rate")}>
                  <MetricLabel metricKey="hit_rate" align="right" />
                  {sortKey === "hit_rate" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("maxdd")}>
                  <MetricLabel metricKey="maxdd" align="right" />
                  {sortKey === "maxdd" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num sortable" onClick={() => toggleSort("corr_bench")}>
                  <MetricLabel metricKey="corr_bench" align="right" />
                  {sortKey === "corr_bench" ? (sortDir === "desc" ? " ↓" : " ↑") : ""}
                </th>
                <th class="num">Weight</th>
              </tr>
            </thead>
            <tbody>
              {filteredRows.length === 0 ? (
                <tr>
                  <td colSpan={11} class="empty-cell">
                    No signals match the current filter.
                  </td>
                </tr>
              ) : (
                filteredRows.map((row) => {
                  const checked = selectedIds.has(row.id);
                  const w = weights[row.id] ?? 1.0;
                  return (
                    <tr
                      key={row.id}
                      class="clickable-row"
                      tabIndex={0}
                      onClick={() => onInspectSignal(row.id)}
                      onKeyDown={(e) => {
                        if (e.key === "Enter") {
                          e.preventDefault();
                          onInspectSignal(row.id);
                        } else if (e.key === " ") {
                          e.preventDefault();
                          onToggleSignal(row.id);
                        }
                      }}
                    >
                      <td class="col-check" onClick={(e) => e.stopPropagation()}>
                        <input
                          type="checkbox"
                          class="row-checkbox"
                          checked={checked}
                          aria-label={`Include ${row.name} in composite`}
                          onChange={() => onToggleSignal(row.id)}
                        />
                      </td>
                      <td>
                        <div class="sig-cell">
                          <span class="sig-name">{row.name}</span>
                          <span class="sig-sub mono">{row.id}</span>
                        </div>
                      </td>
                      <td>
                        <span class="family-pill-sm">{fmtFamilyName(row.family)}</span>
                      </td>
                      <td class={`num mono ${valueClass(row.oos_sharpe)}`}>
                        {fmtNum(row.oos_sharpe)}
                      </td>
                      <td class={`num mono ${valueClass(row.is_sharpe)}`}>
                        {fmtNum(row.is_sharpe)}
                      </td>
                      <td class={`num mono ${valueClass(row.ic)}`}>
                        {fmtNum(row.ic, 3, true)}
                      </td>
                      <td class={`num mono ${valueClass(row.ic_t)}`}>
                        {fmtNum(row.ic_t, 2, true)}
                      </td>
                      <td class="num mono">{fmtPct(row.hit_rate, 1)}</td>
                      <td class="num mono val-neg">{fmtPct(row.maxdd, 1)}</td>
                      <td class="num mono">{fmtNum(row.corr_bench, 2, true)}</td>
                      <td class="num" onClick={(e) => e.stopPropagation()}>
                        <input
                          type="number"
                          class="weight-input mono"
                          step="0.1"
                          min="-5"
                          max="5"
                          value={w}
                          aria-label={`Weight for ${row.name}`}
                          onInput={(e) => {
                            const val = parseFloat((e.target as HTMLInputElement).value);
                            if (Number.isFinite(val)) onWeightChange(row.id, val);
                          }}
                        />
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
