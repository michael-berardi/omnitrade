"""CLI entry point for omnitrade-ingest."""

from __future__ import annotations

import argparse
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

from pq_ingest import config
from pq_ingest.config import (
    all_configured_price_symbols,
    all_configured_series_ids,
)
from pq_ingest.errors import IngestError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import (
    load_meta,
    prune_unconfigured,
    read_price_csv,
    save_meta,
    validate_iso_date,
)
from pq_ingest.sources import SourceSummary
from pq_ingest.sources.calendar import ingest_calendar
from pq_ingest.sources.cboe import ingest_cboe
from pq_ingest.sources.extras import ingest_extras
from pq_ingest.sources.finra import ingest_finra
from pq_ingest.sources.fred import ingest_fred
from pq_ingest.sources.gfz import ingest_gfz
from pq_ingest.sources.tsa import ingest_tsa
from pq_ingest.sources.wiki import ingest_wiki
from pq_ingest.sources.yahoo import ingest_yahoo

ALL_SOURCES: tuple[str, ...] = (
    "yahoo",
    "wiki",
    "finra",
    "fred",
    "calendar",
    "gfz",
    "tsa",
    "cboe",
    "extras",
)


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="omnitrade-ingest",
        description="Fetch public market and alternative data for OmniTrade.",
    )
    p.add_argument(
        "--out",
        type=Path,
        default=Path("data"),
        help="Output data directory (default: data)",
    )
    p.add_argument(
        "--from",
        dest="start_date",
        default="2021-01-01",
        help="Inclusive start date YYYY-MM-DD (default: 2021-01-01)",
    )
    p.add_argument(
        "--to",
        dest="end_date",
        default=None,
        help="Inclusive end date YYYY-MM-DD (default: today UTC)",
    )
    p.add_argument(
        "--sources-file",
        type=Path,
        default=None,
        help="TOML list of symbols/series to ingest (default: $OMNITRADE_SOURCES, else sources.example.toml)",
    )
    p.add_argument(
        "--sources",
        default=None,
        help=f"Comma-separated subset of sources ({','.join(ALL_SOURCES)})",
    )
    p.add_argument(
        "--cache-dir",
        type=Path,
        default=None,
        help="HTTP disk cache directory (default: <out>/.cache)",
    )
    p.add_argument(
        "--no-cache",
        action="store_true",
        help="Bypass HTTP disk cache and re-fetch live responses",
    )
    p.add_argument(
        "--prune",
        action="store_true",
        help="Remove price/series CSVs and _meta.json entries no longer configured",
    )
    p.add_argument(
        "--workers",
        type=int,
        default=6,
        help="Worker threads for parallel HTTP fetches (default: 6)",
    )
    return p


def _print_summary(
    summaries: list[SourceSummary],
    out_dir: Path,
    elapsed_s: float,
    pruned_prices: list[str],
    pruned_series: list[str],
) -> None:
    print("\n=== omnitrade-ingest summary ===")
    print(f"{'Source':<12} {'Kind':<8} {'OK':>5} {'Cached':>7} {'Skipped':>8} {'Failed':>7}")
    print("-" * 53)
    for s in summaries:
        print(
            f"{s.source:<12} {s.kind:<8} {s.succeeded:>5} {s.cached:>7} "
            f"{s.skipped:>8} {s.failed:>7}"
        )

    prices_dir = out_dir / "prices"
    series_dir = out_dir / "series"
    price_files = sorted(prices_dir.glob("*.csv")) if prices_dir.exists() else []
    series_files = sorted(series_dir.glob("*.csv")) if series_dir.exists() else []

    print("-" * 53)
    print(f"Price CSVs in {prices_dir}: {len(price_files)}")
    print(f"Series CSVs in {series_dir}: {len(series_files)}")

    first = config.YAHOO_SYMBOLS[0] if config.YAHOO_SYMBOLS else None
    qqq_path = prices_dir / f"{first}.csv"
    if first and qqq_path.exists():
        qqq_rows = read_price_csv(qqq_path)
        if qqq_rows:
            dates = sorted(qqq_rows.keys())
            print(f"{first} coverage: {dates[0]} .. {dates[-1]} ({len(dates)} trading days)")

    if pruned_prices or pruned_series:
        print(
            f"Pruned: {len(pruned_prices)} price file(s), {len(pruned_series)} series file(s)"
        )

    print(f"Elapsed: {elapsed_s:.1f}s")

    all_errors = [err for s in summaries for err in s.errors]
    if all_errors:
        print(f"\nRecorded source notices/errors ({len(all_errors)}):")
        for err in all_errors:
            print(f"  - {err}")


