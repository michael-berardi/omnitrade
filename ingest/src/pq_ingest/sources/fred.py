"""FRED public CSV macro, credit, liquidity, and labor series ingester."""

from __future__ import annotations

import csv
import io
import math
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

from pq_ingest import config
from pq_ingest.errors import IngestError, ParseError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary


def parse_fred_csv(payload: str, fred_id: str) -> dict[str, float]:
    """Parse FRED fredgraph.csv text into date -> float mapping."""
    if not payload or payload.lstrip().startswith("<"):
        raise ParseError("received HTML or empty response instead of CSV", source="fred", item=fred_id)

    reader = csv.reader(io.StringIO(payload))
    header = next(reader, None)
    if not header or len(header) < 2:
        raise ParseError("missing CSV header", source="fred", item=fred_id)

    points: dict[str, float] = {}
    for row in reader:
        if len(row) < 2:
            continue
        d_str = row[0].strip()
        v_str = row[1].strip()
        if not d_str or not v_str or v_str == ".":
            continue
        try:
            val = float(v_str)
            if math.isfinite(val):
                points[d_str] = val
        except ValueError:
            continue

    if not points:
        raise ParseError("zero valid observations in FRED CSV", source="fred", item=fred_id)
    return points


def ingest_fred(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
    *,
    series: tuple[tuple[str, str, int], ...] | None = None,
    workers: int = 4,
) -> SourceSummary:
    """Fetch public FRED CSV series with explicit publication lags."""
    summary = SourceSummary(source="fred", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    def _fetch_one(fred_id: str, name: str, lag: int) -> tuple[str, str, int, bool, str | None]:
        sid = f"fred_{fred_id}"
        url = f"https://fred.stlouisfed.org/graph/fredgraph.csv?id={fred_id}&cosd={start_date}"
        try:
            res = client.get_text(url, source="fred", item=fred_id)
            pts = parse_fred_csv(res.text, fred_id)
            write_series_csv(
                series_dir / f"{sid}.csv",
                pts,
                merge_existing=True,
                start_date=start_date,
                end_date=end_date,
            )
            return sid, name, lag, res.from_cache, None
        except IngestError as exc:
            return sid, name, lag, False, exc.format_short()
        except Exception as exc:
            return sid, name, lag, False, f"UnexpectedError(fred/{fred_id}): {type(exc).__name__}: {exc}"

    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        futures = [pool.submit(_fetch_one, fid, name, lag) for fid, name, lag in (series if series is not None else config.FRED_SERIES)]
        for fut in as_completed(futures):
            sid, name, lag, from_cache, err = fut.result()
            if err is not None:
                summary.failed += 1
                summary.errors.append(err)
            else:
                summary.succeeded += 1
                if from_cache:
                    summary.cached += 1
                summary.meta_updates[sid] = {
                    "name": f"FRED: {name}",
                    "source": "fred",
                    "lag": lag,
                }

    return summary
