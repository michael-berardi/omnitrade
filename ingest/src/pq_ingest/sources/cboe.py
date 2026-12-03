"""CBOE public daily volatility and tail-risk index CSV ingester."""

from __future__ import annotations

import csv
import io
import math
from datetime import datetime
from pathlib import Path

from pq_ingest import config
from pq_ingest.errors import IngestError, ParseError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary


def parse_cboe_csv(payload: str, value_col: str, item: str) -> dict[str, float]:
    """Parse a CBOE daily index history CSV (MM/DD/YYYY dates) into ISO date -> float."""
    reader = csv.DictReader(io.StringIO(payload))
    if not reader.fieldnames:
        raise ParseError("missing CSV header", source="cboe", item=item)

    # Normalize column name lookup
    col_map = {c.strip().upper(): c for c in reader.fieldnames if c}
    date_key = col_map.get("DATE")
    val_key = col_map.get(value_col.upper())
    if not date_key or not val_key:
        raise ParseError(
            f"missing DATE or {value_col} column in {reader.fieldnames}",
            source="cboe",
            item=item,
        )

    points: dict[str, float] = {}
    for row in reader:
        d_raw = (row.get(date_key) or "").strip()
        v_raw = (row.get(val_key) or "").strip()
        if not d_raw or not v_raw:
            continue
        try:
            if "/" in d_raw:
                dt = datetime.strptime(d_raw, "%m/%d/%Y").date()
            else:
                dt = datetime.strptime(d_raw, "%Y-%m-%d").date()
            val = float(v_raw)
            if math.isfinite(val):
                points[dt.isoformat()] = val
        except ValueError:
            continue

    if not points:
        raise ParseError("parsed zero CBOE observations", source="cboe", item=item)
    return points


def ingest_cboe(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
) -> SourceSummary:
    """Fetch CBOE daily VIX, VIX9D, VIX3M, VVIX, and SKEW indices (lag = 1 business day)."""
    summary = SourceSummary(source="cboe", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    for sid, name, url, col in config.CBOE_FILES:
        try:
            res = client.get_text(url, use_cffi=False, source="cboe", item=sid)
            pts = parse_cboe_csv(res.text, col, sid)
            write_series_csv(
                series_dir / f"{sid}.csv",
                pts,
                merge_existing=True,
                start_date=start_date,
                end_date=end_date,
            )
            summary.succeeded += 1
            if res.from_cache:
                summary.cached += 1
            summary.meta_updates[sid] = {
                "name": name,
                "source": "cboe-cdn",
                "lag": 1,
            }
        except IngestError as exc:
            summary.failed += 1
            summary.errors.append(exc.format_short())
        except Exception as exc:
            summary.failed += 1
            summary.errors.append(f"UnexpectedError(cboe/{sid}): {type(exc).__name__}: {exc}")

    return summary
