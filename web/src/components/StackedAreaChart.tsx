import { useEffect, useMemo, useRef, useState } from "preact/hooks";
import type { PaletteMode, SignalMeta, WeightSnapshot } from "../types";
import { CHART_PALETTES } from "../theme";
import { fmtPct } from "../format";

export interface StackedAreaChartProps {
  title: string;
  history: WeightSnapshot[];
  signals: SignalMeta[];
  palette: PaletteMode;
  height?: number;
}

function formatAxisDate(iso: string): string {
  if (!iso || iso.length < 7) return iso || "";
  const months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
  const y = iso.slice(2, 4);
  const m = parseInt(iso.slice(5, 7), 10) - 1;
  return `${months[m] ?? iso.slice(5, 7)} '${y}`;
}

export function StackedAreaChart({
  title,
  history,
  signals,
  palette,
  height = 240,
}: StackedAreaChartProps) {
  const wrapRef = useRef<HTMLDivElement>(null);
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const [width, setWidth] = useState(320);
  const [hoverIdx, setHoverIdx] = useState<number | null>(null);
  const [pinnedIdx, setPinnedIdx] = useState<number | null>(null);

  useEffect(() => {
    const el = wrapRef.current;
    if (!el) return;
    const update = () => {
      const w = Math.floor(el.clientWidth || el.getBoundingClientRect().width);
      if (w > 40) setWidth(w);
    };
    update();
    const ro = new ResizeObserver(update);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);

  const orderedSignals = useMemo(() => {
    // Order by latest weight desc so biggest contributors sit cleanly at bottom
    const last = history[history.length - 1]?.weights ?? {};
    return [...signals].sort((a, b) => (last[b.id] ?? 0) - (last[a.id] ?? 0));
  }, [history, signals]);

  const colors = CHART_PALETTES[palette];
  const padLeft = 12;
  const padRight = 48;
  const padTop = 10;
  const padBottom = 22;

  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext("2d");
    if (!ctx) return;

    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    canvas.width = Math.max(1, Math.floor(width * dpr));
    canvas.height = Math.max(1, Math.floor(height * dpr));
    canvas.style.height = `${height}px`;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

    ctx.fillStyle = colors.bg;
    ctx.fillRect(0, 0, width, height);

    const plotW = Math.max(10, width - padLeft - padRight);
    const plotH = Math.max(10, height - padTop - padBottom);
    const n = history.length;
    if (n < 2 || orderedSignals.length === 0) {
      ctx.fillStyle = colors.axisText;
      ctx.font = '12px system-ui, -apple-system, sans-serif';
      ctx.textAlign = "center";
      ctx.fillText("Not enough rebalance points to plot weight history", width / 2, height / 2);
      return;
    }

    const toX = (i: number) => padLeft + (i / Math.max(1, n - 1)) * plotW;
    const toY = (v: number) => padTop + (1 - Math.max(0, Math.min(1, v))) * plotH;

    // Precompute normalized cumulative stacks
    const cumLow: number[][] = [];
    const cumHigh: number[][] = [];
    const totals = history.map((snap) => {
      let s = 0;
      for (const sig of orderedSignals) s += Math.max(0, snap.weights[sig.id] ?? 0);
      return s > 1e-9 ? s : 1;
    });

    const running = new Array<number>(n).fill(0);
    for (let sIdx = 0; sIdx < orderedSignals.length; sIdx++) {
      const sig = orderedSignals[sIdx];
      const lo = [...running];
      const hi = new Array<number>(n);
      for (let i = 0; i < n; i++) {
        const w = Math.max(0, history[i].weights[sig.id] ?? 0) / totals[i];
        hi[i] = Math.min(1, running[i] + w);
        running[i] = hi[i];
      }
      cumLow.push(lo);
      cumHigh.push(hi);
    }

    // Draw stacked bands
    ctx.save();
    ctx.beginPath();
    ctx.rect(padLeft, padTop, plotW, plotH);
    ctx.clip();

    for (let sIdx = 0; sIdx < orderedSignals.length; sIdx++) {
      const fill = colors.stackColors[sIdx % colors.stackColors.length];
      ctx.beginPath();
      for (let i = 0; i < n; i++) {
        const x = toX(i);
        const y = toY(cumHigh[sIdx][i]);
        if (i === 0) ctx.moveTo(x, y);
        else ctx.lineTo(x, y);
      }
      for (let i = n - 1; i >= 0; i--) {
        ctx.lineTo(toX(i), toY(cumLow[sIdx][i]));
      }
      ctx.closePath();
      ctx.fillStyle = fill;
      ctx.globalAlpha = 0.78;
      ctx.fill();
      ctx.globalAlpha = 1;
    }
    ctx.restore();

    // Y gridlines (0%, 25%, 50%, 75%, 100%)
    ctx.font = '10px "SF Mono", ui-monospace, Menlo, monospace';
    ctx.textAlign = "left";
    ctx.textBaseline = "middle";
    for (const frac of [0, 0.25, 0.5, 0.75, 1]) {
      const y = Math.floor(toY(frac)) + 0.5;
      ctx.strokeStyle = "rgba(255,255,255,0.08)";
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(padLeft, y);
      ctx.lineTo(padLeft + plotW, y);
      ctx.stroke();
      ctx.fillStyle = colors.axisText;
      ctx.fillText(`${Math.round(frac * 100)}%`, padLeft + plotW + 6, y);
    }

    // X ticks
    const xCount = Math.max(2, Math.min(6, Math.floor(plotW / 110)));
    ctx.textAlign = "center";
    ctx.textBaseline = "top";
    for (let k = 0; k <= xCount; k++) {
      const idx = Math.round((k / xCount) * (n - 1));
      const x = toX(idx);
      ctx.fillStyle = colors.axisText;
      ctx.fillText(formatAxisDate(history[idx].date), x, padTop + plotH + 5);
    }

    ctx.strokeStyle = colors.grid;
    ctx.lineWidth = 1;
    ctx.strokeRect(padLeft + 0.5, padTop + 0.5, plotW - 1, plotH - 1);

    const activeIdx = hoverIdx ?? pinnedIdx;
    if (activeIdx !== null && activeIdx >= 0 && activeIdx < n) {
      const hx = Math.floor(toX(activeIdx)) + 0.5;
      ctx.save();
      ctx.strokeStyle = pinnedIdx === activeIdx ? colors.pinnedCrosshair : "#ffffff";
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(hx, padTop);
      ctx.lineTo(hx, padTop + plotH);
      ctx.stroke();
      ctx.restore();
    }
  }, [width, height, history, orderedSignals, colors, hoverIdx, pinnedIdx]);

  const idxFromClientX = (clientX: number): number | null => {
    const canvas = canvasRef.current;
    if (!canvas || history.length < 2) return null;
    const rect = canvas.getBoundingClientRect();
    const x = clientX - rect.left;
    const plotW = Math.max(10, width - padLeft - padRight);
    const frac = (x - padLeft) / plotW;
    if (frac < 0 || frac > 1) return null;
    return Math.max(0, Math.min(history.length - 1, Math.round(frac * (history.length - 1))));
  };

  const displayIdx = hoverIdx ?? pinnedIdx ?? Math.max(0, history.length - 1);
  const snap = history[displayIdx];
  const topWeights = useMemo(() => {
    if (!snap) return [];
    return orderedSignals
      .map((sig, i) => ({
        sig,
        w: snap.weights[sig.id] ?? 0,
        color: colors.stackColors[i % colors.stackColors.length],
      }))
      .filter((x) => x.w > 0.005)
      .slice(0, 6);
  }, [snap, orderedSignals, colors.stackColors]);

  return (
    <div class="chart-panel" ref={wrapRef}>
      <div class="chart-header">
        <div class="chart-title-group">
          <div class="chart-title-row">
            <span class="chart-title">{title}</span>
            <span class="chart-subtitle">Click any rebalance date to pin</span>
          </div>
          <div class="chart-legend">
            {snap && (
              <span class={`chart-date-readout mono ${pinnedIdx !== null ? "is-pinned" : ""}`}>
                {snap.date}
                {pinnedIdx !== null && hoverIdx === null ? " · pinned" : ""}
              </span>
            )}
            {topWeights.map((item) => (
              <span class="legend-item" key={item.sig.id}>
                <span class="legend-swatch" style={{ backgroundColor: item.color }} />
                <span class="legend-label">{item.sig.name}</span>
                <span class="legend-val mono">{fmtPct(item.w, 1)}</span>
              </span>
            ))}
          </div>
        </div>
        {pinnedIdx !== null && (
          <div class="chart-actions">
            <button type="button" class="ghost-btn chart-unpin-btn" onClick={() => setPinnedIdx(null)}>
              Clear pin
            </button>
          </div>
        )}
      </div>
      <canvas
        ref={canvasRef}
        class="chart-canvas chart-clickable"
        role="img"
        aria-label="Stacked area chart of signal weights over time"
        onMouseMove={(e) => setHoverIdx(idxFromClientX(e.clientX))}
        onMouseLeave={() => setHoverIdx(null)}
        onClick={(e) => {
          const idx = idxFromClientX(e.clientX);
          if (idx === null) return;
          setPinnedIdx((prev) => (prev === idx ? null : idx));
        }}
      />
    </div>
  );
}
