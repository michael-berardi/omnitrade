"""Wikimedia REST API daily Wikipedia pageviews ingester."""

from __future__ import annotations

import json
import urllib.parse
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

from pq_ingest import config
from pq_ingest.errors import IngestError, ParseError
from pq_ingest.http_client import WIKIMEDIA_UA, CachedHttpClient
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary


def parse_wiki_pageviews_json(payload: str, article: str) -> dict[str, float]:
    """Parse Wikimedia pageviews JSON into date -> views mapping."""
    try:
        data = json.loads(payload)
    except json.JSONDecodeError as exc:
        raise ParseError(f"invalid JSON: {exc}", source="wiki", item=article) from exc

    items = data.get("items")
    if not isinstance(items, list) or not items:
        raise ParseError("no pageview items returned", source="wiki", item=article)

    points: dict[str, float] = {}
    for entry in items:
        ts = str(entry.get("timestamp") or "")
        views = entry.get("views")
        if len(ts) < 8 or views is None:
            continue
        d_str = f"{ts[0:4]}-{ts[4:6]}-{ts[6:8]}"
        try:
            points[d_str] = float(views)
        except (TypeError, ValueError):
            continue

    if not points:
        raise ParseError("parsed zero pageview observations", source="wiki", item=article)
    return points


def ingest_wiki(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
    *,
    articles: tuple[tuple[str, str], ...] | None = None,
    workers: int = 6,
) -> SourceSummary:
    """Fetch daily en.wikipedia user pageviews for configured articles (lag = 1 business day)."""
    summary = SourceSummary(source="wiki", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    s_compact = start_date.replace("-", "")
    e_compact = end_date.replace("-", "")

    def _fetch_one(sid: str, article: str) -> tuple[str, str, bool, str | None]:
        encoded = urllib.parse.quote(article, safe="")
        url = (
            "https://wikimedia.org/api/rest_v1/metrics/pageviews/per-article/"
            f"en.wikipedia/all-access/user/{encoded}/daily/{s_compact}/{e_compact}"
        )
        try:
            res = client.get_text(
                url,
                headers={"User-Agent": WIKIMEDIA_UA, "Accept": "application/json"},
                use_cffi=False,  # stdlib urllib works cleanly with Wikimedia REST
                source="wiki",
                item=sid,
            )
            pts = parse_wiki_pageviews_json(res.text, article)
            write_series_csv(
                series_dir / f"{sid}.csv",
                pts,
                merge_existing=True,
                start_date=start_date,
                end_date=end_date,
            )
            return sid, article, res.from_cache, None
        except IngestError as exc:
            return sid, article, False, exc.format_short()
        except Exception as exc:
            return sid, article, False, f"UnexpectedError(wiki/{sid}): {type(exc).__name__}: {exc}"

    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        futures = [pool.submit(_fetch_one, sid, art) for sid, art in (articles if articles is not None else config.WIKI_ARTICLES)]
        for fut in as_completed(futures):
            sid, article, from_cache, err = fut.result()
            if err is not None:
                summary.failed += 1
                summary.errors.append(err)
            else:
                summary.succeeded += 1
                if from_cache:
                    summary.cached += 1
                summary.meta_updates[sid] = {
                    "name": f"Wikipedia daily pageviews: {article.replace('_', ' ')}",
                    "source": "wikimedia-pageviews",
                    "lag": 1,
                }

    return summary
