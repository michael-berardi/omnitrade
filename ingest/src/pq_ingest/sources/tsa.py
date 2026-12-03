"""TSA daily US airport checkpoint passenger throughput ingester."""

from __future__ import annotations

import re
from datetime import date, datetime
from pathlib import Path

from pq_ingest.errors import IngestError, ParseError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary

ROW_RE = re.compile(r"<tr[^>]*>(.*?)</tr>", re.IGNORECASE | re.DOTALL)
CELL_RE = re.compile(r"<t[dh][^>]*>(.*?)</t[dh]>", re.IGNORECASE | re.DOTALL)
TAG_RE = re.compile(r"<[^>]+>")


def parse_tsa_html(html: str) -> dict[str, float]:
    """Parse TSA passenger-volumes HTML table into ISO date -> passenger count."""
    points: dict[str, float] = {}
    for row_html in ROW_RE.findall(html):
        cells = [TAG_RE.sub("", c).strip() for c in CELL_RE.findall(row_html)]
        if len(cells) < 2:
            continue
        d_raw, v_raw = cells[0], cells[1]
        if not d_raw or "/" not in d_raw:
            continue
        try:
            dt = datetime.strptime(d_raw, "%m/%d/%Y").date()
            val = float(v_raw.replace(",", "").strip())
        except ValueError:
            continue
        if val > 0:
            points[dt.isoformat()] = val
    return points


def ingest_tsa(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
) -> SourceSummary:
    """Fetch TSA checkpoint throughput for all years in [start_date, end_date] (lag = 1)."""
    summary = SourceSummary(source="tsa", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    s_year = date.fromisoformat(start_date).year
    e_year = date.fromisoformat(end_date).year
    current_year = date.today().year

    all_points: dict[str, float] = {}
    all_cached = True
    any_ok = False

    for yr in range(s_year, e_year + 1):
        # Current year lives at /travel/passenger-volumes; past years at /travel/passenger-volumes/<YYYY>
        url = (
            "https://www.tsa.gov/travel/passenger-volumes"
            if yr >= current_year
            else f"https://www.tsa.gov/travel/passenger-volumes/{yr}"
        )
        ttl = 0.0 if yr < current_year else 12 * 3600.0
        try:
            res = client.get_text(url, ttl_seconds=ttl, source="tsa", item=str(yr))
            pts = parse_tsa_html(res.text)
            if not pts:
                raise ParseError(f"no table rows parsed for year {yr}", source="tsa", item=str(yr))
            all_points.update(pts)
            any_ok = True
            if not res.from_cache:
                all_cached = False
        except IngestError as exc:
            summary.errors.append(exc.format_short())
        except Exception as exc:
            summary.errors.append(f"UnexpectedError(tsa/{yr}): {type(exc).__name__}: {exc}")

    if not any_ok or not all_points:
        summary.failed = 1
        return summary

    sid = "tsa_passengers"
    write_series_csv(
        series_dir / f"{sid}.csv",
        all_points,
        merge_existing=True,
        start_date=start_date,
        end_date=end_date,
    )
    summary.succeeded = 1
    if all_cached:
        summary.cached = 1
    summary.meta_updates[sid] = {
        "name": "TSA Daily US Airport Checkpoint Passenger Throughput",
        "source": "tsa-gov",
        "lag": 1,
    }
    return summary
