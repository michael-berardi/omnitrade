"""FINRA Reg SHO daily consolidated short-sale volume ingester."""

from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import date, timedelta
from pathlib import Path

from pq_ingest import config
from pq_ingest.errors import IngestError, NotFoundError, ParseError, SourceBlockedError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import read_series_csv, write_series_csv
from pq_ingest.sources import SourceSummary


def parse_finra_regsho_text(
    payload: str,
    symbols: set[str],
) -> tuple[str | None, dict[str, tuple[float, float]]]:
    """Parse one FINRA CNMSshvolYYYYMMDD.txt file.

    Returns (iso_date, {symbol: (short_ratio, short_exempt_ratio)}).
    """
    ratios: dict[str, tuple[float, float]] = {}
    parsed_date: str | None = None

    for raw_line in payload.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("Date|"):
            continue
        parts = line.split("|")
        if len(parts) < 5:
            continue
        sym = parts[1].strip()
        if sym not in symbols:
            continue
        d_raw = parts[0].strip()
        if len(d_raw) == 8 and d_raw.isdigit():
            parsed_date = f"{d_raw[0:4]}-{d_raw[4:6]}-{d_raw[6:8]}"
        try:
            short_vol = float(parts[2])
            short_exempt = float(parts[3])
            total_vol = float(parts[4])
        except ValueError:
            continue
        if total_vol > 0:
            ratios[sym] = (short_vol / total_vol, short_exempt / total_vol)

    return parsed_date, ratios


def _iter_weekdays(start_d: date, end_d: date) -> list[date]:
    days: list[date] = []
    cur = start_d
    while cur <= end_d:
        if cur.weekday() < 5:
            days.append(cur)
        cur += timedelta(days=1)
    return days


def ingest_finra(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
    *,
    symbols: tuple[str, ...] | None = None,
    workers: int = 16,
) -> SourceSummary:
    """Fetch FINRA Reg SHO daily short-sale volume ratios (lag = 1 business day)."""
    summary = SourceSummary(source="finra", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    if symbols is None:
        symbols = config.FINRA_SYMBOLS
    if not symbols:
        return summary
    anchor = symbols[0]  # short-exempt ratio and coverage check use the first configured symbol
    sym_set = set(symbols)
    # Incremental: load existing series so we only fetch dates not yet recorded
    existing_short: dict[str, dict[str, float]] = {
        sym: read_series_csv(series_dir / f"finra_short_{sym}.csv") for sym in symbols
    }
    existing_exempt_qqq = read_series_csv(series_dir / f"finra_short_exempt_{anchor}.csv")

    # A date is already covered if the anchor short ratio exists (all symbols come from the same daily file)
    covered_dates = set(existing_short.get(anchor, {}).keys()) if client.use_cache else set()

    s_dt = date.fromisoformat(start_date)
    e_dt = date.fromisoformat(end_date)
    all_weekdays = _iter_weekdays(s_dt, e_dt)
    to_fetch = [d for d in all_weekdays if d.isoformat() not in covered_dates]

    new_short: dict[str, dict[str, float]] = {sym: {} for sym in symbols}
    new_exempt_qqq: dict[str, float] = {}
    fetch_errors: list[str] = []
    files_cached = 0
    files_fetched = 0

    def _fetch_day(d: date) -> tuple[str, bool, dict[str, tuple[float, float]] | None, str | None]:
        ymd = d.strftime("%Y%m%d")
        iso = d.isoformat()
        url = f"https://cdn.finra.org/equity/regsho/daily/CNMSshvol{ymd}.txt"
        # Historical files older than 5 days are immutable; recent files use short TTL
        age_days = (e_dt - d).days
        ttl = 0.0 if age_days > 5 else 4 * 3600.0
        try:
            res = client.get_text(
                url,
                ttl_seconds=ttl,
                cache_404=(age_days > 5),
                cache_403=(age_days > 5),
                use_cffi=True,
                max_retries=2,
                source="finra",
                item=iso,
            )
            _, ratios = parse_finra_regsho_text(res.text, sym_set)
            if not ratios:
                raise ParseError("no target symbols found in file", source="finra", item=iso)
            return iso, res.from_cache, ratios, None
        except (NotFoundError, SourceBlockedError):
            # Market holiday (S3/CloudFront returns 403 or 404 for missing keys) or today not yet published
            return iso, False, None, None
        except IngestError as exc:
            return iso, False, None, exc.format_short()
        except Exception as exc:
            return iso, False, None, f"UnexpectedError(finra/{iso}): {type(exc).__name__}: {exc}"

    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        futures = [pool.submit(_fetch_day, d) for d in to_fetch]
        for fut in as_completed(futures):
            iso, from_cache, ratios, err = fut.result()
            if err is not None:
                fetch_errors.append(err)
            elif ratios is not None:
                files_fetched += 1
                if from_cache:
                    files_cached += 1
                for sym, (s_ratio, ex_ratio) in ratios.items():
                    new_short[sym][iso] = s_ratio
                    if sym == anchor:
                        new_exempt_qqq[iso] = ex_ratio

    # Record at most first 5 file-level errors to keep summary readable
    if fetch_errors:
        summary.errors.extend(fetch_errors[:5])
        if len(fetch_errors) > 5:
            summary.errors.append(f"HttpFetchError(finra): ... and {len(fetch_errors) - 5} more day errors")

    # Write per-symbol short ratio series
    for sym in symbols:
        sid = f"finra_short_{sym}"
        merged = dict(existing_short[sym])
        merged.update(new_short[sym])
        if not merged:
            summary.failed += 1
            summary.errors.append(f"ParseError(finra/{sid}): zero observations available")
            continue
        write_series_csv(
            series_dir / f"{sid}.csv",
            merged,
            merge_existing=False,
            start_date=start_date,
            end_date=end_date,
        )
        summary.succeeded += 1
        if not new_short[sym] or (files_fetched > 0 and files_cached == files_fetched):
            summary.cached += 1
        summary.meta_updates[sid] = {
            "name": f"FINRA Reg SHO short-sale volume ratio: {sym}",
            "source": "finra-regsho",
            "lag": 1,
        }

    # Write anchor short-exempt ratio series
    ex_merged = dict(existing_exempt_qqq)
    ex_merged.update(new_exempt_qqq)
    if ex_merged:
        sid = f"finra_short_exempt_{anchor}"
        write_series_csv(
            series_dir / f"{sid}.csv",
            ex_merged,
            merge_existing=False,
            start_date=start_date,
            end_date=end_date,
        )
        summary.succeeded += 1
        if not new_exempt_qqq or (files_fetched > 0 and files_cached == files_fetched):
            summary.cached += 1
        summary.meta_updates[sid] = {
            "name": f"FINRA Reg SHO short-exempt volume ratio: {anchor}",
            "source": "finra-regsho",
            "lag": 1,
        }

    return summary
