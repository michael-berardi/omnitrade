import { useState } from "preact/hooks";
import type { ActiveView, FamilySummary, MetaResponse, PaletteMode } from "../types";
import { fmtElapsed, fmtFamilyName, fmtNum } from "../format";
import {
  BrandMark,
  IconBacktest,
  IconChevron,
  IconClose,
  IconCorrelation,
  IconData,
  IconLearning,
  IconSearch,
  IconSettings,
  IconSidebar,
  IconSignals,
  IconToday,
  IconTrades,
} from "./Icons";

export interface SidebarProps {
  activeView: ActiveView;
  onSelectView: (view: ActiveView) => void;
  collapsed: boolean;
  onToggleCollapse: () => void;
  mobileOpen: boolean;
  onCloseMobile: () => void;
  meta: MetaResponse;
  asof: string;
  families: FamilySummary[];
  activeFamily: string | null;
  onSelectFamily: (family: string | null) => void;
  isMock: boolean;
  engineVersion: string;
  lastComputeUs: number | null;
  staleSeries: number;
  palette: PaletteMode;
  onTogglePalette: () => void;
  onOpenPaletteCmd: () => void;
}

const NAV_ITEMS: { id: ActiveView; label: string; key: string; icon: () => preact.JSX.Element }[] = [
  { id: "today", label: "Today", key: "1", icon: () => <IconToday /> },
  { id: "trades", label: "Trades", key: "2", icon: () => <IconTrades /> },
  { id: "signals", label: "Signals", key: "3", icon: () => <IconSignals /> },
  { id: "backtest", label: "Backtest", key: "4", icon: () => <IconBacktest /> },
  { id: "learning", label: "Learning", key: "5", icon: () => <IconLearning /> },
  { id: "correlation", label: "Correlation", key: "6", icon: () => <IconCorrelation /> },
  { id: "data", label: "Data", key: "7", icon: () => <IconData /> },
];

