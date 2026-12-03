import { useCallback, useEffect, useMemo, useState } from "preact/hooks";
import type {
  ActiveView,
  BacktestMode,
  BacktestResult,
  DesktopUpdateState,
  FamilySummary,
  HealthResponse,
  LearnMethod,
  LearnResponse,
  MetaResponse,
  PaletteMode,
  SignalStats,
  SummaryResponse,
  TradesResponse,
  WeightingMethod,
} from "./types";
import {
  fetchBacktest,
  fetchFamilies,
  fetchLearn,
  fetchMeta,
  fetchScan,
  fetchSummary,
  fetchTrades,
  initApi,
} from "./api";
import { fmtFamilyName, fmtNum } from "./format";
import { Sidebar } from "./components/Sidebar";
import { TodayView } from "./components/TodayView";
import { TradesView, AUM_PRESETS } from "./components/TradesView";
import { SignalsView } from "./components/SignalsView";
import { BacktestView } from "./components/BacktestView";
import { LearningView } from "./components/LearningView";
import { CorrelationView } from "./components/CorrelationView";
import { DataView } from "./components/DataView";
import { SettingsView } from "./components/SettingsView";
import { UpdateBanner } from "./components/UpdateBanner";
import { SignalDetailDrawer } from "./components/SignalDetailDrawer";
import { CommandPalette } from "./components/CommandPalette";
import { BrandMark, IconMenu, IconSearch } from "./components/Icons";

const VALID_VIEWS: ActiveView[] = [
  "today",
  "trades",
  "signals",
  "backtest",
  "learning",
  "correlation",
  "data",
  "settings",
];

function parseHashView(): ActiveView {
  const initial = (typeof window !== "undefined" ? window.__pqInitialView : undefined) as ActiveView | undefined;
  if (initial && VALID_VIEWS.includes(initial)) return initial;
  const hash = window.location.hash.replace("#", "") as ActiveView;
  return VALID_VIEWS.includes(hash) ? hash : "today";
}

function subtractDays(iso: string, days: number): string {
  const d = new Date(`${iso}T00:00:00Z`);
  d.setUTCDate(d.getUTCDate() - days);
  return d.toISOString().slice(0, 10);
}

