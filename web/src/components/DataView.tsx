import type {
  FamilySummary,
  MetaResponse,
  SummaryResponse,
  TradesResponse,
} from "../types";
import { fmtElapsed, fmtFamilyName, fmtInt, fmtNum, fmtPct, fmtUsd, valueClass } from "../format";
import { MetricLabel } from "./Tooltip";

export interface DataViewProps {
  meta: MetaResponse;
  summary: SummaryResponse | null;
  trades: TradesResponse | null;
  families: FamilySummary[];
  isMock: boolean;
  engineVersion: string;
  lastComputeUs: number | null;
  tradingDays: number;
  onSelectFamily: (family: string | null) => void;
  onInspectSignal: (id: string) => void;
}

export function DataView({
  meta,
  summary,
  trades,
  families,
  isMock,
  engineVersion,
  lastComputeUs,
  tradingDays,
  onSelectFamily,
  onInspectSignal,
}: DataViewProps) {
  const staleIds = summary?.data.stale_series ?? [];
  const stale = staleIds.length;

  return (
    <div class="view-stack">
      <div class="view-header-bar">
        <div>
          <h1 class="view-title">Data &amp; system</h1>
          <p class="view-subtitle">
            Market coverage, target liquidity assumptions, and signal pack metadata. Signal formulas stay encrypted and never leave the engine.
          </p>
        </div>
      </div>

      <div class="kpi-grid">
        <div class="kpi-card">
          <div class="kpi-label">Data freshness</div>
          <div class={`kpi-val mono ${stale === 0 ? "val-pos" : "val-warn"}`}>
            {stale === 0 ? "Up to date" : `${stale} stale`}
          </div>
          <div class="kpi-sub mono">
            {summary?.data.first ?? meta.first} → {summary?.data.last ?? meta.last}
          </div>
        </div>

        <div class="kpi-card">
          <MetricLabel metricKey="adv_usd" />
          <div class="kpi-val mono">{fmtUsd(trades?.adv_usd ?? 0)}</div>
          <div class="kpi-sub mono">Target {meta.target}</div>
        </div>

        <div class="kpi-card">
          <MetricLabel metricKey="daily_vol" />
          <div class="kpi-val mono">{fmtPct(trades?.daily_vol ?? 0, 2)}</div>
          <div class="kpi-sub mono">{fmtInt(tradingDays)} trading days</div>
        </div>

        <div class="kpi-card">
          <div class="kpi-label">Engine runtime</div>
          <div class="kpi-val mono">{isMock ? "Mock" : "Live"}</div>
          <div class="kpi-sub mono">
            v{engineVersion} · last {fmtElapsed(lastComputeUs)}
          </div>
        </div>
      </div>

      <section class="panel-card">
        <div class="panel-header">
          <div>
            <h2 class="panel-title">Signal pack summary</h2>
            <p class="panel-desc">Loaded pack metadata exposed by the engine.</p>
          </div>
        </div>
        <div class="kv-grid">
          <div class="kv-item">
            <span class="kv-key">Pack name</span>
            <span class="kv-val mono">{meta.pack}</span>
          </div>
          <div class="kv-item">
            <span class="kv-key">Target symbol</span>
            <span class="kv-val mono">{meta.target}</span>
          </div>
          <div class="kv-item">
            <span class="kv-key">Total signals</span>
            <span class="kv-val mono">{meta.signals.length}</span>
          </div>
          <div class="kv-item">
            <span class="kv-key">Signal families</span>
            <span class="kv-val mono">{families.length}</span>
          </div>
          <div class="kv-item">
            <span class="kv-key">Stale series</span>
            <span class={`kv-val mono ${stale === 0 ? "val-pos" : "val-warn"}`}>{stale}</span>
          </div>
          {stale > 0 && (
            <div class="kv-item kv-item-wide">
              <span class="kv-key">Waiting for new data</span>
              <span class="kv-val mono val-warn stale-list">{staleIds.join(", ")}</span>
            </div>
          )}
          <div class="kv-item">
            <span class="kv-key">No-lookahead guarantee</span>
            <span class="kv-val val-pos">Causal lag applied</span>
          </div>
        </div>
      </section>

      <section class="panel-card">
        <div class="panel-header">
          <div>
            <h2 class="panel-title">Family coverage</h2>
            <p class="panel-desc">Click a family to filter all views, or click its top signal to inspect.</p>
          </div>
        </div>
        <div class="table-scroll">
          <table class="data-table">
            <thead>
              <tr>
                <th>Family</th>
                <th class="num">Signals</th>
                <th class="num">
                  <MetricLabel metricKey="ic" label="Average skill" align="right" />
                </th>
                <th>Strongest signal</th>
                <th class="num">Action</th>
              </tr>
            </thead>
            <tbody>
              {families.map((fam) => (
                <tr key={fam.family}>
                  <td>
                    <strong>{fmtFamilyName(fam.family)}</strong>{" "}
                    <span class="muted-id mono">{fam.family}</span>
                  </td>
                  <td class="num mono">{fam.count}</td>
                  <td class={`num mono ${valueClass(fam.mean_ic)}`}>
                    {fmtNum(fam.mean_ic, 3, true)}
                  </td>
                  <td>
                    <button
                      type="button"
                      class="link-btn mono"
                      onClick={() => onInspectSignal(fam.best_signal)}
                    >
                      {fam.best_signal}
                    </button>
                  </td>
                  <td class="num">
                    <button
                      type="button"
                      class="ghost-btn"
                      onClick={() => onSelectFamily(fam.family)}
                    >
                      Filter view
                    </button>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </section>
    </div>
  );
}
