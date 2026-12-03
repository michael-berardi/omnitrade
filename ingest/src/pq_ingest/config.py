"""Source configuration for the ingester.

The platform ships only a neutral example list (``sources.example.toml``). Point ``--sources-file``
(or ``OMNITRADE_SOURCES``) at your own TOML to ingest your own universe; keep it private.
"""

from __future__ import annotations

import os
import tomllib
from dataclasses import dataclass
from pathlib import Path

from pq_ingest.errors import ValidationError


@dataclass(frozen=True)
class SeriesSpec:
    id: str
    name: str
    source: str
    lag: int  # realistic publication lag in business days


EXAMPLE_SOURCES_FILE = Path(__file__).resolve().parents[2] / "sources.example.toml"

YAHOO_SYMBOLS: tuple[str, ...] = ()
WIKI_ARTICLES: tuple[tuple[str, str], ...] = ()
FINRA_SYMBOLS: tuple[str, ...] = ()
FRED_SERIES: tuple[tuple[str, str, int], ...] = ()
CBOE_FILES: tuple[tuple[str, str, str, str], ...] = ()
BLOCKCHAIN_CHARTS: tuple[tuple[str, str, str], ...] = ()
ENABLED_SOURCES: tuple[str, ...] = ()


def load_sources(path: Path | None = None) -> Path:
    """Load a sources TOML into the module-level tuples. Returns the path used."""
    global YAHOO_SYMBOLS, WIKI_ARTICLES, FINRA_SYMBOLS, FRED_SERIES, CBOE_FILES, BLOCKCHAIN_CHARTS, ENABLED_SOURCES
    if path is None:
        env = os.environ.get("OMNITRADE_SOURCES")
        path = Path(env) if env else EXAMPLE_SOURCES_FILE
    if not path.is_file():
        raise ValidationError(f"sources file not found: {path}", source="config")
    try:
        d = tomllib.loads(path.read_text(encoding="utf-8"))
    except tomllib.TOMLDecodeError as e:
        raise ValidationError(f"sources file {path} is not valid TOML: {e}", source="config") from e
    YAHOO_SYMBOLS = tuple(d.get("yahoo", {}).get("symbols", ()))
    WIKI_ARTICLES = tuple((a, b) for a, b in d.get("wiki", {}).get("articles", ()))
    FINRA_SYMBOLS = tuple(d.get("finra", {}).get("symbols", ()))
    FRED_SERIES = tuple((a, b, int(c)) for a, b, c in d.get("fred", {}).get("series", ()))
    CBOE_FILES = tuple(tuple(x) for x in d.get("cboe", {}).get("files", ()))  # type: ignore[misc]
    BLOCKCHAIN_CHARTS = tuple(tuple(x) for x in d.get("blockchain", {}).get("charts", ()))  # type: ignore[misc]
    ENABLED_SOURCES = tuple(d.get("sources", ()))
    return path


# (e) Official Federal Reserve FOMC scheduled policy statement dates (2021-2027)
FOMC_DATES: tuple[str, ...] = (
    # 2021
    "2021-01-27", "2021-03-17", "2021-04-28", "2021-06-16",
    "2021-07-28", "2021-09-22", "2021-11-03", "2021-12-15",
    # 2022
    "2022-01-26", "2022-03-16", "2022-05-04", "2022-06-15",
    "2022-07-27", "2022-09-21", "2022-11-02", "2022-12-14",
    # 2023
    "2023-02-01", "2023-03-22", "2023-05-03", "2023-06-14",
    "2023-07-26", "2023-09-20", "2023-11-01", "2023-12-13",
    # 2024
    "2024-01-31", "2024-03-20", "2024-05-01", "2024-06-12",
    "2024-07-31", "2024-09-18", "2024-11-07", "2024-12-18",
    # 2025
    "2025-01-29", "2025-03-19", "2025-05-07", "2025-06-18",
    "2025-07-30", "2025-09-17", "2025-10-29", "2025-12-10",
    # 2026
    "2026-01-28", "2026-03-18", "2026-04-29", "2026-06-17",
    "2026-07-29", "2026-09-16", "2026-10-28", "2026-12-09",
    # 2027 (sentinel for end-of-2026 forward distance)
    "2027-01-27",
)


def all_configured_price_symbols() -> set[str]:
    return set(YAHOO_SYMBOLS)


def all_configured_series_ids() -> set[str]:
    ids: set[str] = set()
    ids.update(sid for sid, _ in WIKI_ARTICLES)
    for sym in FINRA_SYMBOLS:
        ids.add(f"finra_short_{sym}")
    if FINRA_SYMBOLS:
        ids.add(f"finra_short_exempt_{FINRA_SYMBOLS[0]}")
    ids.update(f"fred_{fid}" for fid, _, _ in FRED_SERIES)
    ids.update(
        {
            "cal_lunar_phase",
            "cal_lunar_illum",
            "cal_days_to_month_end",
            "cal_fomc_days_to_next",
            "cal_opex_week",
            "cal_nyc_daylight_hours",
        }
    )
    ids.update(
        {
            "gfz_kp_mean",
            "gfz_kp_max",
            "gfz_ap",
            "gfz_sunspot",
            "gfz_f107",
        }
    )
    ids.add("tsa_passengers")
    ids.update(sid for sid, _, _, _ in CBOE_FILES)
    ids.add("crypto_fear_greed")
    ids.update(sid for sid, _, _ in BLOCKCHAIN_CHARTS)
    ids.add("ust_debt_total")
    ids.add("nyfed_rrp_accepted")
    return ids
