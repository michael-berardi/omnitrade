"""Tests for deterministic calendar & astronomical series."""

from __future__ import annotations

import math
from datetime import date
from pathlib import Path

from pq_ingest.io_utils import read_series_csv
from pq_ingest.sources.calendar import (
    ingest_calendar,
    is_opex_week,
    lunar_phase_radians,
    nyc_daylight_hours,
    third_friday_of_month,
)


def test_calendar_primitives() -> None:
    # June solstice has >14.5h daylight in NYC; December solstice has <9.5h
    assert nyc_daylight_hours(date(2025, 6, 21)) > 14.5
    assert nyc_daylight_hours(date(2025, 12, 21)) < 9.5

    # Lunar phase always in [0, 2*pi)
    for day in range(1, 31):
        ph = lunar_phase_radians(date(2025, 3, day))
        assert 0.0 <= ph < 2.0 * math.pi

    # Jan 2025 3rd Friday is Jan 17, 2025
    assert third_friday_of_month(2025, 1) == date(2025, 1, 17)
    assert is_opex_week(date(2025, 1, 13)) == 1.0
    assert is_opex_week(date(2025, 1, 17)) == 1.0
    assert is_opex_week(date(2025, 1, 20)) == 0.0


def test_ingest_calendar_writes_ordered_series_and_lag_zero(tmp_path: Path) -> None:
    summary = ingest_calendar(tmp_path, "2025-01-01", "2025-01-31")
    assert summary.succeeded == 6
    assert summary.failed == 0

    for sid, meta in summary.meta_updates.items():
        assert meta["lag"] == 0
        assert meta["source"]
        assert meta["name"]
        pts = read_series_csv(tmp_path / "series" / f"{sid}.csv")
        dates = list(pts.keys())
        assert dates == sorted(dates)
        assert dates[0] == "2025-01-01"
        assert dates[-1] == "2025-01-31"
        assert len(dates) == 31

    # FOMC decision on 2025-01-29 -> 0 days to next FOMC on 2025-01-29
    fomc = read_series_csv(tmp_path / "series" / "cal_fomc_days_to_next.csv")
    assert fomc["2025-01-29"] == 0.0
    assert fomc["2025-01-28"] == 1.0
