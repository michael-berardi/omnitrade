"""Tests for CSV writers, date ordering, metadata validation, and pruning."""

from __future__ import annotations

import csv
import json
from pathlib import Path

import pytest

from pq_ingest.errors import ValidationError
from pq_ingest.io_utils import (
    PriceRow,
    load_meta,
    prune_unconfigured,
    read_price_csv,
    read_series_csv,
    save_meta,
    write_price_csv,
    write_series_csv,
)


def test_write_price_csv_sorts_ascending_and_deduplicates(tmp_path: Path) -> None:
    p = tmp_path / "prices" / "QQQ.csv"
    rows = [
        PriceRow("2024-01-04", 400.0, 405.0, 398.0, 402.5, 1000000),
        PriceRow("2024-01-02", 395.0, 399.0, 394.0, 397.0, 1200000),
        PriceRow("2024-01-03", 397.0, 401.0, 396.0, 400.0, 900000),
        # Duplicate date should keep latest value
        PriceRow("2024-01-03", 397.5, 401.5, 396.5, 400.5, 950000),
    ]
    count, first, last = write_price_csv(p, rows, merge_existing=False)
    assert count == 3
    assert first == "2024-01-02"
    assert last == "2024-01-04"

    with p.open("r", encoding="utf-8") as f:
        parsed = list(csv.reader(f))
    assert parsed[0] == ["date", "open", "high", "low", "close", "volume"]
    dates = [r[0] for r in parsed[1:]]
    assert dates == sorted(dates)
    assert len(dates) == len(set(dates))
    assert parsed[2][4] == "400.5"


def test_write_series_csv_incremental_merge_and_ordering(tmp_path: Path) -> None:
    p = tmp_path / "series" / "example_series.csv"
    write_series_csv(p, {"2024-01-03": 500.0, "2024-01-01": 400.0}, merge_existing=False)
    # Incremental update adds a middle date and updates an existing date
    count, first, last = write_series_csv(
        p,
        {"2024-01-02": 450.0, "2024-01-03": 510.0, "2024-01-04": 520.0},
        merge_existing=True,
    )
    assert count == 4
    assert first == "2024-01-01"
    assert last == "2024-01-04"

    data = read_series_csv(p)
    assert list(data.keys()) == ["2024-01-01", "2024-01-02", "2024-01-03", "2024-01-04"]
    assert data["2024-01-03"] == 510.0


def test_write_series_csv_rejects_bad_date(tmp_path: Path) -> None:
    p = tmp_path / "series" / "bad.csv"
    with pytest.raises(ValidationError):
        write_series_csv(p, {"2024-02-30": 1.0})


def test_save_and_load_meta_enforces_required_fields_and_lag(tmp_path: Path) -> None:
    meta_path = tmp_path / "series" / "_meta.json"
    meta = {
        "example_series": {"name": "Example series", "source": "wikimedia-pageviews", "lag": 1},
        "cal_lunar_phase": {"name": "Lunar phase", "source": "local-astronomy", "lag": 0},
    }
    save_meta(meta_path, meta)
    loaded = load_meta(meta_path)
    assert loaded == meta
    # Keys must be sorted on disk
    raw = json.loads(meta_path.read_text(encoding="utf-8"))
    assert list(raw.keys()) == sorted(raw.keys())

    # Missing lag fails validation
    with pytest.raises(ValidationError):
        save_meta(meta_path, {"broken": {"name": "No lag", "source": "test"}})

    # Negative lag fails validation
    with pytest.raises(ValidationError):
        save_meta(meta_path, {"broken": {"name": "Neg lag", "source": "test", "lag": -1}})


def test_prune_unconfigured_removes_stale_files_and_meta(tmp_path: Path) -> None:
    write_price_csv(
        tmp_path / "prices" / "QQQ.csv",
        [PriceRow("2024-01-02", 1, 2, 1, 2, 10)],
        merge_existing=False,
    )
    write_price_csv(
        tmp_path / "prices" / "OLD.csv",
        [PriceRow("2024-01-02", 1, 2, 1, 2, 10)],
        merge_existing=False,
    )
    write_series_csv(tmp_path / "series" / "keep_me.csv", {"2024-01-02": 1.0})
    write_series_csv(tmp_path / "series" / "stale_one.csv", {"2024-01-02": 2.0})
    save_meta(
        tmp_path / "series" / "_meta.json",
        {
            "keep_me": {"name": "Keep", "source": "test", "lag": 1},
            "stale_one": {"name": "Stale", "source": "test", "lag": 1},
        },
    )

    rm_p, rm_s = prune_unconfigured(tmp_path, {"QQQ"}, {"keep_me"})
    assert rm_p == ["OLD"]
    assert rm_s == ["stale_one"]
    assert (tmp_path / "prices" / "QQQ.csv").exists()
    assert not (tmp_path / "prices" / "OLD.csv").exists()
    assert (tmp_path / "series" / "keep_me.csv").exists()
    assert not (tmp_path / "series" / "stale_one.csv").exists()
    meta = load_meta(tmp_path / "series" / "_meta.json")
    assert set(meta.keys()) == {"keep_me"}
    assert read_price_csv(tmp_path / "prices" / "QQQ.csv")["2024-01-02"].close == 2.0


def test_sources_file_loads_and_example_is_neutral(tmp_path: Path) -> None:
    from pq_ingest import config

    used = config.load_sources(None)
    assert used.name == "sources.example.toml"
    assert len(config.YAHOO_SYMBOLS) <= 5, "public example list must stay small and neutral"
    custom = tmp_path / "mine.toml"
    custom.write_text('sources=["yahoo"]\n[yahoo]\nsymbols=["AAA","BBB"]\n[finra]\nsymbols=["AAA"]\n')
    config.load_sources(custom)
    assert config.YAHOO_SYMBOLS == ("AAA", "BBB")
    assert "finra_short_exempt_AAA" in config.all_configured_series_ids()
    import pytest
    from pq_ingest.errors import ValidationError

    with pytest.raises(ValidationError):
        config.load_sources(tmp_path / "missing.toml")
