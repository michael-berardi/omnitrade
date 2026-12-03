import { useEffect, useRef, useState } from "preact/hooks";
import type { PaletteMode } from "../types";
import { CHART_PALETTES } from "../theme";
import { fmtUsd } from "../format";

export interface CapacityChartProps {
  edgeBps: number;
  advUsd: number;
  dailyVol: number;
  impactK?: number;
  optimalUsd: number;
  capacityUsd: number;
  userSizeUsd?: number;
  palette: PaletteMode;
  height?: number;
}

export function CapacityChart({
  edgeBps,
  advUsd,
  dailyVol,
  impactK = 1.0,
  optimalUsd,
  capacityUsd,
  userSizeUsd = 0,
  palette,
  height = 175,
}: CapacityChartProps) {
  const wrapRef = useRef<HTMLDivElement>(null);
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const [width, setWidth] = useState(320);
  const [hoverQ, setHoverQ] = useState<number | null>(null);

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

  const edgeDec = Math.max(0, edgeBps / 1e4);
  const kVol = Math.max(1e-6, impactK * dailyVol);
  const maxQ = Math.max(capacityUsd * 1.15, optimalUsd * 2.2, userSizeUsd * 1.2, 100_000);

  const profitAt = (q: number): number => {
    if (q <= 0 || edgeDec <= 0) return 0;
    const impact = kVol * Math.sqrt(q / Math.max(1, advUsd));
    return q * (edgeDec - impact);
  };

  const peakProfit = Math.max(1, profitAt(optimalUsd));

  const padLeft = 12;
  const padRight = 56;
  const padTop = 18;
  const padBottom = 24;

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

    if (edgeDec <= 0 || capacityUsd <= 0) {
      ctx.fillStyle = colors.axisText;
      ctx.font = '12px system-ui, -apple-system, sans-serif';
      ctx.textAlign = "center";
      ctx.fillText("No positive net edge at current cost", width / 2, height / 2);
      return;
    }

    const minY = Math.min(-peakProfit * 0.22, profitAt(maxQ));
    const maxY = peakProfit * 1.18;

    const toX = (q: number) => padLeft + (q / maxQ) * plotW;
    const toY = (p: number) => padTop + ((maxY - p) / Math.max(1e-9, maxY - minY)) * plotH;

    // Horizontal grid & right-axis labels
    const yTicks = [0, peakProfit * 0.5, peakProfit];
    ctx.font = '10px "SF Mono", ui-monospace, Menlo, monospace';
    ctx.textAlign = "left";
    ctx.textBaseline = "middle";
    for (const v of yTicks) {
      const y = Math.floor(toY(v)) + 0.5;
      ctx.strokeStyle = v === 0 ? colors.zeroLine : colors.grid;
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(padLeft, y);
      ctx.lineTo(padLeft + plotW, y);
      ctx.stroke();
      ctx.fillStyle = colors.axisText;
      ctx.fillText(fmtUsd(v), padLeft + plotW + 6, y);
    }

    // X-axis ticks
    ctx.textAlign = "center";
    ctx.textBaseline = "top";
    for (let i = 0; i <= 4; i++) {
      const q = (maxQ * i) / 4;
      const x = toX(q);
      ctx.fillStyle = colors.axisText;
      ctx.fillText(fmtUsd(q), x, padTop + plotH + 6);
    }

    // Fill area under positive profit portion (0 .. capacityUsd)
    const steps = 120;
    const zeroY = toY(0);
    ctx.beginPath();
    ctx.moveTo(toX(0), zeroY);
    for (let i = 0; i <= steps; i++) {
      const q = (Math.min(capacityUsd, maxQ) * i) / steps;
      ctx.lineTo(toX(q), toY(profitAt(q)));
    }
    ctx.lineTo(toX(Math.min(capacityUsd, maxQ)), zeroY);
    ctx.closePath();
    ctx.fillStyle = colors.accentFill;
    ctx.fill();

    // Curve stroke
    ctx.beginPath();
    ctx.strokeStyle = colors.accent;
    ctx.lineWidth = 2;
    for (let i = 0; i <= steps; i++) {
      const q = (maxQ * i) / steps;
      const x = toX(q);
      const y = toY(profitAt(q));
      if (i === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    }
    ctx.stroke();

    // Optimal Q* marker
    const ox = toX(optimalUsd);
    const oy = toY(profitAt(optimalUsd));
    ctx.save();
    ctx.strokeStyle = colors.pos;
    ctx.setLineDash([3, 3]);
    ctx.beginPath();
    ctx.moveTo(ox, oy);
    ctx.lineTo(ox, zeroY);
    ctx.stroke();
    ctx.setLineDash([]);
    ctx.fillStyle = colors.pos;
    ctx.beginPath();
    ctx.arc(ox, oy, 4.5, 0, Math.PI * 2);
    ctx.fill();
    ctx.font = '600 10px system-ui, -apple-system, sans-serif';
    ctx.textAlign = ox > padLeft + plotW * 0.72 ? "right" : "left";
    ctx.textBaseline = "bottom";
    ctx.fillText(
      `Best ${fmtUsd(optimalUsd)}`,
      ox + (ox > padLeft + plotW * 0.72 ? -7 : 7),
      Math.max(padTop + 10, oy - 4)
    );
    ctx.restore();

    // Break-even Q_be marker
    if (capacityUsd <= maxQ) {
      const bx = toX(capacityUsd);
      ctx.save();
      ctx.fillStyle = colors.neg;
      ctx.beginPath();
      ctx.arc(bx, zeroY, 4, 0, Math.PI * 2);
      ctx.fill();
      ctx.font = '600 10px system-ui, -apple-system, sans-serif';
      ctx.textAlign = "right";
      ctx.textBaseline = "bottom";
      ctx.fillText(`Break-even ${fmtUsd(capacityUsd)}`, bx - 6, zeroY - 5);
      ctx.restore();
    }

    // User's AUM size marker if within range
    if (userSizeUsd > 0 && userSizeUsd <= maxQ) {
      const ux = toX(userSizeUsd);
      const uy = toY(profitAt(userSizeUsd));
      ctx.save();
      ctx.fillStyle = colors.split;
      ctx.beginPath();
      ctx.arc(ux, uy, 4, 0, Math.PI * 2);
      ctx.fill();
      ctx.restore();
    }

    // Hover crosshair
    if (hoverQ !== null && hoverQ >= 0 && hoverQ <= maxQ) {
      const hx = toX(hoverQ);
      const hy = toY(profitAt(hoverQ));
      ctx.save();
      ctx.strokeStyle = colors.crosshair;
      ctx.setLineDash([2, 2]);
      ctx.beginPath();
      ctx.moveTo(hx, padTop);
      ctx.lineTo(hx, padTop + plotH);
      ctx.stroke();
      ctx.setLineDash([]);
      ctx.fillStyle = "#f4f3ff";
      ctx.beginPath();
      ctx.arc(hx, hy, 3.5, 0, Math.PI * 2);
      ctx.fill();
      ctx.restore();
    }

    // Border
    ctx.strokeStyle = colors.grid;
    ctx.lineWidth = 1;
    ctx.strokeRect(padLeft + 0.5, padTop + 0.5, plotW - 1, plotH - 1);
  }, [width, height, edgeDec, advUsd, dailyVol, impactK, optimalUsd, capacityUsd, userSizeUsd, palette, hoverQ, maxQ, peakProfit]);

  const handleMove = (e: MouseEvent) => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const rect = canvas.getBoundingClientRect();
    const x = e.clientX - rect.left;
    const plotW = Math.max(10, width - padLeft - padRight);
    const frac = (x - padLeft) / plotW;
    if (frac < 0 || frac > 1) {
      setHoverQ(null);
      return;
    }
    setHoverQ(frac * maxQ);
  };

  const readoutQ = hoverQ ?? optimalUsd;
  const readoutProfit = profitAt(readoutQ);

  return (
    <div class="capacity-chart-wrap" ref={wrapRef}>
      <div class="chart-mini-bar">
        <span class="chart-mini-title">Expected profit vs position size</span>
        <span class="chart-mini-readout mono">
          Size {fmtUsd(readoutQ)} → {fmtUsd(readoutProfit, true)}/trade
        </span>
      </div>
      <canvas
        ref={canvasRef}
        class="chart-canvas"
        role="img"
        aria-label="Capacity curve showing expected dollar profit per trade versus position size"
        onMouseMove={handleMove}
        onMouseLeave={() => setHoverQ(null)}
      />
    </div>
  );
}