export function Sidebar({
  activeView,
  onSelectView,
  collapsed,
  onToggleCollapse,
  mobileOpen,
  onCloseMobile,
  meta,
  asof,
  families,
  activeFamily,
  onSelectFamily,
  isMock,
  engineVersion,
  lastComputeUs,
  staleSeries,
  palette,
  onTogglePalette,
  onOpenPaletteCmd,
}: SidebarProps) {
  const [familiesOpen, setFamiliesOpen] = useState(true);

  const handleNav = (id: ActiveView) => {
    onSelectView(id);
    onCloseMobile();
  };

  const handleFamily = (fam: string | null) => {
    onSelectFamily(fam === activeFamily ? null : fam);
    onCloseMobile();
  };

  return (
    <>
      {mobileOpen && (
        <div
          class="sidebar-backdrop"
          onClick={onCloseMobile}
          aria-hidden="true"
        />
      )}
      <aside
        class={`sidebar ${collapsed ? "is-collapsed" : ""} ${mobileOpen ? "is-mobile-open" : ""}`}
        aria-label="Primary navigation"
      >
        <div class="sidebar-top">
          <div class="brand-row">
            <button
              type="button"
              class="brand-btn"
              onClick={() => handleNav("today")}
              title="OmniTrade Home"
            >
              <span class="brand-icon">
                <BrandMark size={22} />
              </span>
              {!collapsed && <span class="brand-wordmark">OmniTrade</span>}
            </button>
            <button
              type="button"
              class="icon-btn desktop-only"
              onClick={onToggleCollapse}
              title={collapsed ? "Expand sidebar (⌘B)" : "Collapse sidebar (⌘B)"}
              aria-label={collapsed ? "Expand sidebar" : "Collapse sidebar"}
              aria-expanded={!collapsed}
            >
              <IconSidebar size={15} />
            </button>
            <button
              type="button"
              class="icon-btn mobile-only"
              onClick={onCloseMobile}
              aria-label="Close navigation menu"
            >
              <IconClose size={16} />
            </button>
          </div>

          {!collapsed && (
            <div class="sidebar-meta-line" title={`Pack: ${meta.pack} · Target: ${meta.target} · Data as of ${asof}`}>
              <span class="meta-pack-name">{meta.pack.replace(" (mock)", "")}</span>
              <span class="meta-sep">·</span>
              <span class="meta-target mono">{meta.target}</span>
              <span class="meta-sep">·</span>
              <span class="meta-asof mono">{asof}</span>
            </div>
          )}

          <button
            type="button"
            class="cmd-trigger-btn"
            onClick={() => {
              onCloseMobile();
              onOpenPaletteCmd();
            }}
            title="Jump to view or signal (⌘K)"
            aria-label="Open command palette"
          >
            <IconSearch size={14} />
            {!collapsed && (
              <>
                <span class="cmd-trigger-label">Jump to…</span>
                <kbd class="kbd">⌘K</kbd>
              </>
            )}
          </button>
        </div>

        <div class="sidebar-scroll">
          <nav class="sidebar-nav" aria-label="Views">
            {NAV_ITEMS.map((item) => {
              const active = activeView === item.id;
              return (
                <button
                  key={item.id}
                  type="button"
                  class={`nav-item ${active ? "is-active" : ""}`}
                  aria-current={active ? "page" : undefined}
                  onClick={() => handleNav(item.id)}
                  title={collapsed ? `${item.label} (${item.key})` : undefined}
                >
                  <span class="nav-item-icon">{item.icon()}</span>
                  {!collapsed && (
                    <>
                      <span class="nav-item-label">{item.label}</span>
                      <kbd class="kbd nav-kbd">{item.key}</kbd>
                    </>
                  )}
                </button>
              );
            })}
          </nav>

          {!collapsed && families.length > 0 && (
            <div class="sidebar-section">
              <button
                type="button"
                class="sidebar-section-header"
                aria-expanded={familiesOpen}
                onClick={() => setFamiliesOpen((v) => !v)}
              >
                <IconChevron size={13} open={familiesOpen} />
                <span>Signal families</span>
                <span class="section-count mono">{families.length}</span>
              </button>

              {familiesOpen && (
                <div class="family-nav-list" role="group" aria-label="Filter by signal family">
                  <button
                    type="button"
                    class={`family-item ${activeFamily === null ? "is-active" : ""}`}
                    onClick={() => handleFamily(null)}
                  >
                    <span class="family-dot family-dot-all" />
                    <span class="family-item-name">All families</span>
                    <span class="family-count mono">{meta.signals.length}</span>
                  </button>
                  {families.map((fam) => {
                    const active = activeFamily === fam.family;
                    return (
                      <button
                        key={fam.family}
                        type="button"
                        class={`family-item ${active ? "is-active" : ""}`}
                        onClick={() => handleFamily(fam.family)}
                        title={`Average skill (IC): ${fmtNum(fam.mean_ic, 3, true)} · Best: ${fam.best_signal}`}
                      >
                        <span class="family-dot" />
                        <span class="family-item-name">{fmtFamilyName(fam.family)}</span>
                        <span class="family-count mono">{fam.count}</span>
                      </button>
                    );
                  })}
                </div>
              )}
            </div>
          )}
        </div>

        <div class="sidebar-system">
          {!collapsed ? (
            <>
              <div class="system-title">System</div>
              <div class="system-row">
                <span class="system-key">Engine</span>
                <span class="system-val mono" title={`API v${engineVersion}`}>
                  <span class={`status-dot ${isMock ? "dot-mock" : "dot-live"}`} />
                  {isMock ? "Mock" : "Live"}
                </span>
              </div>
              <div class="system-row">
                <span class="system-key">Last compute</span>
                <span class="system-val mono">{fmtElapsed(lastComputeUs)}</span>
              </div>
              <div class="system-row">
                <span class="system-key">Data freshness</span>
                <span class={`system-val mono ${staleSeries > 0 ? "val-warn" : "val-pos"}`}>
                  {staleSeries === 0 ? "Fresh · 0 stale" : `${staleSeries} stale`}
                </span>
              </div>
              <button
                type="button"
                class={`palette-toggle-btn ${palette === "colorblind" ? "is-active" : ""}`}
                aria-pressed={palette === "colorblind"}
                onClick={onTogglePalette}
                title="Toggle color-blind safe palette (C)"
              >
                <span class="swatch-pair" aria-hidden="true">
                  <span class="sw sw-pos" />
                  <span class="sw sw-neg" />
                </span>
                <span>{palette === "colorblind" ? "Color-blind safe" : "Standard colors"}</span>
                <kbd class="kbd">C</kbd>
              </button>
              <button
                type="button"
                class={`palette-toggle-btn sidebar-settings-btn ${activeView === "settings" ? "is-active" : ""}`}
                aria-current={activeView === "settings" ? "page" : undefined}
                onClick={() => handleNav("settings")}
                title="Settings"
              >
                <IconSettings size={14} />
                <span>Settings</span>
              </button>
            </>
          ) : (
            <div class="system-rail">
              <span
                class={`status-dot ${isMock ? "dot-mock" : "dot-live"}`}
                title={`Engine: ${isMock ? "Mock" : "Live"} · Last compute ${fmtElapsed(lastComputeUs)}`}
              />
              <button
                type="button"
                class="icon-btn"
                onClick={onTogglePalette}
                title="Toggle color-blind safe palette (C)"
                aria-label="Toggle color-blind safe palette"
              >
                <span class="swatch-pair" aria-hidden="true">
                  <span class="sw sw-pos" />
                  <span class="sw sw-neg" />
                </span>
              </button>
              <button
                type="button"
                class={`icon-btn ${activeView === "settings" ? "is-active" : ""}`}
                onClick={() => handleNav("settings")}
                title="Settings"
                aria-label="Settings"
              >
                <IconSettings size={15} />
              </button>
            </div>
          )}
        </div>
      </aside>
    </>
  );
}