export function App() {
  const [view, setView] = useState<ActiveView>(parseHashView);
  const [palette, setPalette] = useState<PaletteMode>(() => {
    try {
      return localStorage.getItem("pq_palette") === "colorblind" ? "colorblind" : "default";
    } catch {
      return "default";
    }
  });
  const [sidebarCollapsed, setSidebarCollapsed] = useState<boolean>(false);
  const [mobileMenuOpen, setMobileMenuOpen] = useState<boolean>(false);
  const [cmdOpen, setCmdOpen] = useState<boolean>(false);

  // Zoom levels
  const [activeFamily, setActiveFamily] = useState<string | null>(null);
  const [inspectedSignalId, setInspectedSignalId] = useState<string | null>(null);

  // Boot & metadata
  const [health, setHealth] = useState<HealthResponse | null>(null);
  const [isMock, setIsMock] = useState<boolean>(false);
  const [meta, setMeta] = useState<MetaResponse | null>(null);
  const [summary, setSummary] = useState<SummaryResponse | null>(null);
  const [families, setFamilies] = useState<FamilySummary[]>([]);
  const [bootError, setBootError] = useState<string | null>(null);

  // Research controls
  const [from, setFrom] = useState<string>("");
  const [to, setTo] = useState<string>("");
  const [costBps, setCostBps] = useState<number>(1);
  const [selectedAum, setSelectedAum] = useState<number>(1e7);
  const [mode, setMode] = useState<BacktestMode>("long_bias");
  const [weighting, setWeighting] = useState<WeightingMethod>("pack");
  const [trainFrac, setTrainFrac] = useState<number>(0.5);
  const [logScale, setLogScale] = useState<boolean>(false);

  // Learning parameters
  const [learnMethod, setLearnMethod] = useState<LearnMethod>("ewic");
  const [halflife, setHalflife] = useState<number>(126);
  const [rebalance, setRebalance] = useState<number>(21);
  const [minT, setMinT] = useState<number>(1.0);

  // Signal selection & pack weights
  const [selectedIds, setSelectedIds] = useState<Set<string>>(new Set());
  const [weights, setWeights] = useState<Record<string, number>>({});

  // Data results
  const [scanRows, setScanRows] = useState<SignalStats[]>([]);
  const [scanLoading, setScanLoading] = useState<boolean>(false);
  const [trades, setTrades] = useState<TradesResponse | null>(null);
  const [tradesLoading, setTradesLoading] = useState<boolean>(false);
  const [btResult, setBtResult] = useState<BacktestResult | null>(null);
  const [btLoading, setBtLoading] = useState<boolean>(false);
  const [learnResult, setLearnResult] = useState<LearnResponse | null>(null);
  const [learnLoading, setLearnLoading] = useState<boolean>(false);
  const [lastComputeUs, setLastComputeUs] = useState<number | null>(null);
  const [apiError, setApiError] = useState<string | null>(null);

  // Desktop updater state (only active when window.pqUpdate exists)
  const hasDesktopUpdater =
    typeof window !== "undefined" && typeof window.pqUpdate === "function";
  const [updateState, setUpdateState] = useState<DesktopUpdateState | null>(null);

  useEffect(() => {
    if (!hasDesktopUpdater) return;
    let alive = true;
    const unsubscribe = window.pqUpdateBridge
      ? window.pqUpdateBridge.subscribe((snap) => {
          if (alive) setUpdateState(snap);
        })
      : () => {};

    const invoke = window.pqUpdateBridge
      ? window.pqUpdateBridge.invoke("status", {})
      : window.pqUpdate!("status", "{}");
    invoke
      .then((snap) => {
        if (alive && snap && typeof snap === "object") {
          setUpdateState(snap);
        }
      })
      .catch(() => {
        // Ignore bridge errors
      });

    return () => {
      alive = false;
      unsubscribe();
    };
  }, [hasDesktopUpdater]);

  const callUpdateAction = useCallback(
    (action: string, arg?: Record<string, unknown>) => {
      if (!hasDesktopUpdater) return;
      const promise = window.pqUpdateBridge
        ? window.pqUpdateBridge.invoke(action, arg ?? {})
        : window.pqUpdate!(action, JSON.stringify(arg ?? {}));
      promise
        .then((snap) => {
          if (snap && typeof snap === "object") {
            setUpdateState(snap);
          }
        })
        .catch(() => {
          // Errors are surfaced via state snapshot
        });
    },
    [hasDesktopUpdater]
  );

  useEffect(() => {
    document.documentElement.setAttribute("data-palette", palette);
    try {
      localStorage.setItem("pq_palette", palette);
    } catch {
      // Ignore storage errors
    }
  }, [palette]);

  const switchView = useCallback((next: ActiveView) => {
    setView(next);
    if (window.location.hash !== `#${next}`) {
      window.history.replaceState(
        null,
        "",
        `${window.location.pathname}${window.location.search}#${next}`
      );
    }
  }, []);

  useEffect(() => {
    const onHash = () => setView(parseHashView());
    window.addEventListener("hashchange", onHash);
    return () => window.removeEventListener("hashchange", onHash);
  }, []);

  // Global keyboard shortcuts
  useEffect(() => {
    const onKeyDown = (e: KeyboardEvent) => {
      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "k") {
        e.preventDefault();
        setCmdOpen((v) => !v);
        return;
      }
      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === "b") {
        e.preventDefault();
        setSidebarCollapsed((v) => !v);
        return;
      }
      const target = e.target as HTMLElement | null;
      const isInput =
        target &&
        (target.tagName === "INPUT" ||
          target.tagName === "TEXTAREA" ||
          target.tagName === "SELECT" ||
          target.isContentEditable);
      if (isInput || e.metaKey || e.ctrlKey || e.altKey || cmdOpen) return;

      const idx = parseInt(e.key, 10) - 1;
      if (idx >= 0 && idx < VALID_VIEWS.length) {
        e.preventDefault();
        switchView(VALID_VIEWS[idx]);
      } else if (e.key.toLowerCase() === "c") {
        setPalette((p) => (p === "default" ? "colorblind" : "default"));
      } else if (e.key.toLowerCase() === "l" && view === "backtest") {
        setLogScale((v) => !v);
      }
    };
    window.addEventListener("keydown", onKeyDown);
    return () => window.removeEventListener("keydown", onKeyDown);
  }, [switchView, view, cmdOpen]);

  // Boot API + metadata + summary + families
  useEffect(() => {
    let active = true;
    initApi()
      .then(async ({ health: h, mock }) => {
        if (!active) return;
        setHealth(h);
        setIsMock(mock);
        const m = await fetchMeta();
        if (!active) return;
        setMeta(m);
        setFrom(m.first);
        setTo(m.last);
        setSelectedIds(new Set(m.signals.map((s) => s.id)));
        const w: Record<string, number> = {};
        for (const s of m.signals) w[s.id] = s.weight;
        setWeights(w);

        // Fetch v0.2 summary & families in parallel (non-fatal if an older live engine omits them)
        const [sumRes, famRes] = await Promise.allSettled([fetchSummary(), fetchFamilies()]);
        if (!active) return;
        if (sumRes.status === "fulfilled") setSummary(sumRes.value);
        if (famRes.status === "fulfilled") setFamilies(famRes.value);
      })
      .catch((err: unknown) => {
        if (!active) return;
        setBootError(err instanceof Error ? err.message : "Failed to connect to OmniTrade engine");
      });
    return () => {
      active = false;
    };
  }, []);

  // Fetch scan + trades when date range or cost changes
  useEffect(() => {
    if (!meta || !from || !to) return;
    const ac = new AbortController();
    const timer = window.setTimeout(() => {
      setScanLoading(true);
      setTradesLoading(true);
      setApiError(null);
      Promise.all([
        fetchScan({ from, to, cost_bps: costBps }, ac.signal),
        fetchTrades({ from, to, cost_bps: costBps, aum: AUM_PRESETS }, ac.signal),
      ])
        .then(([scanRes, tradesRes]) => {
          if (ac.signal.aborted) return;
          setScanRows(scanRes.rows);
          setTrades(tradesRes);
        })
        .catch((err: unknown) => {
          if (!ac.signal.aborted) {
            setApiError(err instanceof Error ? err.message : "Failed to load scan/trades");
          }
        })
        .finally(() => {
          if (!ac.signal.aborted) {
            setScanLoading(false);
            setTradesLoading(false);
          }
        });
    }, 100);
    return () => {
      window.clearTimeout(timer);
      ac.abort();
    };
  }, [meta, from, to, costBps]);

  // Derive families fallback if live server returned empty
  const resolvedFamilies = useMemo<FamilySummary[]>(() => {
    if (families.length > 0) return families;
    if (scanRows.length === 0) return [];
    const byFam = new Map<string, SignalStats[]>();
    for (const r of scanRows) {
      const arr = byFam.get(r.family) ?? [];
      arr.push(r);
      byFam.set(r.family, arr);
    }
    return Array.from(byFam.entries())
      .sort((a, b) => a[0].localeCompare(b[0]))
      .map(([family, list]) => ({
        family,
        count: list.length,
        mean_ic: list.reduce((acc, x) => acc + x.ic, 0) / Math.max(1, list.length),
        best_signal: [...list].sort((a, b) => b.oos_sharpe - a.oos_sharpe)[0]?.id ?? "",
      }));
  }, [families, scanRows]);

  // Backtest fetch (uses /api/backtest for pack weighting, /api/learn for equal/ewic/ridge)
  const signalPayload = useMemo(() => {
    if (!meta) return [];
    const chosen = Array.from(selectedIds);
    if (chosen.length === 0) return [];
    return chosen.map((id) => ({ id, weight: weights[id] ?? 1.0 }));
  }, [meta, selectedIds, weights]);

  useEffect(() => {
    if (!meta || !from || !to) return;
    const ac = new AbortController();
    const timer = window.setTimeout(() => {
      setBtLoading(true);
      const reqPromise =
        weighting === "pack"
          ? fetchBacktest(
              {
                signals: signalPayload,
                mode,
                cost_bps: costBps,
                from,
                to,
                train_frac: trainFrac,
              },
              ac.signal
            )
          : fetchLearn(
              {
                from,
                to,
                method: weighting,
                halflife,
                rebalance,
                min_t: minT,
                cost_bps: costBps,
                mode,
              },
              ac.signal
            );

      reqPromise
        .then((res) => {
          if (ac.signal.aborted) return;
          setBtResult(res);
          setLastComputeUs(res.stats.elapsed_us);
        })
        .catch((err: unknown) => {
          if (!ac.signal.aborted) {
            setApiError(err instanceof Error ? err.message : "Backtest failed");
          }
        })
        .finally(() => {
          if (!ac.signal.aborted) setBtLoading(false);
        });
    }, 120);
    return () => {
      window.clearTimeout(timer);
      ac.abort();
    };
  }, [meta, from, to, costBps, mode, weighting, trainFrac, signalPayload, halflife, rebalance, minT]);

  // Dedicated Learning view fetch
  useEffect(() => {
    if (!meta || !from || !to) return;
    const ac = new AbortController();
    const timer = window.setTimeout(() => {
      setLearnLoading(true);
      fetchLearn(
        {
          from,
          to,
          method: learnMethod,
          halflife,
          rebalance,
          min_t: minT,
          cost_bps: costBps,
          mode,
        },
        ac.signal
      )
        .then((res) => {
          if (ac.signal.aborted) return;
          setLearnResult(res);
          setLastComputeUs(res.stats.elapsed_us);
        })
        .catch((err: unknown) => {
          if (!ac.signal.aborted) {
            setApiError(err instanceof Error ? err.message : "Learning run failed");
          }
        })
        .finally(() => {
          if (!ac.signal.aborted) setLearnLoading(false);
        });
    }, 140);
    return () => {
      window.clearTimeout(timer);
      ac.abort();
    };
  }, [meta, from, to, costBps, mode, learnMethod, halflife, rebalance, minT]);

  const handleToggleSignal = useCallback((id: string) => {
    setSelectedIds((prev) => {
      const next = new Set(prev);
      if (next.has(id)) next.delete(id);
      else next.add(id);
      return next;
    });
  }, []);

  const handleWeightChange = useCallback((id: string, weight: number) => {
    setWeights((prev) => ({ ...prev, [id]: weight }));
  }, []);

  const handleSelectPreset = useCallback((ids: string[]) => {
    setSelectedIds(new Set(ids));
  }, []);

  const applyDatePreset = useCallback(
    (preset: "all" | "1y" | "ytd") => {
      if (!meta) return;
      if (preset === "all") {
        setFrom(meta.first);
        setTo(meta.last);
      } else if (preset === "1y") {
        const d = subtractDays(meta.last, 365);
        setFrom(d < meta.first ? meta.first : d);
        setTo(meta.last);
      } else {
        const ytd = `${meta.last.slice(0, 4)}-01-01`;
        setFrom(ytd < meta.first ? meta.first : ytd);
        setTo(meta.last);
      }
    },
    [meta]
  );

  if (bootError) {
    return (
      <div class="boot-screen">
        <div class="boot-card">
          <div class="boot-brand">
            <BrandMark size={26} />
            <span>OmniTrade</span>
          </div>
          <h1>Engine unavailable</h1>
          <p>{bootError}</p>
          <p class="muted-id">
            Start the local engine with <code>omnitrade serve</code> or open with <code>?mock=1</code> to explore sample data.
          </p>
        </div>
      </div>
    );
  }

  if (!meta) {
    return (
      <div class="boot-screen">
        <div class="boot-card">
          <div class="boot-brand">
            <BrandMark size={26} />
            <span>OmniTrade</span>
          </div>
          <p class="muted-id">Connecting to engine…</p>
        </div>
      </div>
    );
  }

  const activeFamilyInfo = activeFamily
    ? resolvedFamilies.find((f) => f.family === activeFamily) ?? null
    : null;
  const asof = summary?.asof ?? trades?.asof ?? meta.last;
  const staleSeries = summary?.data.stale_series?.length ?? 0;

  return (
    <div class={`app-shell ${sidebarCollapsed ? "sidebar-collapsed" : ""}`}>
      {/* Mobile top bar */}
      <header class="mobile-topbar">
        <button
          type="button"
          class="icon-btn"
          onClick={() => setMobileMenuOpen(true)}
          aria-label="Open navigation menu"
        >
          <IconMenu size={18} />
        </button>
        <button
          type="button"
          class="brand-btn"
          onClick={() => switchView("today")}
        >
          <span class="brand-icon">
            <BrandMark size={19} />
          </span>
          <span class="brand-wordmark">OmniTrade</span>
        </button>
        <button
          type="button"
          class="icon-btn"
          onClick={() => setCmdOpen(true)}
          aria-label="Open command palette"
        >
          <IconSearch size={16} />
        </button>
      </header>

      <Sidebar
        activeView={view}
        onSelectView={switchView}
        collapsed={sidebarCollapsed}
        onToggleCollapse={() => setSidebarCollapsed((v) => !v)}
        mobileOpen={mobileMenuOpen}
        onCloseMobile={() => setMobileMenuOpen(false)}
        meta={meta}
        asof={asof}
        families={resolvedFamilies}
        activeFamily={activeFamily}
        onSelectFamily={setActiveFamily}
        isMock={isMock}
        engineVersion={health?.version ?? "0.2.0"}
        lastComputeUs={lastComputeUs}
        staleSeries={staleSeries}
        palette={palette}
        onTogglePalette={() => setPalette((p) => (p === "default" ? "colorblind" : "default"))}
        onOpenPaletteCmd={() => setCmdOpen(true)}
      />

      <div class="workspace-column">
        {/* Compact global research bar */}
        <div class="research-bar" role="region" aria-label="Date range and trading cost">
          <div class="research-bar-left">
            <div class="date-field">
              <label class="control-label" for="date-from">From</label>
              <input
                id="date-from"
                type="date"
                class="date-input mono"
                min={meta.first}
                max={to || meta.last}
                value={from}
                onChange={(e) => setFrom((e.target as HTMLInputElement).value)}
              />
            </div>
            <div class="date-field">
              <label class="control-label" for="date-to">To</label>
              <input
                id="date-to"
                type="date"
                class="date-input mono"
                min={from || meta.first}
                max={meta.last}
                value={to}
                onChange={(e) => setTo((e.target as HTMLInputElement).value)}
              />
            </div>
            <div class="preset-group">
              <button type="button" class="ghost-btn" onClick={() => applyDatePreset("all")}>
                All
              </button>
              <button type="button" class="ghost-btn" onClick={() => applyDatePreset("1y")}>
                1Y
              </button>
              <button type="button" class="ghost-btn" onClick={() => applyDatePreset("ytd")}>
                YTD
              </button>
            </div>
          </div>

          <div class="research-bar-right">
            <div class="date-field">
              <label class="control-label" for="cost-bps">Trading cost (bps)</label>
              <input
                id="cost-bps"
                type="number"
                class="num-input mono"
                min="0"
                max="100"
                step="0.5"
                value={costBps}
                onInput={(e) => {
                  const v = parseFloat((e.target as HTMLInputElement).value);
                  if (Number.isFinite(v) && v >= 0) setCostBps(v);
                }}
              />
            </div>
          </div>
        </div>

        {/* Level 1 Family Filter Banner */}
        {activeFamily && (
          <div class="family-banner" role="status">
            <div class="family-banner-left">
              <span class="family-pill">Family focus</span>
              <strong>{fmtFamilyName(activeFamily)}</strong>
              {activeFamilyInfo && (
                <span class="muted-id mono">
                  {activeFamilyInfo.count} signals · avg skill{" "}
                  {fmtNum(activeFamilyInfo.mean_ic, 3, true)} · top{" "}
                  {activeFamilyInfo.best_signal}
                </span>
              )}
            </div>
            <button
              type="button"
              class="ghost-btn"
              onClick={() => setActiveFamily(null)}
            >
              Show all families
            </button>
          </div>
        )}

        {apiError && (
          <div class="api-error-banner" role="alert">
            {apiError}
          </div>
        )}

        {hasDesktopUpdater && updateState && (
          <UpdateBanner
            state={updateState}
            onInstall={(autoInstall) => callUpdateAction("install", { autoInstall })}
            onRemindLater={() => callUpdateAction("remindLater")}
            onSkip={(version) => callUpdateAction("skip", { version })}
          />
        )}

        <main class="main-content">
          {view === "today" && (
            <TodayView
              summary={summary}
              trades={trades}
              btResult={btResult}
              families={resolvedFamilies}
              activeFamily={activeFamily}
              selectedAum={selectedAum}
              palette={palette}
              onInspectSignal={setInspectedSignalId}
              onSelectFamily={setActiveFamily}
              onNavigate={switchView}
            />
          )}

          {view === "trades" && (
            <TradesView
              trades={trades}
              loading={tradesLoading}
              selectedAum={selectedAum}
              onSelectAum={setSelectedAum}
              activeFamily={activeFamily}
              onInspectSignal={setInspectedSignalId}
            />
          )}

          {view === "signals" && (
            <SignalsView
              meta={meta}
              rows={scanRows}
              loading={scanLoading}
              activeFamily={activeFamily}
              selectedIds={selectedIds}
              weights={weights}
              onToggleSignal={handleToggleSignal}
              onWeightChange={handleWeightChange}
              onSelectPreset={handleSelectPreset}
              onOpenBacktest={() => switchView("backtest")}
              onInspectSignal={setInspectedSignalId}
            />
          )}

          {view === "backtest" && (
            <BacktestView
              meta={meta}
              result={btResult}
              loading={btLoading}
              mode={mode}
              weighting={weighting}
              trainFrac={trainFrac}
              logScale={logScale}
              selectedIds={selectedIds}
              weights={weights}
              palette={palette}
              onModeChange={setMode}
              onWeightingChange={setWeighting}
              onTrainFracChange={setTrainFrac}
              onToggleLogScale={() => setLogScale((v) => !v)}
              onWeightChange={handleWeightChange}
              onToggleSignal={handleToggleSignal}
              onInspectSignal={setInspectedSignalId}
            />
          )}

          {view === "learning" && (
            <LearningView
              meta={meta}
              learnResult={learnResult}
              loading={learnLoading}
              method={learnMethod}
              halflife={halflife}
              rebalance={rebalance}
              minT={minT}
              activeFamily={activeFamily}
              palette={palette}
              onMethodChange={setLearnMethod}
              onHalflifeChange={setHalflife}
              onRebalanceChange={setRebalance}
              onMinTChange={setMinT}
              onInspectSignal={setInspectedSignalId}
            />
          )}

          {view === "correlation" && (
            <CorrelationView
              meta={meta}
              from={from}
              to={to}
              activeFamily={activeFamily}
              selectedIds={selectedIds}
              palette={palette}
            />
          )}

          {view === "data" && (
            <DataView
              meta={meta}
              summary={summary}
              trades={trades}
              families={resolvedFamilies}
              isMock={isMock}
              engineVersion={health?.version ?? "0.2.0"}
              lastComputeUs={lastComputeUs}
              tradingDays={btResult?.dates.length ?? 0}
              onSelectFamily={(fam) => {
                setActiveFamily(fam);
                switchView("signals");
              }}
              onInspectSignal={setInspectedSignalId}
            />
          )}

          {view === "settings" && (
            <SettingsView
              hasDesktopUpdater={hasDesktopUpdater}
              updateState={updateState}
              engineVersion={health?.version ?? "0.2.0"}
              onSetCheckAuto={(enabled) => callUpdateAction("setCheckAuto", { enabled })}
              onSetAutoInstall={(enabled) => callUpdateAction("setAutoInstall", { enabled })}
              onCheckNow={() => callUpdateAction("check")}
            />
          )}
        </main>
      </div>

      {/* Level 2 Single Signal Detail Drawer */}
      <SignalDetailDrawer
        signalId={inspectedSignalId}
        onClose={() => setInspectedSignalId(null)}
        meta={meta}
        scanRows={scanRows}
        trades={trades}
        selectedAum={selectedAum}
        from={from}
        to={to}
        costBps={costBps}
        palette={palette}
      />

      {/* Command Palette (Cmd/Ctrl+K) */}
      <CommandPalette
        open={cmdOpen}
        onClose={() => setCmdOpen(false)}
        signals={meta.signals}
        families={resolvedFamilies}
        onSelectView={switchView}
        onSelectFamily={setActiveFamily}
        onInspectSignal={setInspectedSignalId}
        onTogglePalette={() => setPalette((p) => (p === "default" ? "colorblind" : "default"))}
        onToggleSidebar={() => setSidebarCollapsed((v) => !v)}
      />
    </div>
  );
}
