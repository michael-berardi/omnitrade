"""Atomic CSV writers, incremental merging, metadata management, and pruning."""

from __future__ import annotations

import csv
import json
import math
import os
import re
from dataclasses import dataclass
from datetime import date
from pathlib import Path
from typing import Mapping

from pq_ingest.errors import ValidationError

DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")

PRICE_HEADER = ("date", "open", "high", "low", "close", "volume")
SERIES_HEADER = ("date", "value")


@dataclass(frozen=True)
class PriceRow:
    date: str
    open: float
    high: float
    low: float
    close: float
    volume: float


def validate_iso_date(d: str) -> str:
    if not DATE_RE.match(d):
        raise ValidationError(f"invalid ISO date: {d!r}")
    # Confirm calendar validity (e.g. rejects 2024-02-30)
    try:
        date.fromisoformat(d)
    except ValueError as exc:
        raise ValidationError(f"invalid calendar date: {d!r}") from exc
    return d


def _format_num(val: float) -> str:
    if not math.isfinite(val):
        raise ValidationError(f"non-finite numeric value: {val!r}")
    if val == 0.0:
        return "0"
    # Compact, deterministic precision without scientific-notation surprises for ordinary numbers
    return f"{val:.8g}" if abs(val) >= 1e9 or (0 < abs(val) < 1e-4) else f"{val:.6f}".rstrip("0").rstrip(".")


def _format_vol(val: float) -> str:
    if not math.isfinite(val) or val < 0:
        return "0"
    if abs(val - round(val)) < 1e-6:
        return str(int(round(val)))
    return f"{val:.4f}".rstrip("0").rstrip(".")


def read_price_csv(path: Path) -> dict[str, PriceRow]:
    """Read an existing price CSV into a date -> PriceRow map."""
    rows: dict[str, PriceRow] = {}
    if not path.exists():
        return rows
    with path.open("r", encoding="utf-8", newline="") as f:
        reader = csv.DictReader(f)
        for rec in reader:
            d = (rec.get("date") or "").strip()
            if not d or not DATE_RE.match(d):
                continue
            try:
                rows[d] = PriceRow(
                    date=d,
                    open=float(rec["open"]),
                    high=float(rec["high"]),
                    low=float(rec["low"]),
                    close=float(rec["close"]),
                    volume=float(rec["volume"]),
                )
            except (KeyError, ValueError, TypeError):
                continue
    return rows


def write_price_csv(
    path: Path,
    new_rows: list[PriceRow],
    *,
    merge_existing: bool = True,
    start_date: str | None = None,
    end_date: str | None = None,
) -> tuple[int, str | None, str | None]:
    """Atomically write/merge adjusted OHLCV rows sorted strictly ascending by date.

    Returns (row_count, first_date, last_date).
    """
    merged: dict[str, PriceRow] = read_price_csv(path) if merge_existing else {}
    for row in new_rows:
        d = validate_iso_date(row.date)
        if not all(math.isfinite(v) for v in (row.open, row.high, row.low, row.close)):
            continue
        if row.close <= 0:
            continue
        vol = row.volume if math.isfinite(row.volume) and row.volume >= 0 else 0.0
        merged[d] = PriceRow(
            date=d,
            open=row.open,
            high=row.high,
            low=row.low,
            close=row.close,
            volume=vol,
        )

    dates = sorted(merged.keys())
    if start_date:
        dates = [d for d in dates if d >= start_date]
    if end_date:
        dates = [d for d in dates if d <= end_date]

    if not dates:
        raise ValidationError(f"no valid price rows to write for {path.name}")

    path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = path.with_suffix(f".{os.getpid()}.tmp")
    try:
        with tmp_path.open("w", encoding="utf-8", newline="") as f:
            writer = csv.writer(f, lineterminator="\n")
            writer.writerow(PRICE_HEADER)
            for d in dates:
                r = merged[d]
                writer.writerow(
                    [
                        r.date,
                        _format_num(r.open),
                        _format_num(r.high),
                        _format_num(r.low),
                        _format_num(r.close),
                        _format_vol(r.volume),
                    ]
                )
        os.replace(tmp_path, path)
    finally:
        if tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass

    return len(dates), dates[0], dates[-1]


