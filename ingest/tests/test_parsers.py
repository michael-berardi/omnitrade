"""Unit tests for upstream payload parsers (offline, deterministic)."""

from __future__ import annotations

import json

import pytest

from pq_ingest.sources.cboe import parse_cboe_csv
from pq_ingest.sources.finra import parse_finra_regsho_text
from pq_ingest.sources.fred import parse_fred_csv
from pq_ingest.sources.gfz import parse_gfz_kp_text
from pq_ingest.sources.tsa import parse_tsa_html
from pq_ingest.sources.wiki import parse_wiki_pageviews_json
from pq_ingest.sources.yahoo import parse_yahoo_chart_json


def test_parse_yahoo_applies_adjclose_ratio() -> None:
    payload = json.dumps(
        {
            "chart": {
                "result": [
                    {
                        "meta": {"gmtoffset": -18000},
                        "timestamp": [1704205800, 1704292200],  # 2024-01-02, 2024-01-03 ET
                        "indicators": {
                            "quote": [
                                {
                                    "open": [100.0, 102.0],
                                    "high": [104.0, 106.0],
                                    "low": [98.0, 100.0],
                                    "close": [100.0, 104.0],
                                    "volume": [1000, 2000],
                                }
                            ],
                            "adjclose": [{"adjclose": [50.0, 52.0]}],  # 2:1 split ratio = 0.5
                        },
                    }
                ],
                "error": None,
            }
        }
    )
    rows = parse_yahoo_chart_json(payload, "TEST")
    assert len(rows) == 2
    assert rows[0].date == "2024-01-02"
    assert rows[0].open == pytest.approx(50.0)
    assert rows[0].high == pytest.approx(52.0)
    assert rows[0].low == pytest.approx(49.0)
    assert rows[0].close == pytest.approx(50.0)
    assert rows[1].date == "2024-01-03"
    assert rows[1].close == pytest.approx(52.0)


def test_parse_wiki_pageviews_json() -> None:
    payload = json.dumps(
        {
            "items": [
                {"timestamp": "2025010200", "views": 12345},
                {"timestamp": "2025010300", "views": 23456},
            ]
        }
    )
    pts = parse_wiki_pageviews_json(payload, "Example_article")
    assert pts == {"2025-01-02": 12345.0, "2025-01-03": 23456.0}


def test_parse_finra_regsho_text() -> None:
    payload = (
        "Date|Symbol|ShortVolume|ShortExemptVolume|TotalVolume|Market\n"
        "20261124|QQQ|500000|5000|1000000|B,Q,N\n"
        "20261124|OTHER|10|0|100|N\n"
    )
    iso, ratios = parse_finra_regsho_text(payload, {"QQQ", "SPY"})
    assert iso == "2026-11-24"
    assert "QQQ" in ratios
    assert "OTHER" not in ratios
    assert ratios["QQQ"][0] == pytest.approx(0.5)
    assert ratios["QQQ"][1] == pytest.approx(0.005)


def test_parse_fred_csv_skips_dots() -> None:
    payload = "observation_date,BAMLH0A0HYM2\n2026-11-02,3.43\n2026-11-03,.\n2026-11-04,3.32\n"
    pts = parse_fred_csv(payload, "BAMLH0A0HYM2")
    assert pts == {"2026-11-02": 3.43, "2026-11-04": 3.32}


def test_parse_gfz_kp_text() -> None:
    line = (
        "2026 12 02 34669 34669.5 2636 11  "
        "0.667 1.667 0.667 0.667 1.667 1.333 0.333 1.667  "
        "3 6 3 3 6 5 2 6  4  78  113.7  110.5 0\n"
    )
    out = parse_gfz_kp_text("# header\n" + line, "2021-01-01")
    assert out["gfz_kp_max"]["2026-12-02"] == pytest.approx(1.667)
    assert out["gfz_ap"]["2026-12-02"] == pytest.approx(4.0)
    assert out["gfz_sunspot"]["2026-12-02"] == pytest.approx(78.0)
    assert out["gfz_f107"]["2026-12-02"] == pytest.approx(110.5)


def test_parse_tsa_html() -> None:
    html = (
        "<table><tr><th>Date</th><th>Numbers</th></tr>"
        "<tr><td>12/2/2026</td><td>2,060,916</td></tr>"
        "<tr><td>12/1/2026</td><td>2,450,100</td></tr></table>"
    )
    pts = parse_tsa_html(html)
    assert pts == {"2026-12-02": 2060916.0, "2026-12-01": 2450100.0}


def test_parse_cboe_csv() -> None:
    payload = "DATE,OPEN,HIGH,LOW,CLOSE\n12/01/2026,21.73,22.04,19.30,19.41\n"
    pts = parse_cboe_csv(payload, "CLOSE", "cboe_vix9d")
    assert pts == {"2026-12-01": 19.41}


def test_parse_yahoo_drops_in_session_partial_bar() -> None:
    # 2024-01-03 session ends 21:00 UTC (1704315600); market time 18:00 UTC = still trading
    def payload(mkt_ts: int) -> str:
        return json.dumps({"chart": {"error": None, "result": [{
            "meta": {"gmtoffset": -18000, "regularMarketTime": mkt_ts,
                     "currentTradingPeriod": {"regular": {"start": 1704292200, "end": 1704315600}}},
            "timestamp": [1704205800, 1704292200],
            "indicators": {"quote": [{"open": [1.0, 1.0], "high": [1.0, 1.0], "low": [1.0, 1.0],
                                      "close": [1.0, 1.1], "volume": [1, 1]}]}}]}})
    live = parse_yahoo_chart_json(payload(1704304800), "TEST")
    assert [r.date for r in live] == ["2024-01-02"]
    closed = parse_yahoo_chart_json(payload(1704315600), "TEST")
    assert [r.date for r in closed] == ["2024-01-02", "2024-01-03"]