def run_ingest(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        used = config.load_sources(args.sources_file)
    except IngestError as exc:
        print(exc.format_short(), file=sys.stderr)
        return 2

    start_date = validate_iso_date(args.start_date)
    end_date = (
        validate_iso_date(args.end_date)
        if args.end_date
        else datetime.now(timezone.utc).date().isoformat()
    )
    if start_date > end_date:
        print(
            f"ValidationError: --from ({start_date}) is after --to ({end_date})",
            file=sys.stderr,
        )
        return 2

    if args.sources:
        selected = [s.strip().lower() for s in args.sources.split(",") if s.strip()]
        unknown = [s for s in selected if s not in ALL_SOURCES]
        if unknown:
            print(
                f"ValidationError: unknown source(s): {', '.join(unknown)}. "
                f"Valid: {', '.join(ALL_SOURCES)}",
                file=sys.stderr,
            )
            return 2
    else:
        selected = [s for s in ALL_SOURCES if not config.ENABLED_SOURCES or s in config.ENABLED_SOURCES]

    out_dir: Path = args.out
    out_dir.mkdir(parents=True, exist_ok=True)
    cache_dir: Path = args.cache_dir if args.cache_dir else (out_dir / ".cache")

    client = CachedHttpClient(
        cache_dir=cache_dir,
        use_cache=not args.no_cache,
    )

    t0 = time.monotonic()
    summaries: list[SourceSummary] = []

    print(f"omnitrade-ingest: sources file {used}")
    print(f"omnitrade-ingest: {start_date} .. {end_date} -> {out_dir} (sources: {', '.join(selected)})")

    for src in selected:
        t_src = time.monotonic()
        if src == "yahoo":
            s = ingest_yahoo(client, out_dir, start_date, end_date, workers=min(args.workers, 4))
        elif src == "wiki":
            s = ingest_wiki(client, out_dir, start_date, end_date, workers=args.workers)
        elif src == "finra":
            s = ingest_finra(client, out_dir, start_date, end_date, workers=max(args.workers, 12))
        elif src == "fred":
            s = ingest_fred(client, out_dir, start_date, end_date, workers=min(args.workers, 4))
        elif src == "calendar":
            s = ingest_calendar(out_dir, start_date, end_date)
        elif src == "gfz":
            s = ingest_gfz(client, out_dir, start_date, end_date)
        elif src == "tsa":
            s = ingest_tsa(client, out_dir, start_date, end_date)
        elif src == "cboe":
            s = ingest_cboe(client, out_dir, start_date, end_date)
        elif src == "extras":
            s = ingest_extras(client, out_dir, start_date, end_date)
        else:
            continue

        summaries.append(s)
        dt_src = time.monotonic() - t_src
        print(
            f"  [{src:<8}] ok={s.succeeded} cached={s.cached} "
            f"skipped={s.skipped} failed={s.failed} ({dt_src:.1f}s)"
        )

    # Merge and persist _meta.json
    meta_path = out_dir / "series" / "_meta.json"
    meta = load_meta(meta_path)
    for s in summaries:
        meta.update(s.meta_updates)
    if meta:
        save_meta(meta_path, meta)

    pruned_prices: list[str] = []
    pruned_series: list[str] = []
    if args.prune:
        pruned_prices, pruned_series = prune_unconfigured(
            out_dir,
            all_configured_price_symbols(),
            all_configured_series_ids(),
        )

    elapsed = time.monotonic() - t0
    _print_summary(summaries, out_dir, elapsed, pruned_prices, pruned_series)

    total_ok = sum(s.succeeded for s in summaries)
    return 0 if total_ok > 0 else 1


def main() -> None:
    raise SystemExit(run_ingest())


if __name__ == "__main__":
    main()
