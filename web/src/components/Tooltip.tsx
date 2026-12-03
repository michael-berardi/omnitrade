import { useState } from "preact/hooks";
import { METRICS } from "../glossary";

export interface MetricLabelProps {
  metricKey?: string;
  label?: string;
  short?: string;
  tooltip?: string;
  align?: "left" | "right";
}

export function MetricLabel({
  metricKey,
  label,
  short,
  tooltip,
  align = "left",
}: MetricLabelProps) {
  const [open, setOpen] = useState(false);
  const info = metricKey ? METRICS[metricKey] : undefined;
  const text = label ?? info?.label ?? metricKey ?? "";
  const sub = short !== undefined ? short : info?.short;
  const tip = tooltip ?? info?.tooltip ?? "";

  if (!tip) {
    return (
      <span class="metric-label-plain">
        {text}
        {sub ? <span class="metric-short"> ({sub})</span> : null}
      </span>
    );
  }

  return (
    <span
      class={`tip-wrap ${align === "right" ? "tip-align-right" : ""}`}
      onMouseEnter={() => setOpen(true)}
      onMouseLeave={() => setOpen(false)}
    >
      <span
        class="tip-trigger"
        tabIndex={0}
        role="button"
        aria-label={`${text}: ${tip}`}
        onFocus={() => setOpen(true)}
        onBlur={() => setOpen(false)}
        onKeyDown={(e) => {
          if (e.key === "Escape") setOpen(false);
        }}
      >
        <span class="tip-label">{text}</span>
        {sub ? <span class="metric-short"> {sub}</span> : null}
      </span>
      {open && (
        <span class="tip-bubble" role="tooltip">
          {tip}
        </span>
      )}
    </span>
  );
}
