import type { PaletteMode } from "./types";

export interface ChartPalette {
  bg: string;
  grid: string;
  axisText: string;
  crosshair: string;
  pinnedCrosshair: string;
  accent: string;
  accentFill: string;
  pos: string;
  posFill: string;
  neg: string;
  negFill: string;
  bench: string;
  benchFill: string;
  split: string;
  zeroLine: string;
  stackColors: string[];
}

export const CHART_PALETTES: Record<PaletteMode, ChartPalette> = {
  default: {
    bg: "#12121c",
    grid: "#1f1f30",
    axisText: "#807f99",
    crosshair: "#5b587a",
    pinnedCrosshair: "#8b7cf6",
    accent: "#8b7cf6",
    accentFill: "rgba(139, 124, 246, 0.16)",
    pos: "#2dc47c",
    posFill: "rgba(45, 196, 124, 0.16)",
    neg: "#e85d68",
    negFill: "rgba(232, 93, 104, 0.18)",
    bench: "#7c7d96",
    benchFill: "rgba(124, 125, 150, 0.10)",
    split: "#d8a64e",
    zeroLine: "#2d2c44",
    stackColors: [
      "#8b7cf6",
      "#5b9bf8",
      "#2dc47c",
      "#36b8c4",
      "#d8a64e",
      "#e8788a",
      "#a88bfa",
      "#4f7de8",
      "#45a87a",
      "#c98a5b",
      "#7e8ec9",
      "#6b7294",
    ],
  },
  colorblind: {
    bg: "#12121c",
    grid: "#1f1f30",
    axisText: "#807f99",
    crosshair: "#5b587a",
    pinnedCrosshair: "#a596ff",
    accent: "#a596ff",
    accentFill: "rgba(165, 150, 255, 0.16)",
    pos: "#3898ff",
    posFill: "rgba(56, 152, 255, 0.18)",
    neg: "#f58231",
    negFill: "rgba(245, 130, 49, 0.20)",
    bench: "#8c8ea6",
    benchFill: "rgba(140, 142, 166, 0.10)",
    split: "#e5c05b",
    zeroLine: "#2d2c44",
    stackColors: [
      "#3898ff",
      "#f58231",
      "#a596ff",
      "#56c2d6",
      "#e5c05b",
      "#d87ab8",
      "#6ea8ff",
      "#e09b52",
      "#7d8de8",
      "#94a3b8",
      "#4bb4a8",
      "#c48262",
    ],
  },
};

export function heatCellStyle(
  value: number | null,
  maxAbs: number,
  palette: PaletteMode
): { backgroundColor: string; color: string } {
  if (value === null || !Number.isFinite(value)) {
    return { backgroundColor: "transparent", color: "var(--text-muted)" };
  }
  const intensity = Math.min(1, Math.abs(value) / Math.max(maxAbs, 1e-6));
  const alpha = 0.08 + intensity * 0.42;
  const isPos = value >= 0;
  let rgb: string;
  if (palette === "colorblind") {
    rgb = isPos ? "56, 152, 255" : "245, 130, 49";
  } else {
    rgb = isPos ? "45, 196, 124" : "232, 93, 104";
  }
  const textColor = intensity > 0.55 ? "#f5f4fb" : "var(--text-primary)";
  return {
    backgroundColor: `rgba(${rgb}, ${alpha.toFixed(3)})`,
    color: textColor,
  };
}
