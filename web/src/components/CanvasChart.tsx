import { useEffect, useRef, useState } from "preact/hooks";
import type { PaletteMode } from "../types";
import { CHART_PALETTES } from "../theme";
import { isFiniteNum } from "../format";

export interface ChartSeries {
  id: string;
  label: string;
  values: (number | null)[];
  color: string;
  fillColor?: string;
  axis?: "right" | "left";
  kind?: "line" | "area" | "bars";
  lineWidth?: number;
  dashed?: boolean;
  formatValue?: (v: number) => string;
}

export interface CanvasChartProps {
  title: string;
  subtitle?: string;
  dates: string[];
  series: ChartSeries[];
  palette: PaletteMode;
  height: number;
  logScale?: boolean;
  splitDate?: string;
  zeroLine?: boolean;
  yDomain?: [number, number];
  yFormat?: (v: number) => string;
  leftYFormat?: (v: number) => string;
  hoverIndex?: number | null;
  onHoverIndex?: (idx: number | null) => void;
  pinnedIndex?: number | null;
  onPinIndex?: (idx: number | null) => void;
  rightSlot?: preact.ComponentChildren;
  ariaLabel?: string;
  compact?: boolean;
}

function niceTicks(min: number, max: number, count: number): number[] {
  if (!Number.isFinite(min) || !Number.isFinite(max) || max <= min) {
    return [min || 0];
  }
  const range = max - min;
  const rough = range / Math.max(1, count);
  const pow10 = Math.pow(10, Math.floor(Math.log10(rough)));
  const norm = rough / pow10;
  let step: number;
  if (norm <= 1.2) step = 1 * pow10;
  else if (norm <= 2.5) step = 2 * pow10;
  else if (norm <= 5.5) step = 5 * pow10;
  else step = 10 * pow10;

  const start = Math.ceil(min / step) * step;
  const ticks: number[] = [];
  for (let v = start; v <= max + step * 1e-6; v += step) {
    ticks.push(Math.abs(v) < 1e-12 ? 0 : v);
    if (ticks.length > 12) break;
  }
  return ticks;
}

function formatAxisDate(iso: string): string {
  if (!iso || iso.length < 7) return iso || "";
  const months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
  const y = iso.slice(2, 4);
  const m = parseInt(iso.slice(5, 7), 10) - 1;
  return `${months[m] ?? iso.slice(5, 7)} '${y}`;
}

