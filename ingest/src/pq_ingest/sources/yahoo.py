"""Yahoo Finance daily adjusted OHLCV price ingester."""

from __future__ import annotations

import json
import math
import urllib.parse
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import date, datetime, timedelta, timezone
from pathlib import Path

from pq_ingest import config
from pq_ingest.errors import IngestError, ParseError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import PriceRow, write_price_csv
from pq_ingest.sources import SourceSummary


def parse_yahoo_chart_json(payload: str, symbol: str) -> list[PriceRow]:
    """Parse Yahoo Finance v8 chart JSON into adjusted OHLCV PriceRows."""
    try:
        data = json.loads(payload)
    except json.JSONDecodeError as exc:
        raise ParseError(f"invalid JSON: {exc}", source="yahoo", item=symbol) from exc

    chart = data.get("chart") or {}
    if chart.get("error"):
        err = chart["error"]
        msg = err.get("description") or err.get("code") or str(err)
        raise ParseError(f"chart API error: {msg}", source="yahoo", item=symbol)

    results = chart.get("result") or []
    if not results:
        raise ParseError("empty chart result", source="yahoo", item=symbol)

    res = results[0]
    meta = res.get("meta") or {}
    gmtoffset = int(meta.get("gmtoffset") or 0)
    timestamps = res.get("timestamp") or []
    indicators = res.get("indicators") or {}
    quotes = indicators.get("quote") or []
    if not timestamps or not quotes:
        raise ParseError("missing timestamps or quote arrays", source="yahoo", item=symbol)

    q0 = quotes[0]
    opens = q0.get("open") or []
    highs = q0.get("high") or []
    lows = q0.get("low") or []
    closes = q0.get("close") or []
    volumes = q0.get("volume") or []

    adj_list = indicators.get("adjclose") or []
    adjcloses = adj_list[0].get("adjclose") if adj_list and isinstance(adj_list[0], dict) else None

    by_date: dict[str, PriceRow] = {}
    n = len(timestamps)
    for i in range(n):
        ts = timestamps[i]
        if ts is None:
            continue
        c = closes[i] if i < len(closes) else None
        if c is None or not isinstance(c, (int, float)) or not math.isfinite(c) or c <= 0:
            continue

        o = opens[i] if i < len(opens) and opens[i] is not None else c
        h = highs[i] if i < len(highs) and highs[i] is not None else c
        l = lows[i] if i < len(lows) and lows[i] is not None else c
        v = volumes[i] if i < len(volumes) and volumes[i] is not None else 0.0

        if not all(isinstance(x, (int, float)) and math.isfinite(x) for x in (o, h, l)):
            continue

        adj_c = None
        if adjcloses is not None and i < len(adjcloses):
            cand = adjcloses[i]
            if isinstance(cand, (int, float)) and math.isfinite(cand) and cand > 0:
                adj_c = float(cand)

        if adj_c is not None:
            ratio = adj_c / float(c)
            adj_o = float(o) * ratio
            adj_h = float(h) * ratio
            adj_l = float(l) * ratio
            final_c = adj_c
        else:
            adj_o = float(o)
            adj_h = float(h)
            adj_l = float(l)
            final_c = float(c)

        # Ensure high >= max(open, close) and low <= min(open, close) against float rounding
        adj_h = max(adj_h, adj_o, final_c)
        adj_l = min(adj_l, adj_o, final_c)

        d_str = datetime.fromtimestamp(int(ts) + gmtoffset, tz=timezone.utc).date().isoformat()
        by_date[d_str] = PriceRow(
            date=d_str,
            open=adj_o,
            high=adj_h,
            low=adj_l,
            close=final_c,
            volume=float(v) if isinstance(v, (int, float)) and math.isfinite(v) and v >= 0 else 0.0,
        )

    if not by_date:
        raise ParseError("no valid OHLCV rows parsed", source="yahoo", item=symbol)

    # Drop the current session's bar while it is still trading: Yahoo returns a live, partial bar for today and a
    # backtest must only see completed closes. The session is complete once regularMarketTime >= the period end.
    period = (meta.get("currentTradingPeriod") or {}).get("regular") or {}
    end_ts = period.get("end")
    mkt_ts = meta.get("regularMarketTime")
    if isinstance(end_ts, (int, float)) and isinstance(mkt_ts, (int, float)) and mkt_ts < end_ts:
        live_day = datetime.fromtimestamp(int(end_ts) + gmtoffset, tz=timezone.utc).date().isoformat()
        by_date.pop(live_day, None)
        if not by_date:
            raise ParseError("only a partial (in-session) bar was returned", source="yahoo", item=symbol)

    return [by_date[d] for d in sorted(by_date.keys())]


def ingest_yahoo(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
    *,
    symbols: tuple[str, ...] | None = None,
    workers: int = 4,
) -> SourceSummary:
    """Fetch daily adjusted OHLCV for all configured Yahoo Finance symbols."""
    summary = SourceSummary(source="yahoo", kind="prices")
    prices_dir = out_dir / "prices"
    prices_dir.mkdir(parents=True, exist_ok=True)

    p1_dt = datetime.combine(date.fromisoformat(start_date), datetime.min.time(), tzinfo=timezone.utc)
    # Add 2 days to end_date so the closing bar on end_date is included
    p2_dt = datetime.combine(
        date.fromisoformat(end_date) + timedelta(days=2),
        datetime.min.time(),
        tzinfo=timezone.utc,
    )
    p1 = int(p1_dt.timestamp())
    p2 = int(p2_dt.timestamp())

    def _fetch_one(sym: str) -> tuple[str, bool, str | None]:
        encoded = urllib.parse.quote(sym, safe="")
        url = (
            f"https://query1.finance.yahoo.com/v8/finance/chart/{encoded}"
            f"?period1={p1}&period2={p2}&interval=1d&events=div,split"
        )
        try:
            res = client.get_text(url, source="yahoo", item=sym)
            rows = parse_yahoo_chart_json(res.text, sym)
            # Overwrite with full adjusted history so split adjustments stay consistent
            write_price_csv(
                prices_dir / f"{sym}.csv",
                rows,
                merge_existing=False,
                start_date=start_date,
                end_date=end_date,
            )
            return sym, res.from_cache, None
        except IngestError as exc:
            return sym, False, exc.format_short()
        except Exception as exc:
            return sym, False, f"UnexpectedError(yahoo/{sym}): {type(exc).__name__}: {exc}"

    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        futures = [pool.submit(_fetch_one, sym) for sym in (symbols if symbols is not None else config.YAHOO_SYMBOLS)]
        for fut in as_completed(futures):
            sym, from_cache, err = fut.result()
            if err is not None:
                summary.failed += 1
                summary.errors.append(err)
            else:
                summary.succeeded += 1
                if from_cache:
                    summary.cached += 1

    return summary