def read_series_csv(path: Path) -> dict[str, float]:
    """Read an existing series CSV into a date -> float map."""
    rows: dict[str, float] = {}
    if not path.exists():
        return rows
    with path.open("r", encoding="utf-8", newline="") as f:
        reader = csv.DictReader(f)
        for rec in reader:
            d = (rec.get("date") or "").strip()
            v = (rec.get("value") or "").strip()
            if not d or not DATE_RE.match(d) or not v:
                continue
            try:
                fv = float(v)
                if math.isfinite(fv):
                    rows[d] = fv
            except ValueError:
                continue
    return rows


def write_series_csv(
    path: Path,
    new_points: Mapping[str, float],
    *,
    merge_existing: bool = True,
    start_date: str | None = None,
    end_date: str | None = None,
) -> tuple[int, str | None, str | None]:
    """Atomically write/merge a date,value series CSV sorted strictly ascending by date.

    Returns (row_count, first_date, last_date).
    """
    merged: dict[str, float] = read_series_csv(path) if merge_existing else {}
    for raw_d, val in new_points.items():
        d = validate_iso_date(raw_d)
        if not isinstance(val, (int, float)) or not math.isfinite(float(val)):
            continue
        merged[d] = float(val)

    dates = sorted(merged.keys())
    if start_date:
        dates = [d for d in dates if d >= start_date]
    if end_date:
        dates = [d for d in dates if d <= end_date]

    if not dates:
        raise ValidationError(f"no valid series points to write for {path.name}")

    path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = path.with_suffix(f".{os.getpid()}.tmp")
    try:
        with tmp_path.open("w", encoding="utf-8", newline="") as f:
            writer = csv.writer(f, lineterminator="\n")
            writer.writerow(SERIES_HEADER)
            for d in dates:
                writer.writerow([d, _format_num(merged[d])])
        os.replace(tmp_path, path)
    finally:
        if tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass

    return len(dates), dates[0], dates[-1]


def load_meta(meta_path: Path) -> dict[str, dict[str, object]]:
    if not meta_path.exists():
        return {}
    try:
        data = json.loads(meta_path.read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except (OSError, json.JSONDecodeError):
        return {}


def save_meta(meta_path: Path, meta: Mapping[str, Mapping[str, object]]) -> None:
    """Atomically write sorted _meta.json matching CONTRACT.md schema."""
    for sid, entry in meta.items():
        if "name" not in entry or "source" not in entry or "lag" not in entry:
            raise ValidationError(f"_meta.json entry {sid!r} missing required name/source/lag fields")
        lag = entry["lag"]
        if not isinstance(lag, int) or isinstance(lag, bool) or lag < 0:
            raise ValidationError(f"_meta.json entry {sid!r} has invalid lag: {lag!r}")

    ordered = {k: dict(meta[k]) for k in sorted(meta.keys())}
    meta_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = meta_path.with_suffix(f".{os.getpid()}.tmp")
    try:
        tmp_path.write_text(json.dumps(ordered, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        os.replace(tmp_path, meta_path)
    finally:
        if tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass


def prune_unconfigured(
    out_dir: Path,
    configured_prices: set[str],
    configured_series: set[str],
) -> tuple[list[str], list[str]]:
    """Remove price and series files (and _meta.json entries) no longer configured."""
    removed_prices: list[str] = []
    removed_series: list[str] = []

    prices_dir = out_dir / "prices"
    if prices_dir.exists():
        for csv_path in sorted(prices_dir.glob("*.csv")):
            sym = csv_path.stem
            if sym not in configured_prices:
                csv_path.unlink()
                removed_prices.append(sym)

    series_dir = out_dir / "series"
    if series_dir.exists():
        for csv_path in sorted(series_dir.glob("*.csv")):
            sid = csv_path.stem
            if sid not in configured_series:
                csv_path.unlink()
                removed_series.append(sid)

        meta_path = series_dir / "_meta.json"
        if meta_path.exists():
            meta = load_meta(meta_path)
            pruned_meta = {k: v for k, v in meta.items() if k in configured_series}
            if len(pruned_meta) != len(meta):
                save_meta(meta_path, pruned_meta)

    return removed_prices, removed_series
