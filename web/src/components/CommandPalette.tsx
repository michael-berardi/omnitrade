import { useEffect, useMemo, useRef, useState } from "preact/hooks";
import type { ActiveView, FamilySummary, SignalMeta } from "../types";
import { fmtFamilyName } from "../format";
import { IconSearch } from "./Icons";

export interface CommandPaletteProps {
  open: boolean;
  onClose: () => void;
  signals: SignalMeta[];
  families: FamilySummary[];
  onSelectView: (view: ActiveView) => void;
  onSelectFamily: (family: string | null) => void;
  onInspectSignal: (id: string) => void;
  onTogglePalette: () => void;
  onToggleSidebar: () => void;
}

interface PaletteItem {
  id: string;
  group: string;
  label: string;
  meta?: string;
  run: () => void;
}

export function CommandPalette({
  open,
  onClose,
  signals,
  families,
  onSelectView,
  onSelectFamily,
  onInspectSignal,
  onTogglePalette,
  onToggleSidebar,
}: CommandPaletteProps) {
  const [query, setQuery] = useState("");
  const [activeIdx, setActiveIdx] = useState(0);
  const inputRef = useRef<HTMLInputElement>(null);

  useEffect(() => {
    if (open) {
      setQuery("");
      setActiveIdx(0);
      window.setTimeout(() => inputRef.current?.focus(), 10);
    }
  }, [open]);

  const items = useMemo<PaletteItem[]>(() => {
    const out: PaletteItem[] = [
      { id: "v-today", group: "Views", label: "Today", meta: "Home summary", run: () => onSelectView("today") },
      { id: "v-trades", group: "Views", label: "Trades", meta: "Ranked trade book & sizing", run: () => onSelectView("trades") },
      { id: "v-signals", group: "Views", label: "Signals", meta: "Signal scan & weights", run: () => onSelectView("signals") },
      { id: "v-backtest", group: "Views", label: "Backtest", meta: "Equity, drawdown & weighting", run: () => onSelectView("backtest") },
      { id: "v-learning", group: "Views", label: "Learning", meta: "Walk-forward weights & health", run: () => onSelectView("learning") },
      { id: "v-corr", group: "Views", label: "Correlation", meta: "Signal overlap matrix", run: () => onSelectView("correlation") },
      { id: "v-data", group: "Views", label: "Data", meta: "Freshness & liquidity", run: () => onSelectView("data") },
      {
        id: "f-all",
        group: "Signal families",
        label: "Show all families",
        meta: "Clear family filter",
        run: () => onSelectFamily(null),
      },
    ];

    for (const fam of families) {
      out.push({
        id: `f-${fam.family}`,
        group: "Signal families",
        label: fmtFamilyName(fam.family),
        meta: `${fam.count} signals`,
        run: () => onSelectFamily(fam.family),
      });
    }

    for (const sig of signals) {
      out.push({
        id: `s-${sig.id}`,
        group: "Signals",
        label: sig.name,
        meta: `${sig.id} · ${fmtFamilyName(sig.family)}`,
        run: () => onInspectSignal(sig.id),
      });
    }

    out.push(
      { id: "a-palette", group: "Actions", label: "Toggle color-blind palette", meta: "Shortcut C", run: onTogglePalette },
      { id: "a-sidebar", group: "Actions", label: "Toggle sidebar rail", meta: "Shortcut ⌘B", run: onToggleSidebar }
    );
    return out;
  }, [signals, families, onSelectView, onSelectFamily, onInspectSignal, onTogglePalette, onToggleSidebar]);

  const filtered = useMemo(() => {
    const q = query.trim().toLowerCase();
    if (!q) return items.slice(0, 14);
    return items
      .filter(
        (item) =>
          item.label.toLowerCase().includes(q) ||
          (item.meta && item.meta.toLowerCase().includes(q)) ||
          item.group.toLowerCase().includes(q)
      )
      .slice(0, 16);
  }, [items, query]);

  useEffect(() => {
    setActiveIdx(0);
  }, [query]);

  if (!open) return null;

  const handleKeyDown = (e: KeyboardEvent) => {
    if (e.key === "Escape") {
      e.preventDefault();
      onClose();
    } else if (e.key === "ArrowDown") {
      e.preventDefault();
      setActiveIdx((i) => Math.min(filtered.length - 1, i + 1));
    } else if (e.key === "ArrowUp") {
      e.preventDefault();
      setActiveIdx((i) => Math.max(0, i - 1));
    } else if (e.key === "Enter" && filtered[activeIdx]) {
      e.preventDefault();
      filtered[activeIdx].run();
      onClose();
    }
  };

  return (
    <div
      class="modal-backdrop"
      role="dialog"
      aria-modal="true"
      aria-label="Command palette"
      onClick={onClose}
    >
      <div class="cmd-modal" onClick={(e) => e.stopPropagation()} onKeyDown={handleKeyDown}>
        <div class="cmd-input-row">
          <IconSearch size={16} />
          <input
            ref={inputRef}
            type="text"
            class="cmd-input"
            placeholder="Jump to a view, signal family, or signal…"
            value={query}
            onInput={(e) => setQuery((e.target as HTMLInputElement).value)}
            aria-label="Search views and signals"
          />
          <kbd class="kbd">ESC</kbd>
        </div>

        <div class="cmd-results" role="listbox">
          {filtered.length === 0 ? (
            <div class="cmd-empty">No matching views or signals</div>
          ) : (
            filtered.map((item, idx) => (
              <button
                key={item.id}
                type="button"
                role="option"
                aria-selected={idx === activeIdx}
                class={`cmd-row ${idx === activeIdx ? "is-active" : ""}`}
                onMouseEnter={() => setActiveIdx(idx)}
                onClick={() => {
                  item.run();
                  onClose();
                }}
              >
                <span class="cmd-row-main">
                  <span class="cmd-row-group">{item.group}</span>
                  <span class="cmd-row-label">{item.label}</span>
                </span>
                {item.meta && <span class="cmd-row-meta mono">{item.meta}</span>}
              </button>
            ))
          )}
        </div>
      </div>
    </div>
  );
}
