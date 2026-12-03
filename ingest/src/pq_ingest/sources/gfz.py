"""GFZ Potsdam geomagnetic (Kp, Ap) and solar (Sunspot Number, F10.7) ingester."""

from __future__ import annotations

from pathlib import Path

from pq_ingest.errors import IngestError, ParseError
from pq_ingest.http_client import CachedHttpClient
from pq_ingest.io_utils import write_series_csv
from pq_ingest.sources import SourceSummary

GFZ_URL = "https://kp.gfz-potsdam.de/app/files/Kp_ap_Ap_SN_F107_since_1932.txt"

GFZ_META: dict[str, dict[str, object]] = {
    "gfz_kp_mean": {
        "name": "GFZ Potsdam Daily Mean Geomagnetic Kp Index",
        "source": "gfz-potsdam",
        "lag": 1,
    },
    "gfz_kp_max": {
        "name": "GFZ Potsdam Daily Max 3-Hour Geomagnetic Kp Index",
        "source": "gfz-potsdam",
        "lag": 1,
    },
    "gfz_ap": {
        "name": "GFZ Potsdam Daily Planetary Geomagnetic Amplitude Ap",
        "source": "gfz-potsdam",
        "lag": 1,
    },
    "gfz_sunspot": {
        "name": "GFZ/SILSO Daily International Sunspot Number (SN)",
        "source": "gfz-potsdam",
        "lag": 1,
    },
    "gfz_f107": {
        "name": "GFZ/Penticton Daily 10.7cm Solar Radio Flux (F10.7 adjusted)",
        "source": "gfz-potsdam",
        "lag": 1,
    },
}


def parse_gfz_kp_text(payload: str, start_date: str) -> dict[str, dict[str, float]]:
    """Parse GFZ Potsdam Kp_ap_Ap_SN_F107_since_1932.txt fixed-column ASCII file.

    Columns (0-indexed whitespace split):
      0: YYYY, 1: MM, 2: DD
      7..14: Kp1..Kp8 (-1.000 = missing)
      23: Ap (-1 = missing)
      24: SN (-1 = missing)
      25: F10.7obs (-1.0 = missing)
      26: F10.7adj (-1.0 = missing)
    """
    out: dict[str, dict[str, float]] = {k: {} for k in GFZ_META}

    for raw_line in payload.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) < 27:
            continue
        try:
            year = int(parts[0])
            month = int(parts[1])
            day = int(parts[2])
        except ValueError:
            continue
        iso = f"{year:04d}-{month:02d}-{day:02d}"
        if iso < start_date:
            continue

        kps: list[float] = []
        for idx in range(7, 15):
            try:
                v = float(parts[idx])
                if v >= 0.0:
                    kps.append(v)
            except ValueError:
                pass
        if kps:
            out["gfz_kp_mean"][iso] = sum(kps) / len(kps)
            out["gfz_kp_max"][iso] = max(kps)

        try:
            ap = float(parts[23])
            if ap >= 0.0:
                out["gfz_ap"][iso] = ap
        except ValueError:
            pass

        try:
            sn = float(parts[24])
            if sn >= 0.0:
                out["gfz_sunspot"][iso] = sn
        except ValueError:
            pass

        try:
            f107 = float(parts[26])
            if f107 > 0.0:
                out["gfz_f107"][iso] = f107
        except ValueError:
            pass

    if not out["gfz_kp_mean"]:
        raise ParseError("parsed zero GFZ geomagnetic observations", source="gfz", item="kp")
    return out


def ingest_gfz(
    client: CachedHttpClient,
    out_dir: Path,
    start_date: str,
    end_date: str,
) -> SourceSummary:
    """Fetch GFZ Potsdam geomagnetic & solar activity series (lag = 1 business day)."""
    summary = SourceSummary(source="gfz", kind="series")
    series_dir = out_dir / "series"
    series_dir.mkdir(parents=True, exist_ok=True)

    try:
        res = client.get_text(GFZ_URL, use_cffi=False, source="gfz", item="kp_table")
        parsed = parse_gfz_kp_text(res.text, start_date)
    except IngestError as exc:
        summary.failed = len(GFZ_META)
        summary.errors.append(exc.format_short())
        return summary
    except Exception as exc:
        summary.failed = len(GFZ_META)
        summary.errors.append(f"UnexpectedError(gfz): {type(exc).__name__}: {exc}")
        return summary

    for sid, pts in parsed.items():
        if not pts:
            summary.failed += 1
            summary.errors.append(f"ParseError(gfz/{sid}): empty series")
            continue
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
        summary.meta_updates[sid] = dict(GFZ_META[sid])

    return summary
