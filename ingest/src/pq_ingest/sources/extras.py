"""Additional free, public, no-key alternative data sources.

Includes:
  - Alternative.me Crypto Fear & Greed Index (daily, lag 1)
  - Blockchain.info Bitcoin on-chain metrics (hash rate, tx count, miners revenue; lag 1)
  - US Treasury Fiscal Data API: Debt to the Penny (daily, lag 2)
  - NY Fed Markets API: Overnight Reverse Repo (RRP) total accepted (daily, lag 1)
  - Google Trends single-probe check (skipped gracefully with named error if blocked)
"""

from __future__ import annotations

import json
import math
from datetime import datetime, timezone
from pathlib import Path

from pq_ingest import config
from pq_ingest.errors import IngestError, ParseError, SourceBlockedError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary


def _ingest_crypto_fng(
    client: CachedHttpClient,
    series_dir: Path,
    start_date: str,
    end_date: str,
    summary: SourceSummary,
) -> None:
    sid = "crypto_fear_greed"
    url = "https://api.alternative.me/fng/?limit=0&format=json"
    try:
        res = client.get_text(url, use_cffi=False, source="extras", item=sid)
        data = json.loads(res.text)
        rows = data.get("data") or []
        pts: dict[str, float] = {}
        for rec in rows:
            ts = rec.get("timestamp")
            val = rec.get("value")
            if ts is None or val is None:
                continue
            d_str = datetime.fromtimestamp(int(ts), tz=timezone.utc).date().isoformat()
            pts[d_str] = float(val)
        if not pts:
            raise ParseError("empty Fear & Greed payload", source="extras", item=sid)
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
            "name": "Alternative.me Crypto Fear & Greed Index (0-100)",
            "source": "alternative-me",
            "lag": 1,
        }
    except IngestError as exc:
        summary.failed += 1
        summary.errors.append(exc.format_short())
    except Exception as exc:
        summary.failed += 1
        summary.errors.append(f"UnexpectedError(extras/{sid}): {type(exc).__name__}: {exc}")


def _ingest_blockchain_charts(
    client: CachedHttpClient,
    series_dir: Path,
    start_date: str,
    end_date: str,
    summary: SourceSummary,
) -> None:
    for sid, name, slug in config.BLOCKCHAIN_CHARTS:
        url = f"https://api.blockchain.info/charts/{slug}?timespan=6years&sampled=false&format=json"
        try:
            res = client.get_text(url, use_cffi=False, source="extras", item=sid)
            data = json.loads(res.text)
            vals = data.get("values") or []
            pts: dict[str, float] = {}
            for rec in vals:
                x = rec.get("x")
                y = rec.get("y")
                if x is None or y is None:
                    continue
                fy = float(y)
                if not math.isfinite(fy):
                    continue
                d_str = datetime.fromtimestamp(int(x), tz=timezone.utc).date().isoformat()
                pts[d_str] = fy
            if not pts:
                raise ParseError("empty blockchain chart payload", source="extras", item=sid)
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
                "source": "blockchain-info",
                "lag": 1,
            }
        except IngestError as exc:
            summary.failed += 1
            summary.errors.append(exc.format_short())
        except Exception as exc:
            summary.failed += 1
            summary.errors.append(f"UnexpectedError(extras/{sid}): {type(exc).__name__}: {exc}")


def _ingest_treasury_debt(
    client: CachedHttpClient,
    series_dir: Path,
    start_date: str,
    end_date: str,
    summary: SourceSummary,
) -> None:
    sid = "ust_debt_total"
    url = (
        "https://api.fiscaldata.treasury.gov/services/api/fiscal_service/v2/accounting/od/debt_to_penny"
        f"?filter=record_date:gte:{start_date}&fields=record_date,tot_pub_debt_out_amt"
        "&page[size]=10000&sort=record_date"
    )
    try:
        res = client.get_text(url, use_cffi=False, source="extras", item=sid)
        data = json.loads(res.text)
        rows = data.get("data") or []
        pts: dict[str, float] = {}
        for rec in rows:
            d_str = rec.get("record_date")
            val = rec.get("tot_pub_debt_out_amt")
            if not d_str or not val or val == "null":
                continue
            pts[str(d_str)] = float(val) / 1e12  # trillions USD
        if not pts:
            raise ParseError("empty Treasury debt payload", source="extras", item=sid)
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
            "name": "US Total Public Debt Outstanding (Trillions USD, Debt to the Penny)",
            "source": "us-treasury-fiscaldata",
            "lag": 2,
        }
    except IngestError as exc:
        summary.failed += 1
        summary.errors.append(exc.format_short())
    except Exception as exc:
        summary.failed += 1
        summary.errors.append(f"UnexpectedError(extras/{sid}): {type(exc).__name__}: {exc}")


def _ingest_nyfed_rrp(
    client: CachedHttpClient,
    series_dir: Path,
    start_date: str,
    end_date: str,
    summary: SourceSummary,
) -> None:
    sid = "nyfed_rrp_accepted"
    url = (
        "https://markets.newyorkfed.org/api/rp/reverserepo/propositions/search.json"
        f"?startDate={start_date}&endDate={end_date}"
    )
    try:
        res = client.get_text(url, use_cffi=False, source="extras", item=sid)
        data = json.loads(res.text)
        ops = (data.get("repo") or {}).get("operations") or []
        pts: dict[str, float] = {}
        for op in ops:
            d_str = op.get("operationDate")
            amt = op.get("totalAmtAccepted")
            if not d_str or amt is None:
                continue
            # Sum multiple operations on the same date if any (billions USD)
            pts[str(d_str)] = pts.get(str(d_str), 0.0) + float(amt) / 1e9
        if not pts:
            raise ParseError("empty NY Fed RRP payload", source="extras", item=sid)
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
            "name": "NY Fed Overnight Reverse Repo Total Accepted (Billions USD)",
            "source": "nyfed-markets",
            "lag": 1,
        }
    except IngestError as exc:
        summary.failed += 1
        summary.errors.append(exc.format_short())
    except Exception as exc:
        summary.failed += 1
        summary.errors.append(f"UnexpectedError(extras/{sid}): {type(exc).__name__}: {exc}")


def _probe_google_trends_once(client: CachedHttpClient, summary: SourceSummary) -> None:
    """Try Google Trends public endpoint once; skip gracefully with a named note if blocked."""
    url = "https://trends.google.com/trends/api/dailytrends?hl=en-US&tz=-300&geo=US&ns=15"
    try:
        client.get_text(
            url,
            max_retries=0,
            ttl_seconds=24 * 3600.0,
            source="extras",
            item="google_trends",
        )
    except IngestError as exc:
        summary.skipped += 1
        summary.errors.append(
            SourceBlockedError(
                f"skipped Google Trends (blocked/unavailable: {exc})",
                source="extras",
                item="google_trends",
            ).format_short()
        )


def ingest_extras(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
) -> SourceSummary:
    """Fetch additional free public alternative series."""
    summary = SourceSummary(source="extras", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    _ingest_crypto_fng(client, series_dir, start_date, end_date, summary)
    _ingest_blockchain_charts(client, series_dir, start_date, end_date, summary)
    _ingest_treasury_debt(client, series_dir, start_date, end_date, summary)
    _ingest_nyfed_rrp(client, series_dir, start_date, end_date, summary)
    _probe_google_trends_once(client, summary)

    return summary