export function CanvasChart({
  title,
  subtitle,
  dates,
  series,
  palette,
  height,
  logScale = false,
  splitDate,
  zeroLine = false,
  yDomain,
  yFormat = (v) => v.toFixed(2),
  leftYFormat = (v) => v.toFixed(1),
  hoverIndex,
  onHoverIndex,
  pinnedIndex,
  onPinIndex,
  rightSlot,
  ariaLabel,
  compact = false,
}: CanvasChartProps) {
  const wrapRef = useRef<HTMLDivElement>(null);
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const [width, setWidth] = useState(320);
  const [localHover, setLocalHover] = useState<number | null>(null);
  const [localPinned, setLocalPinned] = useState<number | null>(null);

  const activeHover = hoverIndex !== undefined ? hoverIndex : localHover;
  const setHover = onHoverIndex ?? setLocalHover;
  const activePinned = pinnedIndex !== undefined ? pinnedIndex : localPinned;
  const setPinned = onPinIndex ?? setLocalPinned;

  const hasLeftAxis = series.some((s) => s.axis === "left");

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

  const padLeft = hasLeftAxis ? 46 : 12;
  const padRight = compact ? 48 : 56;
  const padTop = 10;
  const padBottom = compact ? 18 : 22;

  const inspectedIdx =
    activeHover !== null && activeHover >= 0 && activeHover < dates.length
      ? activeHover
      : activePinned !== null && activePinned >= 0 && activePinned < dates.length
      ? activePinned
      : null;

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

    const colors = CHART_PALETTES[palette];
    ctx.fillStyle = colors.bg;
    ctx.fillRect(0, 0, width, height);

    const plotW = Math.max(10, width - padLeft - padRight);
    const plotH = Math.max(10, height - padTop - padBottom);
    const n = dates.length;
    if (n < 2) {
      ctx.fillStyle = colors.axisText;
      ctx.font = '11px "SF Mono", ui-monospace, Menlo, monospace';
      ctx.textAlign = "center";
      ctx.fillText("No data in selected range", width / 2, height / 2);
      return;
    }

    const toX = (i: number) => padLeft + (i / Math.max(1, n - 1)) * plotW;

    const computeBounds = (axis: "right" | "left", useLog: boolean): [number, number] => {
      if (axis === "right" && yDomain) return yDomain;
      let mn = Infinity;
      let mx = -Infinity;
      for (const s of series) {
        if ((s.axis ?? "right") !== axis) continue;
        for (const raw of s.values) {
          if (!isFiniteNum(raw)) continue;
          const v = useLog ? Math.log(Math.max(raw, 1e-4)) : raw;
          if (v < mn) mn = v;
          if (v > mx) mx = v;
        }
      }
      if (!Number.isFinite(mn) || !Number.isFinite(mx)) return [-1, 1];
      if (Math.abs(mx - mn) < 1e-9) {
        mn -= 0.5;
        mx += 0.5;
      } else {
        const pad = (mx - mn) * 0.08;
        mn -= pad;
        mx += pad;
      }
      return [mn, mx];
    };

    const [rMin, rMax] = computeBounds("right", logScale);
    const [lMin, lMax] = hasLeftAxis ? computeBounds("left", false) : [-1, 1];

    const toYR = (raw: number) => {
      const v = logScale ? Math.log(Math.max(raw, 1e-4)) : raw;
      return padTop + ((rMax - v) / Math.max(1e-9, rMax - rMin)) * plotH;
    };
    const toYL = (v: number) =>
      padTop + ((lMax - v) / Math.max(1e-9, lMax - lMin)) * plotH;

    // Horizontal gridlines (right axis)
    const tickCount = Math.max(2, Math.floor(plotH / 42));
    const rTicks = logScale
      ? niceTicks(Math.exp(rMin), Math.exp(rMax), tickCount)
      : niceTicks(rMin, rMax, tickCount);

    ctx.font = '10px "SF Mono", ui-monospace, Menlo, monospace';
    ctx.textBaseline = "middle";

    for (const tv of rTicks) {
      const y = Math.floor(toYR(tv)) + 0.5;
      if (y < padTop - 2 || y > padTop + plotH + 2) continue;
      ctx.strokeStyle = colors.grid;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(padLeft, y);
      ctx.lineTo(padLeft + plotW, y);
      ctx.stroke();

      ctx.fillStyle = colors.axisText;
      ctx.textAlign = "left";
      ctx.fillText(yFormat(tv), padLeft + plotW + 6, y);
    }

    if (hasLeftAxis) {
      const lTicks = niceTicks(lMin, lMax, Math.max(2, Math.floor(plotH / 52)));
      for (const tv of lTicks) {
        const y = Math.floor(toYL(tv)) + 0.5;
        if (y < padTop - 2 || y > padTop + plotH + 2) continue;
        ctx.fillStyle = colors.axisText;
        ctx.textAlign = "right";
        ctx.fillText(leftYFormat(tv), padLeft - 6, y);
      }
    }

    // X-axis date ticks
    const xTickCount = Math.max(2, Math.min(7, Math.floor(plotW / 110)));
    ctx.textAlign = "center";
    ctx.textBaseline = "top";
    for (let k = 0; k <= xTickCount; k++) {
      const idx = Math.round((k / xTickCount) * (n - 1));
      const x = Math.floor(toX(idx)) + 0.5;
      ctx.strokeStyle = colors.grid;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(x, padTop);
      ctx.lineTo(x, padTop + plotH);
      ctx.stroke();

      ctx.fillStyle = colors.axisText;
      ctx.fillText(formatAxisDate(dates[idx]), x, padTop + plotH + 5);
    }

    // Zero reference line
    if (zeroLine && !logScale && rMin <= 0 && rMax >= 0) {
      const zy = Math.floor(toYR(0)) + 0.5;
      ctx.strokeStyle = colors.zeroLine;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(padLeft, zy);
      ctx.lineTo(padLeft + plotW, zy);
      ctx.stroke();
    }

    // IS / OOS split line
    if (splitDate) {
      const sIdx = dates.findIndex((d) => d >= splitDate);
      if (sIdx > 0 && sIdx < n - 1) {
        const sx = Math.floor(toX(sIdx)) + 0.5;
        ctx.save();
        ctx.strokeStyle = colors.split;
        ctx.lineWidth = 1;
        ctx.setLineDash([4, 4]);
        ctx.beginPath();
        ctx.moveTo(sx, padTop);
        ctx.lineTo(sx, padTop + plotH);
        ctx.stroke();
        ctx.setLineDash([]);
        ctx.fillStyle = colors.split;
        ctx.font = '600 9px "SF Mono", ui-monospace, Menlo, monospace';
        ctx.textAlign = "left";
        ctx.textBaseline = "top";
        ctx.fillText("OOS →", sx + 5, padTop + 4);
        ctx.restore();
      }
    }

    // Clip plot area
    ctx.save();
    ctx.beginPath();
    ctx.rect(padLeft, padTop, plotW, plotH);
    ctx.clip();

    // Draw series
    for (const s of series) {
      const yFn = (s.axis ?? "right") === "left" ? toYL : toYR;
      if (s.kind === "bars") {
        const baseY = yFn(0);
        const barW = Math.max(1, plotW / n);
        for (let i = 0; i < n; i++) {
          const v = s.values[i];
          if (!isFiniteNum(v)) continue;
          const x = toX(i);
          const y = yFn(v);
          ctx.fillStyle = v >= 0 ? colors.pos : colors.neg;
          ctx.fillRect(x - barW * 0.45, Math.min(y, baseY), Math.max(1, barW * 0.9), Math.max(1, Math.abs(baseY - y)));
        }
        continue;
      }

      if (s.kind === "area") {
        const baseY = zeroLine && !logScale ? yFn(0) : padTop + plotH;
        ctx.beginPath();
        let started = false;
        let firstX = padLeft;
        let lastX = padLeft;
        for (let i = 0; i < n; i++) {
          const v = s.values[i];
          if (!isFiniteNum(v)) {
            if (started) {
              ctx.lineTo(lastX, baseY);
              ctx.lineTo(firstX, baseY);
              ctx.closePath();
              ctx.fillStyle = s.fillColor ?? colors.negFill;
              ctx.fill();
              ctx.beginPath();
              started = false;
            }
            continue;
          }
          const x = toX(i);
          const y = yFn(v);
          if (!started) {
            firstX = x;
            ctx.moveTo(x, y);
            started = true;
          } else {
            ctx.lineTo(x, y);
          }
          lastX = x;
        }
        if (started) {
          ctx.lineTo(lastX, baseY);
          ctx.lineTo(firstX, baseY);
          ctx.closePath();
          ctx.fillStyle = s.fillColor ?? colors.negFill;
          ctx.fill();
        }
      }

      // Stroke line
      ctx.beginPath();
      ctx.strokeStyle = s.color;
      ctx.lineWidth = s.lineWidth ?? 1.6;
      if (s.dashed) ctx.setLineDash([4, 3]);
      else ctx.setLineDash([]);
      let drawing = false;
      for (let i = 0; i < n; i++) {
        const v = s.values[i];
        if (!isFiniteNum(v)) {
          drawing = false;
          continue;
        }
        const x = toX(i);
        const y = yFn(v);
        if (!drawing) {
          ctx.moveTo(x, y);
          drawing = true;
        } else {
          ctx.lineTo(x, y);
        }
      }
      ctx.stroke();
      ctx.setLineDash([]);
    }

    ctx.restore();

    // Plot border hairline
    ctx.strokeStyle = colors.grid;
    ctx.lineWidth = 1;
    ctx.strokeRect(padLeft + 0.5, padTop + 0.5, plotW - 1, plotH - 1);

    // Draw crosshair for pinned or hovered index
    const drawMarker = (idx: number, isPinned: boolean) => {
      const hx = Math.floor(toX(idx)) + 0.5;
      ctx.save();
      ctx.strokeStyle = isPinned ? colors.pinnedCrosshair : colors.crosshair;
      ctx.lineWidth = isPinned ? 1.5 : 1;
      if (!isPinned) ctx.setLineDash([2, 2]);
      ctx.beginPath();
      ctx.moveTo(hx, padTop);
      ctx.lineTo(hx, padTop + plotH);
      ctx.stroke();
      ctx.setLineDash([]);

      for (const s of series) {
        if (s.kind === "bars") continue;
        const v = s.values[idx];
        if (!isFiniteNum(v)) continue;
        const yFn = (s.axis ?? "right") === "left" ? toYL : toYR;
        const hy = yFn(v);
        if (hy < padTop || hy > padTop + plotH) continue;
        ctx.fillStyle = s.color;
        ctx.beginPath();
        ctx.arc(hx, hy, isPinned ? 4 : 3, 0, Math.PI * 2);
        ctx.fill();
        if (isPinned) {
          ctx.strokeStyle = colors.bg;
          ctx.lineWidth = 1.5;
          ctx.stroke();
        }
      }

      const dateStr = dates[idx];
      ctx.font = '600 10px "SF Mono", ui-monospace, Menlo, monospace';
      const tw = ctx.measureText(dateStr).width + 10;
      const bx = Math.max(padLeft, Math.min(padLeft + plotW - tw, hx - tw / 2));
      ctx.fillStyle = isPinned ? "#282348" : "#1c1c2c";
      ctx.fillRect(bx, padTop + plotH + 2, tw, 16);
      ctx.strokeStyle = isPinned ? colors.pinnedCrosshair : "#34334d";
      ctx.strokeRect(bx + 0.5, padTop + plotH + 2.5, tw - 1, 15);
      ctx.fillStyle = "#f2f1fa";
      ctx.textAlign = "center";
      ctx.textBaseline = "middle";
      ctx.fillText(dateStr, bx + tw / 2, padTop + plotH + 10);
      ctx.restore();
    };

    if (activePinned !== null && activePinned >= 0 && activePinned < n) {
      drawMarker(activePinned, true);
    }
    if (
      activeHover !== null &&
      activeHover >= 0 &&
      activeHover < n &&
      activeHover !== activePinned
    ) {
      drawMarker(activeHover, false);
    }
  }, [
    width,
    height,
    dates,
    series,
    palette,
    logScale,
    splitDate,
    zeroLine,
    yDomain,
    yFormat,
    leftYFormat,
    activeHover,
    activePinned,
    hasLeftAxis,
    padLeft,
    padRight,
    padBottom,
  ]);

  const idxFromClientX = (clientX: number): number | null => {
    const canvas = canvasRef.current;
    if (!canvas || dates.length < 2) return null;
    const rect = canvas.getBoundingClientRect();
    const x = clientX - rect.left;
    const plotW = Math.max(10, width - padLeft - padRight);
    const frac = (x - padLeft) / plotW;
    if (frac < 0 || frac > 1) return null;
    return Math.max(0, Math.min(dates.length - 1, Math.round(frac * (dates.length - 1))));
  };

  const handleMouseMove = (e: MouseEvent) => {
    setHover(idxFromClientX(e.clientX));
  };

  const handleClick = (e: MouseEvent) => {
    const idx = idxFromClientX(e.clientX);
    if (idx === null) return;
    if (activePinned === idx) setPinned(null);
    else setPinned(idx);
  };

  const displayIdx = inspectedIdx !== null ? inspectedIdx : dates.length - 1;

  return (
    <div class={`chart-panel ${compact ? "chart-panel-compact" : ""}`} ref={wrapRef}>
      <div class="chart-header">
        <div class="chart-title-group">
          <div class="chart-title-row">
            <span class="chart-title">{title}</span>
            {subtitle && <span class="chart-subtitle">{subtitle}</span>}
          </div>
          <div class="chart-legend">
            {dates.length > 0 && (
              <span class={`chart-date-readout mono ${activePinned !== null ? "is-pinned" : ""}`}>
                {dates[displayIdx]}
                {activePinned !== null && activeHover === null ? " · pinned" : ""}
              </span>
            )}
            {series.map((s) => {
              const v = s.values[displayIdx];
              const formatted = isFiniteNum(v)
                ? (s.formatValue ?? yFormat)(v)
                : "—";
              return (
                <span class="legend-item" key={s.id}>
                  <span class="legend-swatch" style={{ backgroundColor: s.color }} />
                  <span class="legend-label">{s.label}</span>
                  <span class="legend-val mono">{formatted}</span>
                </span>
              );
            })}
          </div>
        </div>
        <div class="chart-actions">
          {activePinned !== null && (
            <button
              type="button"
              class="ghost-btn chart-unpin-btn"
              onClick={() => setPinned(null)}
              title="Unpin inspected date"
            >
              Clear pin
            </button>
          )}
          {rightSlot}
        </div>
      </div>
      <canvas
        ref={canvasRef}
        class="chart-canvas chart-clickable"
        role="img"
        aria-label={ariaLabel ?? `${title}. Click any point to inspect that date's values.`}
        onMouseMove={handleMouseMove}
        onMouseLeave={() => setHover(null)}
        onClick={handleClick}
      />
    </div>
  );
}
