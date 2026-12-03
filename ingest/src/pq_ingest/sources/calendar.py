"""Deterministic local calendar and astronomical series (lag = 0)."""

from __future__ import annotations

import calendar
import math
from datetime import date, datetime, timedelta, timezone
from pathlib import Path

from pq_ingest.config import FOMC_DATES
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary

# Astronomical constants
SYNODIC_MONTH_DAYS = 29.530588853
# Reference new moon: 2000-01-06 18:14 UTC
NEW_MOON_REF = datetime(2000, 1, 6, 18, 14, 0, tzinfo=timezone.utc)
NYC_LAT_DEG = 40.7128


def lunar_phase_radians(d: date) -> float:
    """Return lunar phase angle in radians [0, 2*pi) at 21:00 UTC (~16:00 ET close).

    0 = new moon, pi = full moon.
    """
    dt = datetime(d.year, d.month, d.day, 21, 0, 0, tzinfo=timezone.utc)
    days_since = (dt - NEW_MOON_REF).total_seconds() / 86400.0
    cycles = (days_since / SYNODIC_MONTH_DAYS) % 1.0
    return cycles * 2.0 * math.pi


def nyc_daylight_hours(d: date) -> float:
    """Compute astronomical daylight duration (hours) at New York City (40.7128 N)."""
    doy = d.timetuple().tm_yday
    lat = math.radians(NYC_LAT_DEG)
    # Cooper's solar declination approximation (degrees)
    decl = math.radians(23.44 * math.sin(2.0 * math.pi * (284 + doy) / 365.25))
    # Sunrise/sunset hour angle accounting for atmospheric refraction (-0.833 deg)
    zenith = math.radians(90.833)
    cos_ha = (math.cos(zenith) - math.sin(lat) * math.sin(decl)) / (
        math.cos(lat) * math.cos(decl)
    )
    cos_ha = max(-1.0, min(1.0, cos_ha))
    ha_deg = math.degrees(math.acos(cos_ha))
    return (2.0 * ha_deg) / 15.0


def third_friday_of_month(year: int, month: int) -> date:
    """Return the 3rd Friday of the given year and month (standard US equity OPEX)."""
    first_wd, _ = calendar.monthrange(year, month)  # Monday=0 .. Sunday=6
    offset = (4 - first_wd) % 7  # Friday=4
    first_friday_day = 1 + offset
    return date(year, month, first_friday_day + 14)


def is_opex_week(d: date) -> float:
    """Return 1.0 if d falls in the Mon-Fri week of the monthly 3rd-Friday OPEX, else 0.0."""
    if d.weekday() >= 5:
        return 0.0
    tf = third_friday_of_month(d.year, d.month)
    monday = tf - timedelta(days=4)
    return 1.0 if monday <= d <= tf else 0.0


def business_days_to_month_end(d: date) -> float:
    """Count weekdays remaining after d until the last weekday of d's month (0 on month-end)."""
    _, last_day = calendar.monthrange(d.year, d.month)
    month_end = date(d.year, d.month, last_day)
    while month_end.weekday() >= 5:
        month_end -= timedelta(days=1)
    if d >= month_end:
        return 0.0
    count = 0
    cur = d + timedelta(days=1)
    while cur <= month_end:
        if cur.weekday() < 5:
            count += 1
        cur += timedelta(days=1)
    return float(count)


def business_days_between(a: date, b: date) -> int:
    """Count weekdays in (a, b] when b >= a."""
    if b <= a:
        return 0
    count = 0
    cur = a + timedelta(days=1)
    while cur <= b:
        if cur.weekday() < 5:
            count += 1
        cur += timedelta(days=1)
    return count


def compute_calendar_series(start_date: str, end_date: str) -> dict[str, dict[str, float]]:
    """Compute all deterministic calendar & astronomical daily series for [start_date, end_date]."""
    s_dt = date.fromisoformat(start_date)
    e_dt = date.fromisoformat(end_date)
    fomc_parsed = sorted(date.fromisoformat(x) for x in FOMC_DATES)

    out: dict[str, dict[str, float]] = {
        "cal_lunar_phase": {},
        "cal_lunar_illum": {},
        "cal_days_to_month_end": {},
        "cal_fomc_days_to_next": {},
        "cal_opex_week": {},
        "cal_nyc_daylight_hours": {},
    }

    cur = s_dt
    fomc_idx = 0
    while cur <= e_dt:
        iso = cur.isoformat()
        phase = lunar_phase_radians(cur)
        out["cal_lunar_phase"][iso] = phase
        out["cal_lunar_illum"][iso] = 0.5 * (1.0 - math.cos(phase))
        out["cal_days_to_month_end"][iso] = business_days_to_month_end(cur)
        out["cal_opex_week"][iso] = is_opex_week(cur)
        out["cal_nyc_daylight_hours"][iso] = nyc_daylight_hours(cur)

        while fomc_idx < len(fomc_parsed) and fomc_parsed[fomc_idx] < cur:
            fomc_idx += 1
        if fomc_idx < len(fomc_parsed):
            out["cal_fomc_days_to_next"][iso] = float(
                business_days_between(cur, fomc_parsed[fomc_idx])
            )

        cur += timedelta(days=1)

    return out


CALENDAR_META: dict[str, dict[str, object]] = {
    "cal_lunar_phase": {
        "name": "Lunar phase angle (radians, 0=new, pi=full)",
        "source": "local-astronomy",
        "lag": 0,
    },
    "cal_lunar_illum": {
        "name": "Lunar illumination fraction [0, 1]",
        "source": "local-astronomy",
        "lag": 0,
    },
    "cal_days_to_month_end": {
        "name": "Business days remaining until month-end",
        "source": "local-calendar",
        "lag": 0,
    },
    "cal_fomc_days_to_next": {
        "name": "Business days until next scheduled FOMC policy statement",
        "source": "federalreserve-schedule",
        "lag": 0,
    },
    "cal_opex_week": {
        "name": "US equity monthly OPEX week indicator (3rd Friday week)",
        "source": "local-calendar",
        "lag": 0,
    },
    "cal_nyc_daylight_hours": {
        "name": "Astronomical daylight hours in New York City (40.7128N)",
        "source": "local-astronomy",
        "lag": 0,
    },
}


def ingest_calendar(
    out_dir: Path,
    start_date: str,
    end_date: str,
) -> SourceSummary:
    """Generate deterministic local calendar and astronomical series."""
    summary = SourceSummary(source="calendar", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    series_map = compute_calendar_series(start_date, end_date)
    for sid, pts in series_map.items():
        write_series_csv(
            series_dir / f"{sid}.csv",
            pts,
            merge_existing=False,
            start_date=start_date,
            end_date=end_date,
        )
        summary.succeeded += 1
        summary.meta_updates[sid] = dict(CALENDAR_META[sid])

    return summary
